import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Delay} from './TaaEditorAcceptanceClient.mjs';

const [project, output] = process.argv.slice(2);
const script_root = path.dirname(fileURLToPath(import.meta.url));
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const original = await Rpc('editor.get_scene_camera');
const original_theme = await Rpc('editor.theme');
Write('original_camera.json', original);
Write('original_theme.json', original_theme);
async function Window(name) {
  await Rpc('render.capture_window', {output_directory: path.join(output, name)});
  for (let i = 0; i < 120; ++i) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'failed') throw Error(JSON.stringify(status));
    if (status.state === 'completed') { Write(name + '_status.json', status); return; }
    await Delay(200);
  }
  throw Error('Window capture timeout');
}
let index = 0;
const results = [];
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, snap: true});
  await Delay(1500);
  await Window('initial');
  Write('ui-ready.json', {pid: session.pid});
  const action_path = path.join(output, 'ui-actions.json');
  if (!fs.existsSync(action_path)) {
    Write('ui-actions.json', [
      {resize: [1280, 1000]}, {click: [880, 140]},
      {wheel: [750, 450, -960]}, {wheel: [750, 450, -960]}, {wheel: [750, 450, -960]},
      {click: [850, 456], capture: 'native_options'}, {click: [803, 526]}, {wheel: [900, 450, -960]},
      {capture: 'dark_fsr_status', expect: {sr_mode: 2, fsr_active: options.Scenario === 'Normal'}},
      {rpc: 'editor.set_scene_camera', arguments: {aa_mode: 2}},
      {rpc: 'editor.theme', arguments: {preset: 'Light'}, capture: 'light_fsr_status',
        expect: {sr_mode: 2, fsr_active: options.Scenario === 'Normal', temporal_mode: options.Scenario === 'Normal' ? 3 : 1}},
      {click: [850, 412]}, {click: [803, 434], capture: 'light_fsr_off', expect: {sr_mode: 0, fsr_active: false}},
      {finish: true}
    ]);
  }
  const deadline = Date.now() + 780000;
  while (Date.now() < deadline) {
    const action_file = path.join(output, 'ui-actions.json');
    const actions = fs.existsSync(action_file) ? JSON.parse(fs.readFileSync(action_file, 'utf8').replace(/^\uFEFF/, '')) : [];
    if (index === actions.length) { await Delay(250); continue; }
    const action = actions[index++];
    if (action.finish) { Write('completed.json', {actions: results.length}); break; }
    let result;
    if (action.resize) {
      result = execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(script_root, 'TaaM8WindowControl.ps1'),
        '-TargetPid', String(session.pid), '-Action', 'resize', '-X', String(action.resize[0]), '-Y', String(action.resize[1])],
        {windowsHide: true, timeout: 20000}).toString();
      await Delay(700);
    }
    if (action.click || action.wheel) {
      const point = action.click || action.wheel;
      result = execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(script_root, 'TaaM8WindowControl.ps1'),
        '-TargetPid', String(session.pid), '-Action', action.click ? 'click' : 'wheel',
        '-X', String(point[0]), '-Y', String(point[1]), '-Delta', String(action.wheel?.[2] || -120)],
        {windowsHide: true, timeout: 20000}).toString();
      await Delay(400);
    }
    if (action.rpc) result = await Rpc(action.rpc, action.arguments || {});
    if (action.capture) { await Delay(600); await Window(action.capture); }
    const camera = await Rpc('editor.get_scene_camera');
    results.push({action, result, camera, state: await Rpc('editor.get_state')});
    Write('ui-results.json', results);
    for (const [key, value] of Object.entries(action.expect || {})) {
      if (camera[key] !== value) throw Error('Native UI result mismatch: ' + key + ' expected ' + value + ' got ' + camera[key]);
    }
  }
  if (!fs.existsSync(path.join(output, 'completed.json'))) throw Error('UI acceptance timed out');
} finally {
  await Rpc('editor.theme', {preset: original_theme.preset});
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
