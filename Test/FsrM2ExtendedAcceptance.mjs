import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const [project, output] = process.argv.slice(2);
const script_root = path.dirname(fileURLToPath(import.meta.url));
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const options = JSON.parse(fs.readFileSync(path.join(output, 'acceptance-options.json'), 'utf8').replace(/^\uFEFF/, ''));
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
Write('original_state.json', await Rpc('editor.get_state'));
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
function Click(x, y = 20) {
  return execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(script_root, 'TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', 'click', '-X', String(x), '-Y', String(y)],
    {windowsHide: true, timeout: 20000}).toString();
}
async function StopPlay() {
  const attempts = [];
  for (let attempt = 0; attempt < 6; ++attempt) {
    const click = Click(720);
    await Delay(500);
    const state = await Rpc('editor.get_state');
    attempts.push({click, state});
    Write('stop_attempts.json', attempts);
    if (state.editor_mode === 'edit') return;
  }
  throw Error('Native Stop did not exit Play');
}
async function Settled(name) {
  await Delay(1000);
  await Capture(name, 'FinalBlit', 32, {output_format: 'png'});
}
async function Rotate(name, mode, sign) {
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: mode, aa_mode: 0});
  await Delay(1200);
  await Rpc('render.capture_pass', {pass_name: 'FinalBlit', frame_count: 512, output_format: 'png',
    output_directory: path.join(output, name), file_prefix: name});
  const observations = [];
  for (let step = 0; step < 24; ++step) {
    await Rpc('editor.set_scene_camera', {yaw_degrees: pose.yaw_degrees + sign * step * .6, snap: false});
    observations.push(await Rpc('editor.get_scene_camera'));
    await Delay(50);
  }
  Write(name + '_observations.json', observations);
  for (let attempt = 0; attempt < 200; ++attempt) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'completed') { Write(name + '_status.json', status); break; }
    if (status.state === 'failed') throw Error(JSON.stringify(status));
    if (attempt === 199) throw Error('Rotation capture timeout');
    await Delay(100);
  }
  await Settled(name + '_settled');
}
let in_play = false;
let undo_count = 0;
try {
  await Rpc('editor.set_scene_camera', {...pose, sr_mode: options.Scenario === 'TaaBaseline' ? 0 : 2, aa_mode: 2});
  await Delay(1800);
  const camera = await Rpc('editor.get_scene_camera');
  Write('requested_fsr_camera.json', camera);
  if (options.Scenario !== 'Normal') {
    if (camera.fsr_active || camera.temporal_mode !== 1) throw Error('Unavailable FSR did not fall back to TAA');
    await Capture('fallback_taa', 'TemporalAA', 8);
    await Settled('fallback_final');
    await Rpc('editor.set_scene_camera', {aa_mode: 0});
    await Delay(500);
    const spatial = await Rpc('editor.get_scene_camera');
    Write('fallback_spatial_camera.json', spatial);
    if (spatial.temporal_mode !== 0 || spatial.jitter.some(value => value !== 0)) throw Error('Fallback spatial jitter');
    await Settled('fallback_spatial_final');
    Write('completed.json', {scenario: options.Scenario, fallback_taa: true, fallback_spatial: true});
  } else {
    if (!camera.fsr_active || camera.temporal_mode !== 3) throw Error('FSR inactive');
    // No volume deliberately disables Bloom in the baseline fixture. Create an explicit temporary global volume.
    await Rpc('scene.create_entity', {name: 'M2TemporaryBloomVolume'}); ++undo_count;
    const volumes = await Rpc('scene.query_entities', {name: 'M2TemporaryBloomVolume', name_match: 'exact'});
    const volume_guid = volumes.items[0].entity_guid;
    await Rpc('scene.add_component', {entity_guid: volume_guid, component_type: 'Ailu.ECS.PostprocessVolumeComponent'}); ++undo_count;
    Write('bloom_volume.json', {volume_guid, enabled: true, source: 'BloomSettings constructor default; capture verifies pass existence'});
    await Delay(1000);
    await Capture('fsr_bloom', 'BloomCompose', 8);
    await Capture('fsr_tonemap', 'ToneMapping', 8);
    await Settled('fsr_static');
    await Rotate('off_rotate_left', 0, -1);
    await Rotate('fsr_rotate_left', 2, -1);
    await Rotate('off_rotate_right', 0, 1);
    await Rotate('fsr_rotate_right', 2, 1);
    await Rpc('editor.set_scene_camera', {sr_mode: 0, aa_mode: 0});
    Write('play_click.json', Click(568));
    await Delay(1500);
    const play = await Rpc('editor.get_state');
    Write('play_state.json', play);
    in_play = play.editor_mode === 'play';
    if (!in_play) throw Error('Native Play did not enter');
    Write('main_request.json', await Rpc('editor.main_camera', {sr_mode: 2, aa_mode: 2}));
    await Delay(1500);
    const main = await Rpc('editor.main_camera');
    Write('main_active.json', main);
    if (!main.fsr_active || main.temporal_mode !== 3 || main.render_width >= main.output_width) throw Error('Main Camera FSR inactive');
    await Capture('main_vendor', 'SuperResolutionEvaluate', 8);
    await Capture('main_bloom', 'BloomCompose', 8);
    await Settled('main_final');
    await StopPlay();
    in_play = (await Rpc('editor.get_state')).editor_mode === 'play';
    if (in_play) throw Error('Native Stop did not exit Play');
    Write('completed.json', {scenario: options.Scenario, main_camera: true, bloom: true, rotations: 4});
  }
} finally {
  if (in_play) await StopPlay();
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
  Write('restored_state.json', await Rpc('editor.get_state'));
}
