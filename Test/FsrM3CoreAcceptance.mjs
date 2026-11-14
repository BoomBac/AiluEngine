import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const [project, output] = process.argv.slice(2);
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const original = await Rpc('editor.get_scene_camera');
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
Write('original_camera.json', original);
function Native(action, x, y) {
  return JSON.parse(execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', action, '-X', String(x), '-Y', String(y)],
    {windowsHide: true, timeout: 30000}).toString());
}
function Require(value, message) { if (!value) throw Error(message); }
async function Observe(name, args = {}) {
  await Rpc('editor.set_scene_camera', args);
  await Delay(600);
  const camera = await Rpc('editor.get_scene_camera');
  Write(name + '_camera.json', camera);
  return camera;
}
function Check(camera, mode, quality = 0, aa = 2) {
  Require(camera.sr_mode === mode && camera.sr_quality === quality && camera.aa_mode === aa, 'Requested settings mismatch');
  const actual = mode === 2 ? 3 : mode === 1 ? 2 : aa === 2 ? 1 : 0;
  Require(camera.temporal_mode === actual && camera.fsr_active === (mode === 2) && camera.dlss_active === (mode === 1), 'Resolved mode mismatch');
  if (mode === 2) {
    const ratio = [1.5, 1.7, 2, 3][quality];
    Require(camera.render_width === Math.floor(camera.width / ratio) && camera.render_height === Math.floor(camera.height / ratio),
      'FSR SDK query dimensions mismatch: ' + JSON.stringify(camera));
  }
  if (actual === 0) Require(camera.jitter.every(value => value === 0), 'Spatial jitter');
}
async function StopPlay() {
  for (let attempt = 0; attempt < 6; ++attempt) {
    Native('click', 794, 20); await Delay(500);
    if ((await Rpc('editor.get_state')).editor_mode === 'edit') return;
  }
  throw Error('Native Stop did not exit Play');
}
async function WaitFrames(count) {
  const begin = (await Rpc('editor.get_scene_camera')).frame;
  const deadline = Date.now() + 90000;
  while (Date.now() < deadline) {
    await Delay(250);
    if ((await Rpc('editor.get_scene_camera')).frame >= begin + count) return;
  }
  throw Error('Frame wait timed out');
}
let playing = false;
try {
  await WaitFrames(8);
  if (options.Scenario !== 'Normal') {
    const fallback = await Observe('fallback', {...pose, sr_mode: 2, sr_quality: 0, aa_mode: 2});
    Require(!fallback.fsr_active && fallback.temporal_mode === 1 && fallback.status_reason.length > 0, 'Missing fallback or reason');
    await Capture('fallback_taa', 'TemporalAA', 8);
    await Capture('fallback_final', 'FinalBlit', 16, {output_format: 'png'});
    const spatial = await Observe('fallback_spatial', {aa_mode: 0});
    Require(spatial.temporal_mode === 0 && spatial.jitter.every(value => value === 0), 'Spatial fallback failed');
    await Capture('fallback_spatial_final', 'FinalBlit', 16, {output_format: 'png'});
  } else {
    for (let quality = 0; quality < 4; ++quality) {
      const camera = await Observe('quality_' + quality, {...pose, sr_mode: 2, sr_quality: quality, aa_mode: 2, render_scale: .5});
      Check(camera, 2, quality);
      await Capture('quality_' + quality + '_input', 'SuperResolutionEvaluate', 4, {capture_output: false, access_index: 0});
      await Capture('quality_' + quality + '_vendor', 'SuperResolutionEvaluate', 4);
      await Capture('quality_' + quality + '_static', 'FinalBlit', 16, {output_format: 'png'});
    }
    const scale = await Observe('sr_scale_125', {render_scale: 1.25, sr_quality: 0});
    Check(scale, 2);
    const configured = await Observe('spatial_scale_05', {sr_mode: 0, aa_mode: 0, render_scale: .5});
    Require(configured.render_width === Math.round(configured.width * .5) && configured.render_height === Math.round(configured.height * .5),
      'Manual scale was not restored outside SR');
    await Observe('scale_restored', {render_scale: 1});
    const observations = [];
    for (let index = 0; index < 40; ++index) {
      const size = [[1280, 720], [1920, 1080], [1377, 777]][index % 3];
      const window = Native('resize', ...size);
      await Delay(600);
      const mode = [0, 0, 1, 2][index % 4];
      const aa = index % 4 === 0 ? 0 : 2;
      const quality = Math.floor(index / 4) % 3;
      const camera = await Observe('switch_' + index, {sr_mode: mode, sr_quality: quality, aa_mode: aa, reset_history: true});
      Check(camera, mode, quality, aa);
      await Capture('switch_' + index + '_final', 'FinalBlit', 1, {output_format: 'png'});
      observations.push({index, requested_window: size, window, camera});
      Write('switch-observations.json', observations);
    }
    Native('resize', 1280, 720); await Delay(800);
    const roundtrip = await Observe('roundtrip', {...pose, sr_mode: 2, sr_quality: 0, aa_mode: 2, render_scale: .5});
    Check(roundtrip, 2);
    await Capture('roundtrip_static', 'FinalBlit', 32, {output_format: 'png'});
    Native('click', 494, 20); await Delay(1000);
    playing = (await Rpc('editor.get_state')).editor_mode === 'play';
    Require(playing, 'Native Play failed');
    Write('main_original.json', await Rpc('editor.main_camera'));
    for (let quality = 0; quality < 3; ++quality) {
      await Rpc('editor.main_camera', {sr_mode: 2, sr_quality: quality, aa_mode: 2});
      await Delay(800);
      const main = await Rpc('editor.main_camera');
      const scene = await Rpc('editor.get_scene_camera');
      Require(main.fsr_active && main.temporal_mode === 3 && main.sr_quality === quality && main.camera_id !== scene.camera_id,
        'Independent Main Camera failed');
      Require(scene.sr_quality === 0 && scene.fsr_active, 'Main settings contaminated Scene');
      Write('main_quality_' + quality + '.json', main);
      await Capture('main_quality_' + quality, 'SuperResolutionEvaluate', 4);
    }
    await StopPlay(); playing = false;
    await Observe('idle_begin', {sr_mode: 0, aa_mode: 0, render_scale: 1});
    await WaitFrames(260);
    Write('idle_end.json', await Rpc('editor.get_scene_camera'));
    const reactivated = await Observe('reactivated', {...pose, sr_mode: 2, sr_quality: 0, aa_mode: 2});
    Check(reactivated, 2);
    await Capture('reactivated_static', 'FinalBlit', 16, {output_format: 'png'});
  }
  Write('completed.json', {scenario: options.Scenario, scope: 'M3 quality, switching, resize, dual camera, fence and idle retirement'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  if (playing) await StopPlay();
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode,
    sr_quality: original.sr_quality, render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
