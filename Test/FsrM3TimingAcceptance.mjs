import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';
const [project, output] = process.argv.slice(2);
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
function Resize(width, height) {
  return JSON.parse(execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', 'resize', '-X', String(width), '-Y', String(height)], {windowsHide: true, timeout: 30000}));
}
async function WaitFrames(count) {
  const first = (await Rpc('editor.get_scene_camera')).frame, deadline = Date.now() + 90000;
  while (Date.now() < deadline) { await Delay(250); if ((await Rpc('editor.get_scene_camera')).frame >= first + count) return; }
  throw Error('GPU timing warm-up frame timeout');
}
let playing = false;
async function Main() { return await Rpc('editor.main_camera'); }
function Click(x) { execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
  '-TargetPid', String(session.pid), '-Action', 'click', '-X', String(x), '-Y', '20'], {windowsHide: true, timeout: 30000}); }
try {
  await WaitFrames(8);
  Click(494); await Delay(1200);
  playing = (await Rpc('editor.get_state')).editor_mode === 'play';
  if (!playing) throw Error('Native Play failed');
  Write('workspace_promotion.json', await Rpc('editor.workspace', {action: 'open', type_name: 'Ailu::Editor::GameView'}));
  await Rpc('editor.main_camera', {sr_mode: 0, aa_mode: 0});
  let window = Resize(1920, 1080), previous = null;
  const sizing = [];
  for (let attempt = 0; attempt < 8; ++attempt) {
    await Delay(900);
    const camera = await Main();
    sizing.push({window, camera}); Write('sizing.json', sizing);
    if (camera.output_width === 1920 && camera.output_height === 1080) break;
    let sx = .55, sy = .7;
    if (previous) {
      if (window.width !== previous.window.width) sx = (camera.output_width - previous.camera.output_width) / (window.width - previous.window.width);
      if (window.height !== previous.window.height) sy = (camera.output_height - previous.camera.output_height) / (window.height - previous.window.height);
    }
    const width = Math.round(window.width + (1920 - camera.output_width) / Math.max(.2, sx));
    const height = Math.round(window.height + (1080 - camera.output_height) / Math.max(.2, sy));
    previous = {window, camera};
    window = Resize(Math.min(6000, Math.max(1280, width)), Math.min(4000, Math.max(720, height)));
  }
  let camera = await Main();
  if (camera.output_width !== 1920 || camera.output_height !== 1080) throw Error('Could not obtain actual 1920x1080 presentation');
  const modes = [{name: 'native_1080p', mode: 0, quality: 0}, {name: 'quality', mode: 2, quality: 0},
    {name: 'balanced', mode: 2, quality: 1}, {name: 'performance', mode: 2, quality: 2}];
  const results = [];
  for (const mode of modes) {
    await Rpc('editor.main_camera', {sr_mode: mode.mode, sr_quality: mode.quality, aa_mode: 0});
    await WaitFrames(350);
    const samples = [];
    for (let sample = 0; sample < 12; ++sample) {
      samples.push({camera: await Main(), timings: await Rpc('render.gpu_timings'),
        submission: await Rpc('render.submission_stats')}); await Delay(250);
    }
    camera = samples.at(-1).camera;
    if (camera.output_width !== 1920 || camera.output_height !== 1080 || camera.fsr_active !== (mode.mode === 2)) throw Error('Timing setting drift');
    await Capture(mode.name + '_final', 'FinalBlit', 1, {output_format: 'png'});
    results.push({mode, camera, window, warmup_frames: 350, samples}); Write('timing-results.json', results);
    console.log(mode.name, camera.render_width, camera.render_height);
  }
  Write('completed.json', {scope: 'Matched native 1080p and three FSR GPU rolling-average pass timing observations; no FPS claim'});
} catch (error) { Write('driver-failure.json', {message: String(error), stack: error.stack}); throw error; }
finally {
  Resize(1280, 720); await Delay(500);
  if (playing) {
    for (let i = 0; i < 6; ++i) { Click(794); await Delay(500); if ((await Rpc('editor.get_state')).editor_mode === 'edit') { playing = false; break; } }
    if (playing) throw Error('Timing native Stop failed');
  }
  Resize(1280, 720);
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode, sr_quality: original.sr_quality,
    render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
