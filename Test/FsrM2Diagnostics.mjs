import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const original_camera = await Rpc('editor.get_scene_camera');
const original_features = await Rpc('render.list_features');
Write('original_camera.json', original_camera);
Write('original_features.json', original_features);
Write('original_state.json', await Rpc('editor.get_state'));
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, aa_mode: 0, snap: true};
try {
  await Rpc('editor.set_scene_camera', {...pose, fsr_enabled: false});
  await Delay(2500);
  await Capture('off_tonemap', 'ToneMapping', 32, {output_format: 'png'});
  await Capture('off_final', 'FinalBlit', 32, {output_format: 'png'});
  await Rpc('editor.set_scene_camera', {...pose, fsr_enabled: true});
  await Delay(2500);
  const active_camera = await Rpc('editor.get_scene_camera');
  Write('active_camera.json', active_camera);
  if (!active_camera.fsr_active) throw Error('FSR did not activate');
  for (const fog_enabled of [true, false]) {
    await Rpc('render.set_feature_active', {name: 'VolumetricFog', active: fog_enabled});
    await Delay(2000);
    const prefix = fog_enabled ? 'fog' : 'no_fog';
    Write(prefix + '_camera_before.json', await Rpc('editor.get_scene_camera'));
    await Capture(prefix + '_vendor', 'SuperResolutionEvaluate', 32);
    await Capture(prefix + '_motion', 'SuperResolutionEvaluate', 16, {capture_output: false, access_index: 2});
    await Capture(prefix + '_color', 'SuperResolutionEvaluate', 16, {capture_output: false, access_index: 0});
    await Capture(prefix + '_tonemap', 'ToneMapping', 32, {output_format: 'png'});
    await Capture(prefix + '_final', 'FinalBlit', 32, {output_format: 'png'});
    Write(prefix + '_timings.json', await Rpc('render.gpu_timings'));
    Write(prefix + '_camera_after.json', await Rpc('editor.get_scene_camera'));
  }
  Write('fov_change_before.json', await Rpc('editor.get_scene_camera'));
  await Rpc('editor.set_scene_camera', {fov_degrees: 65});
  await Delay(1500);
  await Capture('fov_change_final', 'FinalBlit', 16, {output_format: 'png'});
  Write('fov_change_after.json', await Rpc('editor.get_scene_camera'));
  Write('completed.json', {scope: 'Stationary SR input/output, pre-overlay and fog controls; no scene save'});
} finally {
  for (const feature of original_features.features)
    if (feature.name === 'VolumetricFog') await Rpc('render.set_feature_active', {name: feature.name, active: feature.active, use_default: feature.override === null});
  await Rpc('editor.set_scene_camera', {position: original_camera.target_position,
    pitch_degrees: original_camera.pitch_degrees, yaw_degrees: original_camera.yaw_degrees,
    fov_degrees: original_camera.fov_degrees, aa_mode: original_camera.aa_mode,
    ...(Number.isInteger(original_camera.sr_mode) ? {sr_mode: original_camera.sr_mode} : {fsr_enabled: original_camera.fsr_enabled}), snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
