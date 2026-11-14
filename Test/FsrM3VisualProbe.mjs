import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';
const original = await Rpc('editor.get_scene_camera'); Write('original_camera.json', original);
const startup_frame = (await Rpc('editor.get_scene_camera')).frame;
for (let startup_attempt = 0; ; ++startup_attempt) {
  if ((await Rpc('editor.get_scene_camera')).frame >= startup_frame + 8) break;
  if (startup_attempt >= 400) throw Error('Startup frame warm-up timed out');
  await Delay(250);
}
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, sr_mode: 0, aa_mode: 0, snap: true});
  await Delay(3000);
  Write('fixture_entities.json', await Rpc('scene.query_entities', {name: 'M3', name_match: 'contains'}));
  for (const [name, guid] of [['water_material', 'abcb7c17-1767-4b43-9850-f7a36a428b96'], ['grass_material', '58ec7c7a-220d-4d5c-a84d-dcc7faaf38e5'],
    ['grass_mesh', '38aeba40-8fc5-48c3-a785-739a107a9629']]) {
    Write(name + '.json', await Rpc('asset.inspect', {asset_guid: guid}));
  }
  await Capture('probe_final', 'FinalBlit', 2, {output_format: 'png'});
  await Rpc('render.capture_window', {output_directory: path.join(process.argv[3], 'native_window')});
  for (let i = 0; i < 100; ++i) {const state = await Rpc('render.capture_status'); if (state.state === 'completed') break; await Delay(100);}
  Write('completed.json', {scope: 'Independent material/geometry visibility probe; no full M3 visual acceptance claim'});
} finally {
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
