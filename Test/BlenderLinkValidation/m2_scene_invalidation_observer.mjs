// Read-only Engine observer. The existing validation runner owns Editor/Blender and the applied-End sentinel.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {Rpc, Write, Capture, Delay} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, pidText, sentinel] = process.argv.slice(2);
const expectedPid = Number(pidText);
const reference = JSON.parse(fs.readFileSync(path.join(output, 'material_reference.json'), 'utf8'));
const originalRpcTimeout = process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS;
process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '1000';
const summary = {schema_version: 1, status: 'INCOMPLETE', checks: [], steps: [],
  limits: ['CPU scene inspection and maintenance counters; no GPU fence-completion claim.',
    'Snapshots use serial existing read-only RPCs; camera.frame bounds progress but is not an atomic scene snapshot.',
    'Texture/world checks inspect asset dependencies and actual persisted source bytes; loaded Texture pointer/texels are not exposed.',
    'Captures are optional transport/manifests; source material factor is independently checked through CPU material slots.',
    'Save/reopen and same-pointer geometry mutation are separate CPU/native fixtures, not produced by Blender immutable mesh replacement.']};
const fields = ['scene_edit_revision', 'scene_structure_revision', 'scene_has_unsaved_edits', 'entity_count',
  'tlas_rebuild_count', 'software_geometry_rebuild_count'];
