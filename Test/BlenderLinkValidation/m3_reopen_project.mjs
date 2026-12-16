import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, original] = process.argv.slice(2);
const persistence = JSON.parse(fs.readFileSync(path.join(original, 'capture/persistence.json'), 'utf8'));
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
if (session.pid !== Number(process.env.AILU_BLENDER_CAPTURE_EDITOR_PID)) throw Error('Fresh Editor PID mismatch');
if (process.env.AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS !== '1') throw Error('Reopen requires current CPU mesh fingerprints');
if (persistence.status !== 'PASS') throw Error('Original isolated scene was not saved');
const opened = await Rpc('scene.open', {scene_path: persistence.scene_uri});
Write('opened.json', opened);
await import('../BlenderLinkPerformanceCapture.mjs');
const before = JSON.parse(fs.readFileSync(path.join(original, 'capture/engine_snapshot.json'), 'utf8'));
const after = JSON.parse(fs.readFileSync(path.join(output, 'engine_snapshot.json'), 'utf8'));
const durableOnly = process.env.AILU_BLENDER_REOPEN_DURABLE_ONLY === '1';
const classification = durableOnly ? JSON.parse(fs.readFileSync(path.join(output, 'durable_classification.json'), 'utf8')) : null;
if (durableOnly && (classification.status !== 'CLASSIFIED' || classification.mode !== 'durable_only_explicit_opt_in' ||
  classification.source_validation?.status !== 'PASS')) throw Error('Missing verified durable-only classification');
const excluded = new Map((classification?.excluded_transient_geometry ?? []).map(item => [item.entity_guid, item]));
const checks = [];
const displayNameChanges = [];
const index = JSON.parse(fs.readFileSync(path.join(project, 'Library/AssetDatabase.json'), 'utf8'));
function Check(name, pass) { checks.push({name, pass}); }
Check('fresh_process', before.editor_pid !== after.editor_pid);
Check('same_scene_guid', (await Rpc('editor.get_state')).scene_guid === persistence.after.scene_guid);
Check('persistent_entity_membership', JSON.stringify(before.queried_entities.map(item => item.entity_guid).sort()) ===
  JSON.stringify(after.queried_entities.map(item => item.entity_guid).sort()));
const actual = new Map(after.inspections.map(item => [item.entity_guid, item]));
if (durableOnly) {
  Check('all_baseline_entities_inspected', JSON.stringify(before.inspections.map(item => item.entity_guid).sort()) ===
    JSON.stringify(before.queried_entities.map(item => item.entity_guid).sort()));
  Check('all_reopened_entities_inspected', JSON.stringify(after.inspections.map(item => item.entity_guid).sort()) ===
    JSON.stringify(after.queried_entities.map(item => item.entity_guid).sort()));
}
for (const expected of before.inspections) {
  const current = actual.get(expected.entity_guid);
  const mesh = current?.mesh_data;
  const saved = expected.mesh_data;
  if (durableOnly) {
    Check(expected.entity_guid + '_persistent_entity_name', current?.name === expected.name);
    Check(expected.entity_guid + '_mandatory_world_matrix', Array.isArray(expected.world_matrix) && Array.isArray(current?.world_matrix));
  }
  if (expected.world_matrix) {
    const difference = current?.world_matrix ? Math.max(...expected.world_matrix.flat().map((value, index) =>
      Math.abs(value - current.world_matrix.flat()[index]))) : Infinity;
    Check(expected.entity_guid + '_persistent_hierarchy_transform_visibility', difference <= 1e-4 &&
      expected.parent_guid === current.parent_guid && expected.visible === current.visible);
  }
  if (excluded.has(expected.entity_guid)) {
    Check(expected.entity_guid + '_verified_transient_exclusion_name', excluded.get(expected.entity_guid).name === expected.name);
    continue;
  }
  if (!saved) continue;
  const binding = slot => ({source_guid: slot.source_guid, asset_guid: slot.asset_guid, is_fallback: slot.is_fallback,
    metallic: slot.metallic, base_color: slot.base_color, roughness: slot.roughness,
    base_color_uv_transform: slot.base_color_uv_transform ?? [1, 1, 0, 0], normal_uv_transform: slot.normal_uv_transform ?? [1, 1, 0, 0],
    roughness_uv_transform: slot.roughness_uv_transform ?? [1, 1, 0, 0], metallic_uv_transform: slot.metallic_uv_transform ?? [1, 1, 0, 0],
    emission_uv_transform: slot.emission_uv_transform ?? [1, 1, 0, 0]});
  Check(expected.entity_guid + '_geometry_counts_and_binding', !!mesh && mesh.vertex_count === saved.vertex_count &&
    mesh.triangle_count === saved.triangle_count &&
    JSON.stringify(mesh.material_slots.map(binding)) === JSON.stringify(saved.material_slots.map(binding)));
  for (let slotIndex = 0; slotIndex < (mesh?.material_slots.length ?? 0); ++slotIndex) {
    const slot = mesh.material_slots[slotIndex];
    const row = index.assets.find(item => item.guid === slot.asset_guid);
    if (!row || !row.path.startsWith('project://')) throw Error('Reopened binding has no durable project row');
    const document = JSON.parse(fs.readFileSync(path.join(project, 'Assets', row.path.slice('project://'.length)), 'utf8'));
    Check(expected.entity_guid + '_saved_material_name_' + slotIndex,
      document._header._guid === slot.asset_guid && document._header._asset_name === slot.name);
    if (saved.material_slots[slotIndex]?.name !== slot.name) displayNameChanges.push({entity_guid: expected.entity_guid,
      slot: slotIndex, before: saved.material_slots[slotIndex]?.name, after: slot.name, persisted_name: document._header._asset_name});
  }
}
const status = checks.every(item => item.pass) ? (durableOnly ? 'PASS_DURABLE_ONLY' : 'PASS') : 'FAIL';
Write('reopen_assertions.json', {status, checks, display_name_changes: displayNameChanges,
  mesh_content_verdict: 'PENDING_PYTHON_LIFECYCLE_MESH_CONTENT_ASSERTIONS',
  scope: durableOnly ? 'All entity state and durable geometry/material bindings; only classified type32 transient geometry excluded.' :
    'Fresh Editor scene/document/geometry/material bindings plus capture transport; image analysis separate.',
  ...(durableOnly ? {full_scene_offline_geometry: 'UNSUPPORTED', offline_full_scene_visual_parity: 'INCONCLUSIVE',
    excluded_transient_geometry: [...excluded.values()]} : {}),
  limits: ['Material names reload the saved Header name; legacy Live Link URI-derived names differ from transient wire labels.',
    'Counts and bindings are checked here. Python lifecycle must also pass mesh_content_assertions.json for four streams and topology.',
    ...(durableOnly ? ['PASS_DURABLE_ONLY is not whole-scene offline geometry acceptance. No entity/hierarchy/transform/visibility is excluded.',
      'Python lifecycle separately verifies all durable catalog identities and complete document/source bytes.'] : [])]});
if (status !== 'PASS' && status !== 'PASS_DURABLE_ONLY') throw Error('Fresh Editor geometry/material binding mismatch');
