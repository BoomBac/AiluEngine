import fs from 'node:fs';
import path from 'node:path';
import {performance} from 'node:perf_hooks';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const expectedPid = Number(process.env.AILU_BLENDER_CAPTURE_EDITOR_PID || 0);
const project = process.argv[2];
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
if (expectedPid && session.pid !== expectedPid) throw Error('Capture Editor ownership mismatch');
const capture_mesh_fingerprints = process.env.AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS === '1';
if (capture_mesh_fingerprints && !(Number.isInteger(expectedPid) && expectedPid > 0))
  throw Error('Mesh fingerprints require an explicit owned Editor PID');
function NormalizeProject(value) {
  const canonical = fs.realpathSync.native(path.resolve(value));
  return (fs.statSync(canonical).isFile() ? path.dirname(canonical) : canonical).toLowerCase();
}
const fingerprint_project = capture_mesh_fingerprints ? NormalizeProject(project) : null;
function VerifyFingerprintOwner() {
  if (!capture_mesh_fingerprints)
    return;
  const current = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
  if (typeof session.session_id !== 'string' || !session.session_id || current.pid !== expectedPid ||
    current.session_id !== session.session_id || !current.project_path || NormalizeProject(current.project_path) !== fingerprint_project)
    throw Error('Mesh fingerprint owner/session/project changed');
}
VerifyFingerprintOwner();
if (process.env.AILU_BLENDER_CAPTURE_REQUIRE_PREVIEW_READY === '1') {
  const deadline = Date.now() + 120000;
  let status;
  do {
    status = await Rpc('blender_link.status');
    if (status.preview_texture_failures > 0) throw Error('Preview texture failures before visual capture');
    if (status.preview_ready === true) break;
    await Delay(100);
  } while (Date.now() < deadline);
  Write('preview_readiness_gate.json', status);
  if (status.preview_ready !== true) throw Error('Preview readiness deadline before visual capture');
}
const queried = [];
for (let offset = 0;;) {
  VerifyFingerprintOwner();
  const page = await Rpc('scene.query_entities', {offset, limit: 256});
  VerifyFingerprintOwner();
  queried.push(...page.items);
  if (!page.has_more) break;
  if (!page.items.length || queried.length > 200000)
    throw Error('Invalid scene pagination');
  offset += page.items.length;
}
const meshes = queried.filter(item => item.component_types.some(type => type.includes('StaticMeshComponent')));
const inspections = [];
const groups = [{entities: meshes, meshSummary: true}];
if (capture_mesh_fingerprints || process.env.AILU_BLENDER_CAPTURE_ALL_ENTITIES === '1') {
  const meshGuids = new Set(meshes.map(item => item.entity_guid));
  groups.push({entities: queried.filter(item => !meshGuids.has(item.entity_guid)), meshSummary: false});
}
function MissingReadableMesh(error) {
  try {
    const response = JSON.parse(error.message);
    return response.success === false && response.error?.code === 'invalid_argument' &&
      response.error.message === 'entity has no readable static mesh';
  } catch {
    return false;
  }
}
async function InspectSummaries(entities, meshSummary) {
  VerifyFingerprintOwner();
  try {
    const response = await Rpc('scene.inspect_entities', {entity_guids: entities.map(item => item.entity_guid),
      include_components: false, include_mesh_summary: meshSummary});
    VerifyFingerprintOwner();
    return response.items;
  } catch (error) {
    if (!capture_mesh_fingerprints || !meshSummary || !MissingReadableMesh(error))
      throw error;
  }
  const items = [];
  for (const entity of entities) {
    VerifyFingerprintOwner();
    let item;
    try {
      item = await Rpc('scene.inspect_entity', {entity_guid: entity.entity_guid, include_components: false, include_mesh_summary: true});
    } catch (error) {
      if (!MissingReadableMesh(error))
        throw error;
      VerifyFingerprintOwner();
      item = await Rpc('scene.inspect_entity', {entity_guid: entity.entity_guid, include_components: false, include_mesh_summary: false});
      item.mesh_unavailable_reason = {code: 'invalid_argument', message: 'entity has no readable static mesh'};
    }
    VerifyFingerprintOwner();
    if (item.entity_guid !== entity.entity_guid)
      throw Error('Fallback inspection entity membership mismatch');
    items.push(item);
  }
  return items;
}
for (const {entities, meshSummary} of groups) {
  for (let offset = 0; offset < entities.length; offset += 32) {
    inspections.push(...await InspectSummaries(entities.slice(offset, offset + 32), meshSummary));
  }
}
let mesh_content_fingerprints;
if (capture_mesh_fingerprints) {
  const started = performance.now();
  VerifyFingerprintOwner();
  const observed = await Rpc('editor.observe', {max_entities: 1, max_logs: 0});
  if (!observed.project_path || NormalizeProject(observed.project_path) !== fingerprint_project)
    throw Error('Actual fingerprint project mismatch');
  const queried_ids = new Set(queried.map(item => item.entity_guid));
  const inspected_ids = new Set(inspections.map(item => item.entity_guid));
  if (queried_ids.size !== queried.length || inspected_ids.size !== inspections.length || queried_ids.size !== inspected_ids.size ||
    [...queried_ids].some(value => !inspected_ids.has(value)))
    throw Error('Fingerprint checkpoint requires exactly one summary per entity');
  const representatives = new Map();
  const entity_mesh_bindings = [];
  for (const item of inspections) {
    const mesh = item.mesh_data;
    const id = mesh?.mesh_object_id ?? null;
    entity_mesh_bindings.push({entity_guid: item.entity_guid, name: item.name, mesh_object_id: id});
    if (id === null) {
      if ((mesh?.vertex_count ?? 0) !== 0 || (mesh?.triangle_count ?? 0) !== 0)
        throw Error('Nonempty actual mesh lacks MeshObjectID');
      continue;
    }
    if (typeof id !== 'string' || !/^(0|[1-9][0-9]*)$/.test(id))
      throw Error('Actual MeshObjectID must be a decimal string');
    const prior = representatives.get(id);
    if (prior && (prior.mesh_data.vertex_count !== mesh.vertex_count || prior.mesh_data.triangle_count !== mesh.triangle_count))
      throw Error('Entities sharing a MeshObjectID disagree on actual geometry counts');
    if (!prior)
      representatives.set(id, item);
  }
  const by_mesh_object_id = {};
  const owners = [...representatives.values()];
  const sha256 = value => typeof value === 'string' && /^[0-9a-f]{64}$/.test(value);
  const widths = {positions: 12, normals: 12, tangents: 16, uv0: 8};
  for (let offset = 0; offset < owners.length; offset += 32) {
    const batch = owners.slice(offset, offset + 32);
    VerifyFingerprintOwner();
    const response = await Rpc('scene.inspect_entities', {entity_guids: batch.map(item => item.entity_guid),
      include_components: false, include_mesh_summary: true, include_mesh_fingerprints: true});
    VerifyFingerprintOwner();
    const rows = new Map(response.items.map(item => [item.entity_guid, item]));
    if (rows.size !== batch.length || response.items.length !== batch.length || batch.some(item => !rows.has(item.entity_guid)))
      throw Error('Fingerprint representative response membership mismatch');
    for (const representative of batch) {
      const current = rows.get(representative.entity_guid);
      const id = representative.mesh_data.mesh_object_id;
      const mesh = current.mesh_data;
      const fingerprint = mesh?.content_fingerprints;
      if (!mesh || mesh.mesh_object_id !== id || mesh.vertex_count !== representative.mesh_data.vertex_count ||
        mesh.triangle_count !== representative.mesh_data.triangle_count)
        throw Error('Actual mesh changed between summary and digest');
      if (!fingerprint || fingerprint.schema !== 1 || fingerprint.algorithm !== 'sha256' || fingerprint.source !== 'current_cpu_mesh' ||
        fingerprint.mesh_object_id !== id)
        throw Error('Missing/conflicting actual CPU mesh fingerprint');
      for (const [name, width] of Object.entries(widths)) {
        const stream = fingerprint.streams?.[name];
        if (!stream || !Number.isSafeInteger(stream.count) || stream.count < 0 || stream.bytes !== stream.count * width || !sha256(stream.sha256))
          throw Error('Invalid actual mesh stream fingerprint: ' + name);
      }
      if (fingerprint.streams.positions.count !== mesh.vertex_count || !Array.isArray(fingerprint.submeshes))
        throw Error('Actual mesh fingerprint vertex/submesh layout mismatch');
      let triangles = 0;
      for (const submesh of fingerprint.submeshes) {
        if (!Number.isSafeInteger(submesh.index_count) || submesh.index_count < 0 || submesh.index_count % 3 !== 0 ||
          submesh.triangle_count !== submesh.index_count / 3 || !sha256(submesh.ordered_triangle_multiset_sha256))
          throw Error('Invalid winding-preserving triangle multiset fingerprint');
        triangles += submesh.triangle_count;
      }
      if (triangles !== mesh.triangle_count || (typeof mesh.submesh_count === 'number' && mesh.submesh_count !== fingerprint.submeshes.length))
        throw Error('Actual mesh fingerprint total differs from summary');
      by_mesh_object_id[id] = {representative_entity_guid: representative.entity_guid, content_fingerprints: fingerprint};
    }
  }
  VerifyFingerprintOwner();
  mesh_content_fingerprints = {schema: 1, algorithm: 'sha256', source: 'current_cpu_mesh', entity_mesh_bindings: entity_mesh_bindings,
    by_mesh_object_id: by_mesh_object_id, unique_mesh_count: representatives.size, entity_count: inspections.length,
    editor_pid: expectedPid, session_id: session.session_id, project_path: fingerprint_project,
    fingerprint_wall_ms: performance.now() - started, checkpoint_local_dedup: true, cross_checkpoint_cache: false,
    evidence: 'Actual current CPU Mesh streams and winding-preserving triangle multiset SHA. Not GPU readback or full-image visual evidence.',
    consistency: 'Bounded read-only sampling interval after the applied End; representative owner/ID/counts rechecked, not an atomic GPU frame snapshot.'};
}
Write('engine_snapshot.json', {editor_pid: session.pid, queried_entities: queried, inspections,
  ...(capture_mesh_fingerprints ? {mesh_content_fingerprints: mesh_content_fingerprints} : {}),
  evidence: 'Actual imported state; independent evaluated source comparison is a separate assertion.'});