let lastActualEntity = null;
let lastActualWrite = 0;
const writeAtomic = (name, value) => {
  const destination = path.join(output, name);
  fs.writeFileSync(destination + '.writing', JSON.stringify(value, null, 2));
  fs.renameSync(destination + '.writing', destination);
};
const read = name => {
  try { return JSON.parse(fs.readFileSync(path.join(output, name), 'utf8')); }
  catch (error) {
    if (['ENOENT', 'EACCES', 'EPERM', 'EBUSY'].includes(error.code)) return null;
    throw error;
  }
};
async function WaitFile(name, predicate, timeout = 60000) {
  const deadline = Date.now() + timeout;
  while (Date.now() < deadline) {
    const value = read(name);
    if (value && predicate(value)) return value;
    const failed = read('m2_scene_invalidation_sender_failed.json');
    if (failed) throw Error('Sender failed: ' + JSON.stringify(failed));
    await Delay(25);
  }
  throw Error('Timed out waiting for ' + name);
}
async function Sample() {
  const state = await Rpc('editor.get_state');
  const camera = await Rpc('editor.get_scene_camera');
  for (const field of fields) {
    if (!(field in state)) throw Error('Required actual state field unavailable: ' + field);
  }
  if (!Number.isFinite(Number(camera.frame))) throw Error('Engine frame unavailable');
  if (state.editor_mode !== 'edit') throw Error('Expected disposable editing scene');
  return {state, frame: Number(camera.frame)};
}
async function Stable(timeout = 30000) {
  const deadline = Date.now() + timeout;
  let start = null, previous = null, equal = 0;
  const samples = [];
  while (Date.now() < deadline) {
    const value = await Sample();
    const key = JSON.stringify(fields.map(field => value.state[field]));
    samples.push(value);
    if (samples.length > 8) samples.shift();
    if (key !== previous) { start = value.frame; equal = 0; previous = key; }
    else ++equal;
    if (equal >= 2 && value.frame >= start + 3) return {...value, last_samples: samples};
    await Delay(40);
  }
  throw Error('Scene maintenance did not settle across advancing frames: ' + JSON.stringify(samples));
}
const near = (actual, expected, tolerance = 1e-4) => {
  if (Array.isArray(expected)) return Array.isArray(actual) && expected.length === actual.length && expected.every((value, index) => near(actual[index], value, tolerance));
  if (typeof expected === 'number') return typeof actual === 'number' && Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance;
  return actual === expected;
};
async function Resolve(description) {
  if (description.guid) return description.guid;
  const found = await Rpc('scene.query_entities', {name: description.name, name_match: 'exact', limit: 8});
  if (found.items.length !== 1) throw Error('Expected one entity by name: ' + description.name);
  return found.items[0].entity_guid;
}
async function Inspect(expected) {
  const actual = {entities: [], assets: [], files: []};
  for (const description of expected.entities ?? []) {
    const guid = await Resolve(description);
    const hasMeshExpectation = !!description.mesh_arrays || (description.fields ?? []).some(item => item.path[0] === 'mesh_data');
    const value = await Rpc('scene.inspect_entity', {entity_guid: guid, include_properties: true,
      include_components: true, include_mesh_summary: hasMeshExpectation, include_mesh_data: !!description.mesh_arrays});
    lastActualEntity = {entity_guid: value.entity_guid, name: value.name, visible: value.visible, parent_guid: value.parent_guid,
      world_transform: value.world_transform, mesh_data: value.mesh_data ? {
        mesh_guid: value.mesh_data.mesh_guid, vertex_count: value.mesh_data.vertex_count, triangle_count: value.mesh_data.triangle_count,
        material_slots: value.mesh_data.material_slots?.slice(0, 32)} : null};
    if (Date.now() - lastActualWrite >= 5000) {
      writeAtomic('m2_observer_last_actual.json', {observed_unix_ms: Date.now(), entity: lastActualEntity});
      lastActualWrite = Date.now();
    }
    if (description.parent_name && value.parent_guid !== await Resolve({name: description.parent_name})) throw Error('Actual parent identity did not match: ' + description.parent_name);
    for (const assertion of description.fields ?? []) {
      const found = assertion.path.reduce((current, key) => current?.[key], value);
      if (!near(found, assertion.value, assertion.tolerance)) throw Error('Entity mismatch ' + JSON.stringify({description, assertion, found, actual_entity: lastActualEntity}));
    }
    for (const request of description.components ?? []) {
      const component = value.components.find(item => item.type === request.type);
      if (!component) throw Error('Missing actual component: ' + request.type);
      for (const [key, wanted] of Object.entries(request.properties)) {
        if (!near(component.properties?.[key], wanted)) throw Error('Component mismatch ' + JSON.stringify({guid, type: request.type, key, wanted, actual: component.properties?.[key]}));
      }
    }
    actual.entities.push(value);
  }
  for (const request of expected.assets ?? []) {
    const asset = await Rpc('asset.inspect', {asset_path: request.path});
    actual.assets.push(asset);
    if (request.consumer) {
      const consumer = await Rpc('asset.inspect', {asset_path: request.consumer});
      if (!consumer.dependencies.some(item => item.asset_guid === asset.asset_guid)) throw Error('Material dependency does not reference imported texture');
    }
  }
  for (const request of expected.files ?? []) {
    const file = path.resolve(project, request.relative);
    if (!file.startsWith(path.resolve(project) + path.sep)) throw Error('File expectation escapes disposable project');
    const sha256 = crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
    if (sha256 !== request.sha256) throw Error('Actual persisted texture bytes mismatch: ' + file);
    actual.files.push({file, sha256});
  }
  if (expected.shared_mesh) {
    const pair = actual.entities.filter(item => expected.shared_mesh.includes(item.entity_guid));
    if (pair.length !== 2 || !pair[0].mesh_data?.mesh_guid || pair[0].mesh_data.mesh_guid !== pair[1].mesh_data?.mesh_guid) {
      throw Error('Expected actual shared mesh asset identity: ' + JSON.stringify(pair));
    }
  }
  return actual;
}
async function Converge(expected) {
  const deadline = Date.now() + 30000;
  let last;
  while (Date.now() < deadline) {
    try { return await Inspect(expected); }
    catch (error) { last = String(error); }
    await Delay(40);
  }
  const assetDiagnostics = [];
  const sourceGuids = [...new Set((expected.entities ?? []).flatMap(entity => (entity.fields ?? [])
    .filter(item => item.path.at(-1) === 'source_guid').map(item => item.value)))].slice(0, 4);
  for (const guid of sourceGuids) {
    const uri = 'project://BlenderLiveLink/' + reference.session_guid + '/Materials/' + guid + '.alasset';
    try { assetDiagnostics.push({source_guid: guid, uri, actual: await Rpc('asset.inspect', {asset_path: uri})}); }
    catch (error) { assetDiagnostics.push({source_guid: guid, uri, error: String(error)}); }
  }
  summary.last_convergence_failure = {last_error: last, actual_entity: lastActualEntity, material_asset_diagnostics: assetDiagnostics};
  writeAtomic('m2_observer_last_actual.json', summary.last_convergence_failure);
  throw Error('Actual CPU/source state did not converge: ' + last);
}
let originalCamera;
try {
  const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
  if (session.pid !== expectedPid) throw Error('Owned Editor PID mismatch');
  const deadline = Date.now() + 180000;
  while (!fs.existsSync(sentinel)) {
    if (Date.now() > deadline) throw Error('No current Engine-applied End sentinel');
    await Delay(50);
  }
  const queried = [];
  for (let offset = 0;;) {
    const page = await Rpc('scene.query_entities', {offset, limit: 64});
    queried.push(...page.items);
    if (!page.has_more) break;
    if (!page.items.length || queried.length > 200000) throw Error('Invalid pagination');
    offset += page.items.length;
  }
  const wanted = [...reference.objects, ...(reference.static_merge ? [] : reference.instances), ...(reference.static_merge?.batches ?? [])];
  const inspections = [];
  for (let index = 0; index < wanted.length; index += 32) {
    const result = await Rpc('scene.inspect_entities', {entity_guids: wanted.slice(index, index + 32).map(item => item.guid), include_components: false, include_mesh_summary: true});
    inspections.push(...result.items);
  }
  Write('material_engine_snapshot.json', {inspections, queried_entities: queried, editor_pid: expectedPid});
  writeAtomic('m2_initial_snapshot_ready.json', {status: 'PASS', editor_pid: expectedPid});
  const setup = await WaitFile('m2_setup_sent.json', value => value.schema_version === 1);
  await Converge(setup.expected);
  summary.setup = {command: setup, actual: await Inspect(setup.expected), stable: await Stable()};
  const capture = process.env.AILU_BLENDER_M2_CAPTURE === '1';
  if (capture) {
    originalCamera = await Rpc('editor.get_scene_camera');
    await Rpc('editor.set_scene_camera', {position: [0, 8, -8], pitch_degrees: 45, yaw_degrees: 0, fov_degrees: 60, aa_mode: 0, snap: true});
    await Stable();
    await Capture('m2_baseline_albedo', 'DeferedGeometryPass', 3, {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png'});
    summary.capture_camera = await Rpc('editor.get_scene_camera');
    summary.captures = [{name: 'm2_baseline_albedo', status: 'CAPTURED', image_analysis: 'NOT_RUN'}];
  }
  writeAtomic('m2_observer_ready.json', {status: 'PASS', run_id: setup.run_id});
  for (let index = 0; index < setup.step_count; ++index) {
    const command = await WaitFile('m2_step_prepare.json', value => value.run_id === setup.run_id && value.index === index);
    const before = await Stable();
    const assetsBefore = [];
    for (const item of command.expected.assets ?? []) assetsBefore.push(await Rpc('asset.inspect', {asset_path: item.path}));
    writeAtomic('m2_step_ready_' + index + '.json', {status: 'PASS', token: command.token, run_id: setup.run_id});
    const step = {index, token: command.token, command, before, status: 'INCOMPLETE'};
    summary.steps.push(step);
    try {
      await WaitFile('m2_step_applied_' + index + '.json', value => value.run_id === setup.run_id && value.token === command.token);
      step.actual = await Converge(command.expected);
      step.after = await Stable();
      step.delta = Object.fromEntries(['scene_edit_revision', 'scene_structure_revision', 'tlas_rebuild_count', 'software_geometry_rebuild_count']
        .map(field => [field, Number(step.after.state[field]) - Number(before.state[field])]));
      for (const [field, rule] of Object.entries(command.counter_rules)) {
        const actual = step.delta[field];
        const pass = Number.isFinite(actual) && actual >= rule.min && (rule.max === null || actual <= rule.max);
        const check = {token: command.token, field, actual, expected: rule, pass};
        summary.checks.push(check);
        if (!pass) throw Error('Unexpected maintenance/document counter delta: ' + JSON.stringify(check));
      }
      if (command.document_changed && !step.after.state.scene_has_unsaved_edits) throw Error('Actual editing Scene failed to retain unsaved document edits');
      for (let assetIndex = 0; assetIndex < (command.expected.assets?.length ?? 0); ++assetIndex) {
        if (command.expected.assets[assetIndex].changed && !(Number(step.actual.assets[assetIndex].published_revision) > Number(assetsBefore[assetIndex].published_revision))) {
          throw Error('Texture/world publication revision did not advance');
        }
      }
      if (capture && command.token === 'material_factor_changed') {
        await Capture('m2_factor_albedo', 'DeferedGeometryPass', 3, {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png'});
        summary.captures.push({name: 'm2_factor_albedo', status: 'CAPTURED', image_analysis: 'NOT_RUN'});
      }
      step.status = 'PASS';
      writeAtomic('m2_step_ack_' + index + '.json', {status: 'PASS', token: command.token, run_id: setup.run_id, delta: step.delta});
    } catch (error) {
      step.status = 'FAIL'; step.error = String(error);
      writeAtomic('m2_step_ack_' + index + '.json', {status: 'FAIL', token: command.token, run_id: setup.run_id, error: String(error)});
      throw error;
    } finally { Write('m2_scene_invalidation.json', summary); }
  }
  const sender = await WaitFile('m2_scene_invalidation_sender.json', value => value.run_id === setup.run_id && value.status !== 'INCOMPLETE');
  if (sender.status !== 'PASS' || !sender.source_restored) throw Error('Source restoration/sender failed: ' + JSON.stringify(sender));
  summary.sender = sender;
  summary.status = 'PASS';
} catch (error) {
  summary.status = 'FAIL'; summary.error = String(error);
  throw error;
} finally {
  try {
    if (originalCamera) {
      await Rpc('editor.set_scene_camera', {position: originalCamera.target_position, pitch_degrees: originalCamera.pitch_degrees,
        yaw_degrees: originalCamera.yaw_degrees, fov_degrees: originalCamera.fov_degrees, aa_mode: originalCamera.aa_mode, snap: true});
    }
  } catch (error) {
    summary.status = 'FAIL'; summary.camera_restoration_error = String(error);
  } finally {
    if (originalRpcTimeout === undefined) delete process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS;
    else process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = originalRpcTimeout;
    Write('m2_scene_invalidation.json', summary);
  }
}
