import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';
const [project, output] = process.argv.slice(2);
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const rotation_frames = options.Configuration === 'Release' ? 2048 : 512;
const original = await Rpc('editor.get_scene_camera'); Write('original_camera.json', original);
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
let undo_count = 0;
const startup_frame = (await Rpc('editor.get_scene_camera')).frame;
for (let startup_attempt = 0; ; ++startup_attempt) {
  if ((await Rpc('editor.get_scene_camera')).frame >= startup_frame + 8) break;
  if (startup_attempt >= 400) throw Error('Startup frame warm-up timed out');
  await Delay(250);
}
try {
  const entities = await Rpc('scene.query_entities', {name: 'M3', name_match: 'contains'});
  Write('fixture_entities.json', entities);
  if (entities.items.length !== 3) throw Error('Actual water/grass fixture entities missing');
  await Rpc('scene.create_entity', {name: 'M3TemporaryBloomVolume'}); ++undo_count;
  const volume = await Rpc('scene.query_entities', {name: 'M3TemporaryBloomVolume', name_match: 'exact'});
  await Rpc('scene.add_component', {entity_guid: volume.items[0].entity_guid, component_type: 'Ailu.ECS.PostprocessVolumeComponent'}); ++undo_count;
  for (const [name, mode, quality] of [['off', 0, 0], ['quality', 2, 0], ['balanced', 2, 1], ['performance', 2, 2]]) {
    await Rpc('editor.set_scene_camera', {...pose, sr_mode: mode, sr_quality: quality, render_scale: 1, aa_mode: 0, reset_history: true});
    await Delay(1800);
    const camera = await Rpc('editor.get_scene_camera'); Write(name + '_camera.json', camera);
    if (camera.fsr_active !== (mode === 2)) throw Error('Visual fixture mode mismatch');
    if (mode === 2) await Capture(name + '_vendor', 'SuperResolutionEvaluate', 4);
    await Capture(name + '_bloom', 'BloomCompose', 4);
    await Rpc('render.capture_pass', {pass_name: 'FinalBlit', frame_count: rotation_frames, output_format: 'png',
      output_directory: path.join(output, name + '_rotation'), file_prefix: name + '_rotation'});
    const observations = [];
    for (let step = 0; step < 24; ++step) {
      await Rpc('editor.set_scene_camera', {yaw_degrees: pose.yaw_degrees + step * .5, snap: false});
      observations.push(await Rpc('editor.get_scene_camera')); await Delay(50);
    }
    Write(name + '_rotation_observations.json', observations);
    for (let attempt = 0; attempt < 300; ++attempt) {
      const state = await Rpc('render.capture_status');
      if (state.state === 'completed') break;
      if (state.state === 'failed' || attempt === 299) throw Error(JSON.stringify(state));
      await Delay(150);
    }
    console.log(name, 'rotation completed');
    await Capture(name + '_settled_animation', 'FinalBlit', 16, {output_format: 'png'});
  }
  Write('completed.json', {rotation_frames, scope: 'Actual animated transparent WaterTest water and alpha-test grass; no reactive mask or water deformation MV claim'});
} catch(error) {Write('driver-failure.json', {message: String(error), stack: error.stack}); throw error;}
finally {
  while (undo_count) {await Rpc('editor.undo'); --undo_count;}
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode, sr_quality: original.sr_quality,
    render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
