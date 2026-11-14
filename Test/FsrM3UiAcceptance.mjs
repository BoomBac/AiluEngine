import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Delay} from './TaaEditorAcceptanceClient.mjs';
const [project, output] = process.argv.slice(2);
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const original = await Rpc('editor.get_scene_camera'), theme = await Rpc('editor.theme');
Write('original_camera.json', original); Write('original_theme.json', theme);
function Native(action, x, y, delta = -960) {
  return execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', action, '-X', String(x), '-Y', String(y), '-Delta', String(delta)],
    {windowsHide: true, timeout: 30000}).toString();
}
async function Window(name) {
  await Rpc('render.capture_window', {output_directory: path.join(output, name)});
  for (let attempt = 0; attempt < 150; ++attempt) {
    const state = await Rpc('render.capture_status');
    if (state.state === 'completed') { Write(name + '_status.json', state); return; }
    if (state.state === 'failed') throw Error(JSON.stringify(state));
    await Delay(200);
  }
  throw Error('Window capture timeout');
}
const actions = [];
async function Record(name, expected = {}) {
  await Delay(600); const camera = await Rpc('editor.get_scene_camera');
  actions.push({name, camera, expected}); Write('ui-results.json', actions);
  await Window(name);
  for (const [key, value] of Object.entries(expected)) if (camera[key] !== value) throw Error(name + ': ' + key + ' mismatch');
}
async function WaitFrames(count) {
  const first = (await Rpc('editor.get_scene_camera')).frame;
  for (let i = 0; i < 300; ++i) { await Delay(250); if ((await Rpc('editor.get_scene_camera')).frame >= first + count) return; }
  throw Error('UI frame warm-up timed out');
}
async function PanelIsOpen(name) {
  await Window(name);
  const root = path.join(output, name);
  const session = fs.readdirSync(root).find(entry => entry.startsWith('session_'));
  const file = path.join(root, session, fs.readdirSync(path.join(root, session)).find(entry => entry.endsWith('.png')));
  const value = execFileSync('py', ['-B', '-c',
    'import sys; from PIL import Image,ImageStat; print(sum(ImageStat.Stat(Image.open(sys.argv[1]).convert("RGB").crop((956,174,972,190))).median)/3)', file],
    {windowsHide: true, timeout: 10000}).toString();
  return Number(value) < 60;
}
async function MenuTextIsVisible(name, rect, preset = 'Dark') {
  await Window(name);
  const root = path.join(output, name);
  const capture_session = fs.readdirSync(root).find(entry => entry.startsWith('session_'));
  const file = path.join(root, capture_session, fs.readdirSync(path.join(root, capture_session)).find(entry => entry.endsWith('.png')));
  const count = execFileSync('py', ['-B', '-c',
    'import sys; from PIL import Image; im=Image.open(sys.argv[1]).convert("RGB").crop(tuple(map(int,sys.argv[2].split(",")))); '
      + 'print(sum((min(p)>160 if sys.argv[3]=="Dark" else max(p)<125) for p in getattr(im,"get_flattened_data",im.getdata)()))',
    file, rect.join(','), preset], {windowsHide: true, timeout: 10000}).toString();
  return Number(count) >= 8;
}
async function SelectFsr() {
  for (let attempt = 0; attempt < 4; ++attempt) {
    Native('click', 906, 456); await Delay(400);
    if (!await MenuTextIsVisible('native_algorithm_options_' + attempt, [844, 520, 880, 536])) continue;
    Native('click', 859, 526); await Delay(500);
    if ((await Rpc('editor.get_scene_camera')).sr_mode === 2) return;
  }
  throw Error('Native FSR selection failed after bounded menu/image verification');
}
async function SelectQuality(preset, quality, y) {
  for (let attempt = 0; attempt < 4; ++attempt) {
    Native('click', 906, 440); await Delay(400);
    const name = preset.toLowerCase() + '_quality_' + quality + '_attempt_' + attempt;
    if (!await MenuTextIsVisible(name + '_menu', [868, 490, 930, 502], preset)) continue;
    Native('click', 859, y); await Delay(500);
    const camera = await Rpc('editor.get_scene_camera'); Write(name + '.json', camera);
    if (camera.sr_quality === quality && camera.fsr_active) return;
    await Window(name + '_result');
  }
  throw Error('Native quality selection failed after bounded menu/image verification');
}
async function SelectBilinear(preset, shift) {
  for (let attempt = 0; attempt < 4; ++attempt) {
    Native('click', 906, 412 + shift); await Delay(400);
    if (!await MenuTextIsVisible('bilinear_menu_attempt_' + attempt, [864, 446 + shift, 890, 455 + shift], preset)) continue;
    Native('click', 859, 434 + shift); await Delay(500);
    if ((await Rpc('editor.get_scene_camera')).sr_mode === 0) return;
  }
  throw Error('Native Bilinear selection failed after bounded menu/image verification');
}
try {
  await WaitFrames(8);
  await Rpc('editor.theme', {preset: 'Dark'});
  Native('resize', 1280, 1000);
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, sr_mode: 0, aa_mode: 0, snap: true});
  await WaitFrames(8);
  let panel_open = false;
  for (let attempt = 0; attempt < 3; ++attempt) {
    Native('click', 936, 140); await Delay(600);
    panel_open = await PanelIsOpen('panel_open_' + attempt);
    if (panel_open) break;
  }
  if (!panel_open) throw Error('Native camera panel did not visibly open');
  for (let i = 0; i < 3; ++i) { Native('wheel', 806, 450); await Delay(400); }
  await SelectFsr();
  for (let i = 0; i < 3; ++i) { Native('wheel', 806, 450); await Delay(400); }
  const available = options.Scenario === 'Normal';
  for (const preset of ['Dark', 'Light']) {
    await Rpc('editor.theme', {preset}); await Rpc('editor.set_scene_camera', {aa_mode: 2});
    await Record(preset.toLowerCase() + '_status', {sr_mode: 2, fsr_active: available, temporal_mode: available ? 3 : 1});
    const camera = await Rpc('editor.get_scene_camera');
    if (!available && !camera.status_reason) throw Error('No inactive availability reason');
    if (available) {
      for (const [quality, y] of [[1, 478], [2, 494], [0, 462]]) {
        await SelectQuality(preset, quality, y);
        await Record(preset.toLowerCase() + '_quality_' + quality, {sr_mode: 2, sr_quality: quality, fsr_active: true});
      }
    }
  }
  const shift = available ? 0 : -22;
  await SelectBilinear('Light', shift);
  await Record('native_bilinear', {sr_mode: 0, fsr_active: false, temporal_mode: 1});
  Write('completed.json', {scope: 'Native algorithms/qualities in both themes; actual requested/resolved state and reasons'});
} catch (error) { Write('driver-failure.json', {message: String(error), stack: error.stack}); throw error; }
finally {
  await Rpc('editor.theme', {preset: theme.preset});
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode, sr_quality: original.sr_quality,
    render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
