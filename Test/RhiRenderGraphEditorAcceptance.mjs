import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const [, output, mode] = process.argv.slice(2);
if (mode === '--no-window-input') throw Error('The effects/outline fixture requires its controlled native selection input');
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
  throw Error('Window action timed out: ' + action);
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
const camera = await Rpc('editor.get_scene_camera');
const features = await Rpc('render.list_features');
const fog = await Rpc('render.volumetric_fog_settings');
const settings = await Rpc('render.path_tracer_settings');
const original_scene = await Rpc('editor.get_state');
if (original_scene.selection.length !== 0) throw Error('The isolated fixture must start with empty selection');
const volume_type = 'Ailu.ECS.PostprocessVolumeComponent';
const original_volumes = await Rpc('scene.query_entities', {required_components: [volume_type], limit: 32});
if (original_volumes.items.length !== 0) throw Error('The isolated fixture must start without postprocess volumes');
const fog_keys = ['xy_tile_size', 'z_slice_count', 'temporal', 'density', 'g', 'medium_debug_mode', 'jitter',
  'max_local_lights', 'bounded_local_lights', 'local_lights', 'local_light_intensity', 'local_light_supersampling', 'local_light_shadows'];
// Renderer owns a cloud object, but its default _features registration is commented out. Query the actual callable list.
const cloud_registration = {status: features.features.some(feature => feature.name === 'VolumetricClouds')
  ? 'REGISTERED_BUT_NOT_EXERCISED' : 'NOT_REGISTERED_IN_DEFAULT_EDITOR', source: 'Engine/Src/Render/Renderer.cpp',
  observed_features: features.features.map(feature => feature.name)};
Write('original_camera.json', camera);
Write('original_features.json', features);
Write('original_fog.json', fog);
Write('original_settings.json', settings);
Write('cloud-registration.json', cloud_registration);
Write('original_selection.json', original_scene.selection);
Write('original_volumes.json', original_volumes);
Write('meshes.json', meshes);
const captures = [];
const restore_errors = [];
let error = null;
let volume_added = false;
async function CaptureOutput(name, pass_name, resource_name = '') {
  const selector = {camera_ordinal: 0, access_index: 0, capture_output: true, output_format: 'dds_native', resource_name};
  await Capture(name, pass_name, 4, selector);
  const status = JSON.parse(fs.readFileSync(path.join(output, name + '_status.json'), 'utf8'));
  if (status.state !== 'completed' || status.completed_frames !== 4 || status.pass_name !== pass_name)
    throw Error('Wrong/incomplete capture: ' + name);
  captures.push({name, pass_name, resource_name, frame_count: 4, selector});
  Write('rendergraph-editor-captures.json', captures);
}
try {
  // A scene without a volume deliberately disables Bloom. Use the existing undoable scene API in this isolated project.
  Write('volume_add.json', await Rpc('scene.add_component', {entity_guid: meshes.items[0].entity_guid, component_type: volume_type}));
  volume_added = true;
  Write('active_volumes.json', await Rpc('scene.query_entities', {required_components: [volume_type], limit: 32}));
  for (const name of ['VolumetricFog']) {
    if (!features.features.some(feature => feature.name === name)) throw Error('Feature unavailable: ' + name);
    await Rpc('render.set_feature_active', {name, active: true});
  }
  await Rpc('render.path_tracer_settings', {enabled: false, output_size: [640, 360]});
  await Rpc('editor.set_scene_camera', {aa_mode: 2});
  await Rpc('render.volumetric_fog_settings', {xy_tile_size: 16, z_slice_count: 32, temporal: true,
    density: .03, g: 0, jitter: true, local_lights: false, medium_debug_mode: 0});
  await Delay(5000);
  Write('active_camera.json', await Rpc('editor.get_scene_camera'));
  Write('active_features.json', await Rpc('render.list_features'));
  Write('active_fog.json', await Rpc('render.volumetric_fog_settings'));
  Write('active_settings.json', await Rpc('render.path_tracer_settings'));
  Write('active_scene.json', await Rpc('editor.get_state'));
  // Imported ping-pong names change each frame; exact pass and output index select their current native allocation.
  for (const [name, pass_name, resource_name] of [
    ['fog_native', 'VolumetricFog_LightIntegration', 'VolumetricFogAccumTexture'],
    ['fog_composite', 'VolumetricFog_Composite', '_CameraColorAttachmentA'],
    ['taa_native', 'TemporalAA', ''],
    ['bloom_native', 'BloomDownsample_0', 'BloomMip_0'],
    ['bloom_compose', 'BloomCompose', 'BloomColor'],
    ['tone_native', 'ToneMapping', 'ToneMappedColor'],
    ['present_native', 'FinalBlit', '']]) {
    await CaptureOutput(name, pass_name, resource_name);
  }
  Write('select-window.json', await WindowStep('select_mesh'));
  let selected;
  for (let attempt = 0; attempt < 20; ++attempt) {
    selected = (await Rpc('editor.get_state')).selection;
    if (selected.length === 1 && meshes.items.some(mesh => mesh.entity_guid === selected[0])) break;
    await Delay(250);
  }
  Write('selected_selection.json', selected);
  if (selected.length !== 1 || !meshes.items.some(mesh => mesh.entity_guid === selected[0]))
    throw Error('Native input did not select exactly one baseline mesh');
  await CaptureOutput('outline_native', 'ApplyOutline', 'ToneMappedColor');
  await Capture('present_png', 'FinalBlit', 1, {camera_ordinal: 0, output_format: 'png'});
  Write('screenshot-window.json', await WindowStep('screenshot'));
} catch (failure) {
  error = String(failure.stack || failure);
} finally {
  async function Restore(label, operation) {
    try { Write('restored_' + label + '.json', await operation()); }
    catch (failure) { restore_errors.push({label, error: String(failure.stack || failure)}); }
  }
  await Restore('fog', () => Rpc('render.volumetric_fog_settings', Object.fromEntries(fog_keys.map(key => [key, fog[key]]))));
  await Restore('settings', () => Rpc('render.path_tracer_settings', settings));
  await Restore('camera', () => Rpc('editor.set_scene_camera', {aa_mode: camera.aa_mode}));
  if (volume_added) await Restore('volume_undo', () => Rpc('editor.undo'));
  await Restore('volumes', async () => {
    const volumes = await Rpc('scene.query_entities', {required_components: [volume_type], limit: 32});
    if (volumes.items.length !== 0) throw Error('Temporary postprocess volume was not removed by undo');
    return volumes;
  });
  for (const feature of features.features.filter(feature => feature.name === 'VolumetricFog'))
    await Restore('feature_' + feature.name, () => Rpc('render.set_feature_active', {name: feature.name, active: feature.active, use_default: feature.override === null}));
  await Restore('features', () => Rpc('render.list_features'));
  await Restore('selection_window', () => WindowStep('clear_selection'));
  await Restore('selection', async () => {
    for (let attempt = 0; attempt < 20; ++attempt) {
      const selection = (await Rpc('editor.get_state')).selection;
      if (selection.length === 0) return selection;
      await Delay(250);
    }
    throw Error('Native clear did not restore empty selection');
  });
  Write('rendergraph-editor-client.json', {status: error || restore_errors.length ? 'FAIL' : 'PASS', error, restore_errors,
    captures: captures.length, scene_saved: false, window_actions: window_request,
    cloud_status: cloud_registration.status,
    scope: 'Registered raster RG: Fog, TAA, Bloom, ToneMapping, FinalBlit and native-selected outline; Cloud is a separate fixture'});
}
if (error || restore_errors.length) throw Error(JSON.stringify({error, restore_errors}));
