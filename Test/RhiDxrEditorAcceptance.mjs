import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const [, output, mode] = process.argv.slice(2);
const no_window_input = mode === '--no-window-input';
let window_request = 0;
async function WindowStep(action) {
  const id = ++window_request;
  const response_path = path.join(output, `window-response-${id}.json`);
  fs.writeFileSync(path.join(output, 'window-request.json'), JSON.stringify({id, action}));
  for (let attempt = 0; attempt < 150; ++attempt) {
    if (fs.existsSync(response_path)) {
      const response = JSON.parse(fs.readFileSync(response_path, 'utf8').replace(/^\uFEFF/, ''));
      if (!response.passed) throw Error(`Window ${action}: ${JSON.stringify(response)}`);
      return response;
    }
    await Delay(200);
  }
  throw Error(`Window control timeout: ${action}`);
}

let meshes;
for (let retry = 0; retry < 240; ++retry) {
  try {
    meshes = await Rpc('scene.query_entities', {required_components: ['Ailu.ECS.StaticMeshComponent'], limit: 32});
    if (meshes.items.length === 9) break;
  } catch {}
  await Delay(500);
}
if (meshes?.items.length !== 9) throw Error('Nine baseline meshes did not become ready');
await Delay(5000);
const settings = await Rpc('render.path_tracer_settings');
const camera = await Rpc('editor.get_scene_camera');
Write('original_settings.json', settings);
Write('original_camera.json', camera);
Write('meshes.json', meshes);
if (!settings.hardware_supported) throw Error('DXR unsupported');
const windows = [];
try {
  // Each native window observation is paired with a responsive RPC and completed real render capture.
  // Minimize pauses this engine by design, so that control restores the window before its response.
  for (const action of no_window_input ? [] : ['foreground', 'background', 'foreground', 'minimize_restore', 'resize', 'restore_size']) {
    const observation = await WindowStep(action);
    const state = await Rpc('editor.get_state');
    if (state.entity_count < 9) throw Error(`Scene lost after window action ${action}`);
    const name = `window_${windows.length}_${action}`;
    await Capture(name, 'FinalBlit', 2, {camera_ordinal: 0, output_format: 'png'});
    const status = JSON.parse(fs.readFileSync(path.join(output, name + '_status.json'), 'utf8'));
    if (status.completed_frames !== 2) throw Error(`Window ${action} did not resume rendered output`);
    windows.push({action, observation, state, capture: status});
    Write('window-validation.json', windows);
  }
  if (!no_window_input) Write('screenshot-window.json', await WindowStep('screenshot'));
  for (const [name, hardware] of [['dxr_initial', true], ['compute', false], ['dxr_return', true]]) {
    await Rpc('render.path_tracer_settings', {accumulation_mode: 'disabled'});
    const current = await Rpc('render.path_tracer_settings', {enabled: true, hardware_ray_tracing: hardware,
      accumulation_mode: 'reference', debug_target: 0});
    Write(name + '_settings.json', current);
    if (!current.hardware_supported || current.hardware_ray_tracing !== hardware) throw Error(`Wrong path: ${name}`);
    await Delay(15000);
    Write(name + '_state.json', await Rpc('editor.get_state'));
    await Capture(name + '_native', hardware ? 'RayTrace GI DXR' : 'RayTrace GI', 4,
      {resource_name: 'RayTraceGI_PathTraceRaw', access_index: 4, capture_output: true, camera_ordinal: 0, output_format: 'dds_native'});
    await Capture(name + '_debug', 'Debug GI', 1, {camera_ordinal: 0, output_format: 'png'});
    await Capture(name + '_present', 'FinalBlit', 1, {camera_ordinal: 0, output_format: 'png'});
  }
} finally {
  Write('restored_settings.json', await Rpc('render.path_tracer_settings', settings));
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