if (process.env.AILU_BLENDER_CAPTURE_SNAPSHOT_ONLY === '1') process.exit(0);
const camera = await Rpc('editor.get_scene_camera');
Write('original_camera.json', camera);
let failure = null;
async function WaitStableCamera() {
  const deadline = Date.now() + 15000;
  let key, firstFrame;
  while (Date.now() < deadline) {
    const value = await Rpc('editor.get_scene_camera');
    const current = JSON.stringify([value.position, value.forward, value.rotation, value.vp_stable, value.projection_stable]);
    if (current !== key) { key = current; firstFrame = value.frame; }
    else if (value.frame >= firstFrame + 32) return value;
    await Delay(25);
  }
  throw Error('Closeup camera did not remain bit-stable across 32 advancing frames');
}
try {
  const pose = JSON.parse(fs.readFileSync(path.join(output, 'camera.json'), 'utf8'));
  await Rpc('editor.set_scene_camera', pose);
  await Delay(2500);
  Write('link_status_at_capture.json', await Rpc('blender_link.status'));
  Write('test_camera.json', await Rpc('editor.get_scene_camera'));
  await Capture('geometry', 'DeferedGeometryPass', 3,
    {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png'});
  await Capture('final', 'FinalBlit', 3, {access_index: 0, capture_output: true, camera_ordinal: 0, output_format: 'png'});
  if (process.env.AILU_BLENDER_SHADING_VARIANTS === '1') {
    const {RunShadingVariants} = await import('./BlenderLinkValidation/shed_shading_variants.mjs');
    await RunShadingVariants({Rpc, Write, Capture, Delay, queried, editor_pid: session.pid});
  }
  if (process.env.AILU_BLENDER_CAPTURE_VISIBILITY_PLAN) {
    const plan = JSON.parse(fs.readFileSync(process.env.AILU_BLENDER_CAPTURE_VISIBILITY_PLAN, 'utf8'));
    const views = [];
    for (const [key, view] of Object.entries(plan.views)) {
      if (key === 'common') continue;
      if (!/^[0-9a-f-]{36}$/.test(key)) throw Error('Unsafe closeup identifier');
      const directory = path.join(output, 'visible', key);
      fs.mkdirSync(directory, {recursive: true});
      fs.writeFileSync(path.join(directory, 'camera.json'), JSON.stringify(view.camera, null, 2));
      await Rpc('editor.set_scene_camera', view.camera);
      await Delay(2500);
      const beforeWarmup = await WaitStableCamera();
      // Preserve settling evidence separately; acceptance still requires the following three consecutive actual frames.
      await Capture('closeup_' + key + '_warmup', 'DeferedGeometryPass', 3,
        {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png', file_prefix: 'warmup',
          output_directory: path.join(directory, 'warmup')});
      const actual = await WaitStableCamera();
      fs.writeFileSync(path.join(directory, 'settling.json'), JSON.stringify({before_warmup: beforeWarmup, after_warmup: actual,
        rule: '32 advancing frames of identical actual pose/VP before and after a preserved warmup capture'}, null, 2));
      fs.writeFileSync(path.join(directory, 'test_camera.json'), JSON.stringify(actual, null, 2));
      await Capture('closeup_' + key + '_geometry', 'DeferedGeometryPass', 3,
        {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png', file_prefix: 'geometry',
          output_directory: path.join(directory, 'geometry')});
      await Capture('closeup_' + key + '_final', 'FinalBlit', 3,
        {access_index: 0, capture_output: true, camera_ordinal: 0, output_format: 'png', file_prefix: 'final',
          output_directory: path.join(directory, 'final')});
      views.push({key, directory, actual});
    }
    Write('visible_capture.json', {status: 'CAPTURED', plan: process.env.AILU_BLENDER_CAPTURE_VISIBILITY_PLAN, views,
      coverage_and_pixel_analysis: 'pending'});
  }
} catch (error) {
  failure = String(error);
  throw error;
} finally {
  await Rpc('editor.set_scene_camera', {position: camera.target_position, pitch_degrees: camera.pitch_degrees,
    yaw_degrees: camera.yaw_degrees, fov_degrees: camera.fov_degrees, aa_mode: camera.aa_mode,
    ...(typeof camera.reverse_projection_x === 'boolean' ? {reverse_projection_x: camera.reverse_projection_x} : {}), snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
  Write('capture_result.json', {status: failure ? 'FAIL' : 'CAPTURED', failure, editor_pid: session.pid,
    entity_count: queried.length, inspected_entities: inspections.length, inspected_meshes: meshes.length,
    image_analysis: 'pending', visual_acceptance: 'pending'});
}

function FindManifests(directory) {
  return fs.readdirSync(directory, {withFileTypes: true}).flatMap(entry => {
    const filename = path.join(directory, entry.name);
    return entry.isDirectory() ? FindManifests(filename) : entry.name === 'capture.json' ? [filename] : [];
  });
}
const checks = [];
for (const name of ['geometry', 'final']) {
  const manifests = FindManifests(path.join(output, name));
  if (manifests.length !== 1) throw Error(`Expected one ${name} capture manifest`);
  const manifestPath = manifests[0];
  const manifest = JSON.parse(fs.readFileSync(manifestPath, 'utf8'));
  const frames = manifest.frames.toSorted((left, right) => left.capture_index - right.capture_index);
  const contiguous = frames.length === 3 && frames.every((frame, index) => index === 0 ||
    (frame.capture_index === frames[index - 1].capture_index + 1 && frame.engine_frame === frames[index - 1].engine_frame + 1));
  if (!contiguous) throw Error(`${name} frames are not three consecutive capture and Engine frames`);
  const files = frames.map(frame => {
    const filename = path.join(path.dirname(manifestPath), frame.file);
    const data = fs.readFileSync(filename);
    if (data.length < 24 || data.subarray(0, 8).toString('hex') !== '89504e470d0a1a0a') throw Error(`Invalid PNG ${filename}`);
    return {file: filename, width: data.readUInt32BE(16), height: data.readUInt32BE(20), bytes: data.length};
  });
  if (files.some(file => file.width <= 0 || file.height <= 0 || file.width !== files[0].width || file.height !== files[0].height)) {
    throw Error(`${name} invalid capture dimensions`);
  }
  checks.push({name, manifest: manifestPath, contiguous, engine_frames: frames.map(frame => frame.engine_frame), files});
}
Write('capture_integrity.json', {status: 'PASS', checks,
  limitations: ['Integer PNG transport integrity only; source bindings, channel interpretation and image/visual correctness require separate analysis.']});
if (process.env.AILU_BLENDER_CAPTURE_SAVE_SCENE === '1') {
  const before = await Rpc('editor.get_state');
  const saved = await Rpc('scene.save');
  const after = await Rpc('editor.get_state');
  Write('persistence.json', {status: after.scene_has_unsaved_edits === false ? 'PASS' : 'FAIL', before, saved, after,
    scene_uri: 'project://scene/empty.almap', scope: 'Saved isolated Performance Runner project; fresh-process reopen is a separate gate.'});
  if (after.scene_has_unsaved_edits !== false) throw Error('Isolated scene remains dirty after scene.save');
}
