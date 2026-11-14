import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const original = await Rpc('editor.get_scene_camera');
const state = await Rpc('editor.get_state');
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
Write('original_camera.json', original);
Write('original_state.json', state);
const observations = [];
let undo_count = 0;
async function WaitCapture(name) {
  for (let attempt = 0; attempt < 100; ++attempt) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'completed') { Write(name + '_status.json', status); return; }
    if (status.state === 'failed') throw Error(JSON.stringify(status));
    await Delay(100);
  }
  throw Error('Capture timeout: ' + name);
}
async function Sweep(name, direction, entity = null) {
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 2, reset_history: true});
  await Delay(700);
  await Rpc('render.capture_pass', {pass_name: 'SuperResolutionEvaluate', frame_count: 64,
    capture_output: false, access_index: 2, output_format: 'dds_native',
    output_directory: path.join(output, name), file_prefix: name});
  for (let index = 0; index < 24; ++index) {
    if (entity) {
      await Rpc('scene.set_property', {target: {kind: 'component', scene_guid: state.scene_guid,
        entity_guid: entity.entity_guid, component_type: 'Ailu.ECS.TransformComponent'},
        property_path: '_local_transform._position', value: [direction[0] * index * .03, 2 + direction[1] * index * .03,
          direction[2] * index * .03]});
      ++undo_count;
    } else {
      await Rpc('editor.set_scene_camera', {position: pose.position.map((value, axis) => value + direction[axis] * index * .03), snap: false});
    }
    observations.push({name, step: index, camera: await Rpc('editor.get_scene_camera')});
    await Delay(40);
  }
  await WaitCapture(name);
  Write('motion_observations.json', observations);
}
const startup_frame = (await Rpc('editor.get_scene_camera')).frame;
for (let startup_attempt = 0; ; ++startup_attempt) {
  if ((await Rpc('editor.get_scene_camera')).frame >= startup_frame + 8) break;
  if (startup_attempt >= 400) throw Error('Startup frame warm-up timed out');
  await Delay(250);
}
try {
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 2, aa_mode: 2});
  await Delay(1500);
  const fsr = await Rpc('editor.get_scene_camera');
  Write('fsr_camera.json', fsr);
  if (!fsr.fsr_active || fsr.dlss_active || fsr.temporal_mode !== 3) throw Error('FSR and TAA mode resolution failed');
  await Capture('fsr_final', 'FinalBlit', 16, {output_format: 'png'});
  await Rpc('editor.set_scene_camera', {position: [8, 4, -7], reset_history: true, snap: true});
  await Delay(500);
  const cut = await Rpc('editor.get_scene_camera');
  Write('cut_camera.json', cut);
  if (cut.history_reset_revision !== fsr.history_reset_revision + 1) throw Error('Camera cut must advance history revision once');
  await Capture('cut_final', 'FinalBlit', 16, {output_format: 'png'});
  const settled = await Rpc('editor.get_scene_camera');
  if (settled.history_reset_revision !== cut.history_reset_revision) throw Error('Stationary camera repeated history reset');
  const yaw = pose.yaw_degrees * Math.PI / 180;
  const pitch = pose.pitch_degrees * Math.PI / 180;
  const right = [Math.cos(yaw), 0, -Math.sin(yaw)];
  const up = [Math.sin(yaw) * Math.sin(pitch), Math.cos(pitch), Math.cos(yaw) * Math.sin(pitch)];
  await Sweep('camera_right_motion', right);
  await Sweep('camera_up_motion', up);
  const meshes = await Rpc('scene.query_entities', {required_components: ['Ailu.ECS.StaticMeshComponent'], limit: 32});
  if (!meshes.items.length) throw Error('No dynamic-object fixture');
  Write('moving_entity_before.json', await Rpc('scene.inspect_entity', {entity_guid: meshes.items[0].entity_guid,
    include_components: false, include_properties: false}));
  await Sweep('object_right_motion', right, meshes.items[0]);
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  Write('moving_entity_after.json', await Rpc('scene.inspect_entity', {entity_guid: meshes.items[0].entity_guid,
    include_components: false, include_properties: false}));
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 1});
  await Delay(2000);
  const dlss = await Rpc('editor.get_scene_camera');
  Write('dlss_camera.json', dlss);
  if (!dlss.dlss_active || dlss.fsr_active || dlss.temporal_mode !== 2) throw Error('DLSS did not activate');
  await Capture('dlss_final', 'FinalBlit', 32, {output_format: 'png'});
  Write('dlss_timings.json', await Rpc('render.gpu_timings'));
  await Rpc('editor.set_scene_camera', {sr_mode: 0, aa_mode: 2});
  await Delay(1000);
  const taa = await Rpc('editor.get_scene_camera');
  Write('taa_camera.json', taa);
  if (taa.temporal_mode !== 1 || taa.fsr_active || taa.dlss_active) throw Error('TAA did not restore');
  await Capture('taa_output', 'TemporalAA', 8);
  await Rpc('editor.set_scene_camera', {sr_mode: 0, aa_mode: 0});
  await Delay(500);
  const spatial = await Rpc('editor.get_scene_camera');
  Write('spatial_camera.json', spatial);
  if (spatial.temporal_mode !== 0 || spatial.jitter.some(value => value !== 0)) throw Error('Spatial retained temporal jitter');
  Write('completed.json', {scope: 'FSR/TAA exclusion, explicit cut, camera/object MV, DLSS/TAA/Spatial restoration'});
} finally {
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode,
    aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
  Write('restored_state.json', await Rpc('editor.get_state'));
}
