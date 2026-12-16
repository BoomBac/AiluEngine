import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write, Capture, Delay} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, expectedPidText, sentinel] = process.argv.slice(2);
const expectedPid = Number(expectedPidText);
const reference = JSON.parse(fs.readFileSync(path.join(output, 'material_reference.json'), 'utf8'));
const deadline = Date.now() + 3600000;
while (!fs.existsSync(sentinel)) {
  if (Date.now() > deadline) throw Error('Timed out waiting for current applied End');
  await Delay(100);
}
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
if (session.pid !== expectedPid) throw Error('Owned Editor session mismatch');
const queried = [];
for (let offset = 0;;) {
  const page = await Rpc('scene.query_entities', {offset, limit: 64});
  queried.push(...page.items);
  if (!page.has_more) break;
  if (!page.items.length || queried.length > 200000) throw Error('Invalid scene pagination');
  offset += page.items.length;
}
const expected = [
  ...reference.objects,
  ...(reference.static_merge ? [] : reference.instances),
  ...(reference.static_merge?.batches ?? []),
];
const present = new Set(queried.map(item => item.entity_guid));
const missing = expected.filter(item => !present.has(item.guid));
if (missing.length) throw Error('Expected renderable entities missing: ' + JSON.stringify(missing.map(item => item.name)));
const inspections = [];
for (let offset = 0; offset < expected.length; offset += 32) {
  const result = await Rpc('scene.inspect_entities', {entity_guids: expected.slice(offset, offset + 32).map(item => item.guid),
    include_components: false, include_mesh_summary: true});
  inspections.push(...result.items);
}
Write('material_engine_snapshot.json', {queried_entities: queried, inspections, editor_pid: expectedPid});
let original;
let test;
let restored;
let failure = null;
try {
  original = await Rpc('editor.get_scene_camera');
  const pose = reference.synthetic ? {position: [0, 8, -8], pitch_degrees: 45, yaw_degrees: 0,
    fov_degrees: 60, aa_mode: 0, snap: true} : JSON.parse(fs.readFileSync(path.join(output, 'fixture/camera.json'), 'utf8'));
  await Rpc('editor.set_scene_camera', pose);
  await Delay(1800);
  test = await Rpc('editor.get_scene_camera');
  await Capture('material_albedo', 'DeferedGeometryPass', 3,
    {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png'});
  await Capture('material_final', 'DeferredLightingPass', 3, {resource_name: '_CameraColorAttachmentA', camera_ordinal: 0});
} catch (error) {
  failure = String(error);
} finally {
  if (original) {
    await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
      yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode, snap: true});
    restored = await Rpc('editor.get_scene_camera');
  }
  Write('material_capture.json', {status: failure ? 'FAIL' : 'PASS', failure, original_camera: original,
    test_camera: test, restored_camera: restored});
}
if (failure) throw Error(failure);
if (reference.synthetic) {
  fs.writeFileSync(path.join(output, 'material_baseline_ready'), 'ready');
  const observerSteps = [];
  const oldRpcTimeout = process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS;
  // Rpc owns retry/transport policy; bound each attempt during these small read-only observations.
  process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '1000';
  const transitions = ['transform_changed', 'transform_restored', 'material_rebind_changed', 'material_rebind_restored',
    'mesh_vertex_changed', 'mesh_vertex_restored'];
  const atomicWrite = (name, value) => {
    const target = path.join(output, name);
    fs.writeFileSync(target + '.writing', JSON.stringify(value, null, 2));
    fs.renameSync(target + '.writing', target);
  };
  try {
    for (const token of transitions) {
      let command;
      let actual;
      let rpcCalls = 0;
      let rpcWallUs = 0;
      let matched = false;
      const stepDeadline = Date.now() + 30000;
      const commandPath = path.join(output, 'incremental_step_command.json');
      while (Date.now() < stepDeadline) {
        if (fs.existsSync(commandPath)) {
          const value = JSON.parse(fs.readFileSync(commandPath, 'utf8'));
          if (value.token === token) {
            command = value;
            break;
          }
        }
        if (fs.existsSync(path.join(output, 'incremental_latency_failed.json'))) {
          throw Error(fs.readFileSync(path.join(output, 'incremental_latency_failed.json'), 'utf8'));
        }
        await Delay(50);
      }
      if (!command) throw Error('No incremental source command: ' + token);
      const observerStart = process.hrtime.bigint();
      try {
        const liveSession = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
        if (liveSession.pid !== expectedPid) throw Error('Owned Editor changed during incremental observation');
        const expected = command.expected;
        const near = (left, right) => Array.isArray(left) && Array.isArray(right) && left.length === right.length &&
          left.every((value, index) => Number.isFinite(value) && Number.isFinite(right[index]) && Math.abs(value - right[index]) <= expected.tolerance);
        while (Date.now() < stepDeadline) {
          const rpcStart = process.hrtime.bigint();
          actual = await Rpc('scene.inspect_entity', {entity_guid: expected.entity_guid, include_components: false, include_mesh_data: true});
          rpcWallUs += Number(process.hrtime.bigint() - rpcStart) / 1000;
          ++rpcCalls;
          const slots = actual.mesh_data?.material_slots;
          const vertices = actual.mesh_data?.vertices;
          matched = actual.entity_guid === expected.entity_guid && near(actual.world_transform?.position, expected.position) &&
            Array.isArray(slots) && slots.length === expected.material_source_guids.length &&
            slots.every((slot, index) => slot.source_guid === expected.material_source_guids[index] && slot.is_fallback === false) &&
            Array.isArray(vertices) && vertices.length === expected.vertices.length && vertices.every((value, index) => near(value, expected.vertices[index]));
          if (matched) break;
          await Delay(50);
        }
        if (!matched) throw Error('Engine incremental state did not converge: ' + token);
        const result = {schema_version: 1, token, run_id: command.run_id, status: 'PASS', editor_pid: expectedPid,
          kind: command.kind, phase: command.phase, expected, actual, rpc_calls: rpcCalls, rpc_wall_us_sum: rpcWallUs,
          observer_window_us: Number(process.hrtime.bigint() - observerStart) / 1000, poll_period_ms: 50,
          evidence_level: 'observed CPU entity state; no FullSync End, per-phase Engine timing or GPU completion',
          limitations: 'RPC retries are included in wall time; rpc_calls counts observer calls, not underlying retry attempts. No cross-process clock subtraction.'};
        observerSteps.push(result);
        atomicWrite('incremental_step_ack_' + token + '.json', result);
      } catch (error) {
        const result = {schema_version: 1, token, run_id: command.run_id, status: 'FAIL', editor_pid: expectedPid,
          error: String(error), actual, expected: command.expected, rpc_calls: rpcCalls, rpc_wall_us_sum: rpcWallUs};
        observerSteps.push(result);
        atomicWrite('incremental_step_ack_' + token + '.json', result);
        throw error;
      } finally {
        Write('incremental_observer.json', {schema_version: 1, status: observerSteps.some(item => item.status === 'FAIL') ? 'FAIL'
          : observerSteps.length === 6 && observerSteps.every(item => item.status === 'PASS') ? 'PASS' : 'INCOMPLETE', editor_pid: expectedPid, steps: observerSteps});
      }
    }
  } catch (error) {
    Write('incremental_observer.json', {schema_version: 1, status: 'FAIL', error: String(error), editor_pid: expectedPid, steps: observerSteps});
    throw error;
  } finally {
    if (oldRpcTimeout === undefined) delete process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS;
    else process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = oldRpcTimeout;
  }
  const mutationDeadline = Date.now() + 30000;
  const sent = path.join(output, 'material_mutation_sent.json');
  while (!fs.existsSync(sent)) {
    const failed = path.join(output, 'material_mutation_failed.json');
    if (fs.existsSync(failed)) throw Error(fs.readFileSync(failed, 'utf8'));
    if (Date.now() > mutationDeadline) throw Error('Timed out waiting for source material mutations');
    await Delay(50);
  }
  const changedNames = new Set(JSON.parse(fs.readFileSync(sent, 'utf8')).objects);
  const updated = JSON.parse(fs.readFileSync(path.join(output, 'material_mutation_reference.json'), 'utf8'));
  const changed = updated.objects.filter(item => changedNames.has(item.name));
  let mutated = [];
  let applied = false;
  while (Date.now() < mutationDeadline) {
    const response = await Rpc('scene.inspect_entities', {entity_guids: changed.map(item => item.guid),
      include_components: false, include_mesh_summary: true});
    mutated = response.items;
    applied = changed.every(item => {
      const actual = mutated.find(candidate => candidate.entity_guid === item.guid)?.mesh_data?.material_slots ?? [];
      return item.geometry.used_slots.every((slot, ordinal) => actual[ordinal]?.source_guid === item.geometry.materials[slot]?.guid &&
        actual[ordinal]?.is_fallback === false);
    });
    if (applied) break;
    await Delay(100);
  }
  if (!applied) throw Error('Native Engine material mutation did not converge');
  const replacements = new Map(mutated.map(item => [item.entity_guid, item]));
  Write('material_mutation_engine_snapshot.json', {queried_entities: queried,
    inspections: inspections.map(item => replacements.get(item.entity_guid) ?? item), editor_pid: expectedPid});
  try {
    await Rpc('editor.set_scene_camera', {position: test.target_position, pitch_degrees: test.pitch_degrees,
      yaw_degrees: test.yaw_degrees, fov_degrees: test.fov_degrees, aa_mode: test.aa_mode, snap: true});
    await Delay(600);
    await Capture('material_albedo_mutated', 'DeferedGeometryPass', 3,
      {resource_name: '_GBuffer1', access_index: 1, camera_ordinal: 0, output_format: 'png'});
    Write('material_mutation_capture.json', {status: 'PASS', test_camera: test});
  } finally {
    await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
      yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode, snap: true});
    fs.writeFileSync(path.join(output, 'material_mutation_checked'), 'checked');
  }
}
console.log(JSON.stringify({status: 'PASS', inspected: inspections.length, capture: true}));
