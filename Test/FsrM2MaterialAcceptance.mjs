import path from 'node:path';
import fs from 'node:fs';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, aa_mode: 0, snap: true};
let undo_count = 0;
try {
  if (options.MaterialFixture === 'AlphaTest') {
    await Rpc('scene.create_entity', {name: 'M2AlphaBloomVolume'}); ++undo_count;
    const volumes = await Rpc('scene.query_entities', {name: 'M2AlphaBloomVolume', name_match: 'exact'});
    await Rpc('scene.add_component', {entity_guid: volumes.items[0].entity_guid,
      component_type: 'Ailu.ECS.PostprocessVolumeComponent'}); ++undo_count;
  }
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 0});
  await Delay(1000);
  await Capture('material_off_static', 'FinalBlit', 32, {output_format: 'png'});
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: 2});
  await Delay(1500);
  const active = await Rpc('editor.get_scene_camera');
  Write('material_fsr_active.json', active);
  if (!active.fsr_active) throw Error('FSR inactive for material fixture');
  await Capture('material_vendor', 'SuperResolutionEvaluate', 8);
  if (options.MaterialFixture === 'AlphaTest') await Capture('material_bloom', 'BloomCompose', 8);
  await Capture('material_fsr_static', 'FinalBlit', 32, {output_format: 'png'});
  await Rpc('render.capture_pass', {pass_name: 'FinalBlit', frame_count: 512, output_format: 'png',
    output_directory: path.join(output, 'material_rotation'), file_prefix: 'material_rotation'});
  const observations = [];
  for (let step = 0; step < 24; ++step) {
    await Rpc('editor.set_scene_camera', {yaw_degrees: pose.yaw_degrees + step * .5, snap: false});
    observations.push(await Rpc('editor.get_scene_camera'));
    await Delay(50);
  }
  Write('material_rotation_observations.json', observations);
  for (let attempt = 0; attempt < 200; ++attempt) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'completed') { Write('material_rotation_status.json', status); break; }
    if (status.state === 'failed' || attempt === 199) throw Error(JSON.stringify(status));
    await Delay(100);
  }
  await Delay(1000);
  await Capture('material_fsr_settled', 'FinalBlit', 32, {output_format: 'png'});
  Write('completed.json', {scope: 'Isolated material Off/FSR static, vendor output and camera rotation'});
} finally {
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
