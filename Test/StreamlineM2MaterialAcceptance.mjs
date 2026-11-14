import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const lighting_probe = process.env.AILU_DLSS_LIGHTING_INPUT_PROBE === '1';
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
let undo_count = 0;
async function WaitFrames(count) {
  const first = (await Rpc('editor.get_scene_camera')).frame;
  const deadline = Date.now() + 240000;
  while ((await Rpc('editor.get_scene_camera')).frame < first + count) {
    if (Date.now() > deadline) throw Error('Warm-up timed out');
    await Delay(250);
  }
}
try {
  await WaitFrames(12);
  await Rpc('scene.create_entity', {name: 'M2TemporaryMaterialVolume'}); ++undo_count;
  const volume = await Rpc('scene.query_entities', {name: 'M2TemporaryMaterialVolume', name_match: 'exact'});
  await Rpc('scene.add_component', {entity_guid: volume.items[0].entity_guid,
    component_type: 'Ailu.ECS.PostprocessVolumeComponent'}); ++undo_count;
  const entities = await Rpc('scene.query_entities', {required_components: ['Ailu.ECS.StaticMeshComponent'], limit: 128});
  Write('fixture_entities.json', entities);
  if (options.MaterialFixture === 'WaterGrass' && !entities.items.some(item => item.name === 'M3AnimatedTransparentWater'))
    throw Error('Actual water/grass fixture missing');
  for (const [name, quality, mode] of [['taa', 0, 0], ['quality', 0, 1], ['balanced', 1, 1], ['performance', 2, 1]]) {
    if (name === 'quality' && lighting_probe) await Rpc('render.capture_pass', {pass_name: 'SuperResolutionFallbackSeed', frame_count: 16,
      output_format: 'dds_native', output_directory: path.join(output, 'transition_seed'), file_prefix: 'transition_seed'});
    await Rpc('editor.set_scene_camera', {...pose, sr_mode: mode, sr_quality: quality, aa_mode: 2, render_scale: 1, reset_history: true});
    await WaitFrames(16);
    if (name === 'quality' && lighting_probe) {
      const deadline = Date.now() + 240000;
      for (;;) {
        const status = await Rpc('render.capture_status');
        if (status.state === 'completed') { Write('transition_seed_status.json', status); break; }
        if (status.state === 'failed' || Date.now() > deadline) throw Error('Lighting transition seed capture failed');
        await Delay(200);
      }
    }
    const camera = await Rpc('editor.get_scene_camera');
    Write(name + '_camera.json', camera);
    if (camera.dlss_active !== (mode === 1)) throw Error('Material temporal mode mismatch');
    if (lighting_probe) await Capture(name + '_lighting', 'DeferredLightingPass', 4);
    if (mode === 1) await Capture(name + '_vendor', 'SuperResolutionEvaluate', 4);
    await Capture(name + '_bloom', 'BloomCompose', 4);
    await Capture(name + '_static', 'FinalBlit', 16, {output_format: 'png'});
    await Rpc('render.capture_pass', {pass_name: 'FinalBlit', frame_count: 128, output_format: 'png',
      output_directory: path.join(output, name + '_motion'), file_prefix: name + '_motion'});
    const observations = [];
    for (let step = 0; step <= 24; ++step) {
      observations.push(await Rpc('editor.set_scene_camera', {yaw_degrees: pose.yaw_degrees + 6 * Math.sin(2 * Math.PI * step / 24), snap: false}));
      await Delay(80);
    }
    Write(name + '_motion_observations.json', observations);
    const deadline = Date.now() + 240000;
    for (;;) {
      const status = await Rpc('render.capture_status');
      if (status.state === 'completed') { Write(name + '_motion_status.json', status); break; }
      if (status.state === 'failed' || Date.now() > deadline) throw Error('Material motion capture failed');
      await Delay(200);
    }
    console.log(name, options.MaterialFixture, 'motion complete');
  }
  Write('completed.json', {fixture: options.MaterialFixture,
    scope: 'DLSS/TAA alpha-test or actual transparent water/grass, HDR Bloom and bounded camera motion'});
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
