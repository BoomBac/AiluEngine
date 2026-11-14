import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const original = await Rpc('editor.get_scene_camera');
const state = await Rpc('editor.get_state');
Write('original_camera.json', original);
let undo_count = 0;
async function WaitFrames(count) {
  const first = (await Rpc('editor.get_scene_camera')).frame;
  const deadline = Date.now() + 240000;
  while ((await Rpc('editor.get_scene_camera')).frame < first + count) {
    if (Date.now() > deadline) throw Error('GI toggle frame wait timed out');
    await Delay(250);
  }
}
async function Add(component_type, name) {
  await Rpc('scene.create_entity', {name}); ++undo_count;
  const entity = (await Rpc('scene.query_entities', {name, name_match: 'exact'})).items[0];
  await Rpc('scene.add_component', {entity_guid: entity.entity_guid, component_type}); ++undo_count;
  return {kind: 'component', scene_guid: state.scene_guid, entity_guid: entity.entity_guid, component_type};
}
async function Set(target, property_path, value) {
  await Rpc('scene.set_property', {target, property_path, value}); ++undo_count;
}
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35,
    fov_degrees: 60, aa_mode: 2, sr_mode: 1, sr_quality: 0, render_scale: 1, snap: true});
  await WaitFrames(16);
  const surfel = await Add('Ailu.ECS.SurfelGIComponent', 'M2TemporarySurfelToggle');
  await Set(surfel, '_debug_draw_surfels', false);
  await Set(surfel, '_max_surfel_count', 4096);
  await Set(surfel, '_grid_resolution', 16);
  await Set(surfel, '_cascade_count', 2);
  await WaitFrames(24);
  await Capture('surfel_active', 'Surfel Coverage', 4);
  await Capture('surfel_lighting', 'DeferredLightingPass', 4);
  for (let cycle = 0; cycle < 2; ++cycle) {
    await Set(surfel, '_enabled', false); await WaitFrames(16);
    await Capture('surfel_disabled_' + cycle, 'DeferredLightingPass', 4);
    await Set(surfel, '_enabled', true); await WaitFrames(16);
    await Capture('surfel_restored_' + cycle, 'Surfel Coverage', 4);
  }
  await Set(surfel, '_enabled', false);
  const ddgi = await Add('Ailu.ECS.DDGIVolumeComponent', 'M2TemporaryDdgiToggle');
  await Set(ddgi, '_draw_probes', false);
  await WaitFrames(24);
  await Capture('ddgi_active', 'DDGI Probe Border', 4);
  await Capture('ddgi_lighting', 'DeferredLightingPass', 4);
  await Rpc('scene.remove_component', {entity_guid: ddgi.entity_guid, component_type: ddgi.component_type}); ++undo_count;
  await WaitFrames(24);
  for (const [name, sr_mode] of [['taa', 0], ['dlss', 1], ['fsr', 2]]) {
    await Rpc('editor.set_scene_camera', {sr_mode, reset_history: true}); await WaitFrames(16);
    const camera = await Rpc('editor.get_scene_camera');
    Write(name + '_camera.json', camera);
    if (camera.dlss_active !== (sr_mode === 1) || camera.fsr_active !== (sr_mode === 2)) throw Error('GI-off temporal mode mismatch');
    await Capture(name + '_final', 'FinalBlit', 8, {output_format: 'png'});
  }
  Write('completed.json', {surfel_cycles: 2, ddgi_add_remove: true, modes_after_disable: ['taa', 'dlss', 'fsr'],
    scope: 'Active GI pass execution and enable-disable binding transitions; no GI quality certification'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, sr_quality: original.sr_quality, render_scale: original.render_scale, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
