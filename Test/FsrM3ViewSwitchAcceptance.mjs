import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';
const [project, output] = process.argv.slice(2);
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const original = await Rpc('editor.get_scene_camera'); Write('original_camera.json', original);
function Click(x) {execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
  '-TargetPid', String(session.pid), '-Action', 'click', '-X', String(x), '-Y', '20'], {windowsHide: true, timeout: 30000});}
async function Stop() {
  for (let i = 0; i < 6; ++i) {Click(794); await Delay(500); if ((await Rpc('editor.get_state')).editor_mode === 'edit') return;}
  throw Error('Native Stop failed');
}
async function WaitFrames(count) {
  const begin = (await Rpc('editor.get_scene_camera')).frame;
  for (let i = 0; i < 400; ++i) {await Delay(250); if ((await Rpc('editor.get_scene_camera')).frame >= begin + count) return;}
  throw Error('Frame wait failed');
}
let playing = false;
try {
  await WaitFrames(8);
  const observations = [], main_ids = new Set();
  for (let index = 0; index < 10; ++index) {
    const scene_quality = index % 3, main_quality = (index + 1) % 3;
    await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, sr_mode: 2,
      sr_quality: scene_quality, aa_mode: 2, snap: true, reset_history: true});
    await Delay(700);
    const scene = await Rpc('editor.get_scene_camera');
    if (!scene.fsr_active || scene.sr_quality !== scene_quality) throw Error('Scene FSR inactive');
    await Capture('view_' + index + '_scene_vendor', 'SuperResolutionEvaluate', 4);
    Click(494); await Delay(1000); playing = (await Rpc('editor.get_state')).editor_mode === 'play';
    if (!playing) throw Error('Native Play failed');
    await Rpc('editor.main_camera', {sr_mode: 2, sr_quality: main_quality, aa_mode: 2});
    await Delay(700); const main = await Rpc('editor.main_camera');
    if (!main.fsr_active || main.sr_quality !== main_quality || main.camera_id === scene.camera_id || main_ids.has(main.camera_id))
      throw Error('Main runtime history identity or quality mismatch');
    main_ids.add(main.camera_id);
    await Capture('view_' + index + '_main_vendor', 'SuperResolutionEvaluate', 4);
    await Capture('view_' + index + '_main_final', 'FinalBlit', 8, {output_format: 'png'});
    observations.push({index, scene, main}); Write('view-observations.json', observations);
    await Stop(); playing = false; await WaitFrames(8);
    console.log('Scene/Main roundtrip', index);
  }
  await Rpc('editor.set_scene_camera', {sr_mode: 0, aa_mode: 0}); await WaitFrames(260);
  Write('idle_end.json', await Rpc('editor.get_scene_camera'));
  Write('completed.json', {scope: '10 actual Scene/Main primary-view Play/Stop transitions; current pipeline renders one primary camera, not simultaneous SR viewports'});
} catch(error) {Write('driver-failure.json', {message: String(error), stack: error.stack}); throw error;}
finally {
  if (playing) await Stop();
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode, sr_quality: original.sr_quality,
    render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
