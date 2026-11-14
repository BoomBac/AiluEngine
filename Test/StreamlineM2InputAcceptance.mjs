import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
async function WaitFrames(count) {
  const begin = (await Rpc('editor.get_scene_camera')).frame;
  const deadline = Date.now() + 240000;
  while ((await Rpc('editor.get_scene_camera')).frame < begin + count) {
    if (Date.now() > deadline) throw Error('Frame warm-up timed out');
    await Delay(200);
  }
}
async function WaitCapture(name) {
  const deadline = Date.now() + 240000;
  for (;;) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'completed') { Write(name + '_status.json', status); return; }
    if (status.state === 'failed' || Date.now() > deadline) throw Error('Input capture failed: ' + JSON.stringify(status));
    await Delay(200);
  }
}
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
try {
  await WaitFrames(12);
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 1, sr_quality: 0, aa_mode: 2, reset_history: true});
  await WaitFrames(12);
  const meshes = await Rpc('scene.query_entities', {required_components: ['Ailu.ECS.StaticMeshComponent'], limit: 128});
  if (!meshes.items.length || meshes.has_more) throw Error('Input oracle requires a bounded mesh fixture');
  const geometry = [];
  for (let begin = 0; begin < meshes.items.length; begin += 4) {
    const snapshot = await Rpc('scene.inspect_entity', {entity_guids: meshes.items.slice(begin, begin + 4).map(item => item.entity_guid),
      include_mesh_data: true, include_components: false, include_properties: false});
    geometry.push(...snapshot.items);
  }
  Write('fixture_geometry.json', geometry);
  Write('static_camera.json', await Rpc('editor.get_scene_camera'));
  // Re-arm the existing short jitter diagnostic without changing AA or requesting a history reset.
  await Rpc('editor.set_scene_camera', {aa_mode: 2});
  await Capture('static_depth', 'SuperResolutionEvaluate', 16, {capture_output: false, access_index: 1});
  await Capture('static_mv', 'SuperResolutionEvaluate', 16, {capture_output: false, access_index: 2});
  const yaw = pose.yaw_degrees * Math.PI / 180;
  const target = pose.position.map((value, axis) => value + .3 * [Math.cos(yaw), 0, -Math.sin(yaw)][axis]);
  const transitions = [];
  for (let index = 0; index < 2; ++index) {
    const before = await Rpc('editor.get_scene_camera');
    await Rpc('render.capture_pass', {pass_name: 'SuperResolutionEvaluate', frame_count: 64, output_format: 'dds_native',
      capture_output: false, access_index: 2, output_directory: path.join(output, 'jump_' + index + '_mv'), file_prefix: 'jump_' + index + '_mv'});
    await Delay(120);
    const moved = await Rpc('editor.set_scene_camera', {position: index === 0 ? target : pose.position, snap: true});
    await WaitCapture('jump_' + index + '_mv');
    await WaitFrames(8);
    const after = await Rpc('editor.get_scene_camera');
    if (after.history_reset_revision !== before.history_reset_revision) throw Error('Small translation unexpectedly reset history');
    transitions.push({before, moved, after});
    Write('transitions.json', transitions);
  }
  await Capture('settled_final', 'FinalBlit', 8, {output_format: 'png'});
  Write('completed.json', {scope: 'Independent CPU triangle/depth ray oracle, stationary jitter-free MV, bidirectional single-frame camera translation'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, sr_quality: original.sr_quality, render_scale: original.render_scale, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
