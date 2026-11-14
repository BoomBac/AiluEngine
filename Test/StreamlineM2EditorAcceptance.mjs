import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const [project, output] = process.argv.slice(2);
const scenario = process.env.AILU_STREAMLINE_ACCEPTANCE_SCENARIO || 'Normal';
const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json')));
const original = await Rpc('editor.get_scene_camera');
const pose = {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35, fov_degrees: 60, snap: true};
Write('original_camera.json', original);
function Require(value, message) { if (!value) throw Error(message); }
async function Observe(name, args) {
  await Rpc('editor.set_scene_camera', args);
  const begin = (await Rpc('editor.get_scene_camera')).frame;
  const deadline = Date.now() + 90000;
  let camera;
  do {
    await Delay(200);
    camera = await Rpc('editor.get_scene_camera');
    if (Date.now() > deadline) throw Error('Frame wait timed out');
  } while (camera.frame < begin + 12);
  Write(name + '_camera.json', camera);
  return camera;
}
function NativeResize(width, height) {
  return JSON.parse(execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', 'resize', '-X', String(width), '-Y', String(height)],
    {windowsHide: true, timeout: 30000}).toString());
}
function Click(x) {
  execFileSync('powershell.exe', ['-NoProfile', '-File', path.join(output, 'driver/TaaM8WindowControl.ps1'),
    '-TargetPid', String(session.pid), '-Action', 'click', '-X', String(x), '-Y', '20'], {windowsHide: true, timeout: 30000});
}
async function StopPlay() {
  for (let attempt = 0; attempt < 6; ++attempt) {
    Click(794); await Delay(500);
    if ((await Rpc('editor.get_state')).editor_mode === 'edit') return;
  }
  throw Error('Native Stop failed');
}
async function WaitCapture(name) {
  const deadline = Date.now() + 240000;
  for (;;) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'completed') { Write(name + '_status.json', status); return; }
    if (status.state === 'failed' || Date.now() > deadline) throw Error('Capture failed: ' + JSON.stringify(status));
    await Delay(200);
  }
}
const original_state = await Rpc('editor.get_state');
let undo_count = 0;
let playing = false;
async function WaitStartup() {
  const begin = original.frame;
  const deadline = Date.now() + 240000;
  while (Date.now() < deadline) {
    const camera = await Rpc('editor.get_scene_camera');
    if (camera.frame >= begin + 12) return;
    await Delay(250);
  }
  throw Error('Startup read-only frame warm-up timed out');
}
async function Sweep(name, direction, entity = null) {
  await Observe(name + '_begin', {...pose, sr_mode: 1, sr_quality: 0});
  await Rpc('render.capture_pass', {pass_name: 'SuperResolutionEvaluate', frame_count: 64, capture_output: false,
    access_index: 2, output_format: 'dds_native', output_directory: path.join(output, name), file_prefix: name});
  const observations = [];
  for (let step = 0; step < 24; ++step) {
    if (entity) {
      await Rpc('scene.set_property', {target: {kind: 'component', scene_guid: original_state.scene_guid,
        entity_guid: entity.entity_guid, component_type: 'Ailu.ECS.TransformComponent'},
        property_path: '_local_transform._position', value: [.03 * step * direction[0], 2 + .03 * step * direction[1],
          .03 * step * direction[2]]});
      ++undo_count;
    } else {
      await Rpc('editor.set_scene_camera', {position: pose.position.map((value, axis) => value + .03 * step * direction[axis]), snap: false});
    }
    observations.push(await Rpc('editor.get_scene_camera'));
    await Delay(40);
  }
  Write(name + '_observations.json', observations);
  await WaitCapture(name);
}
try {
  await WaitStartup();
  await Observe('warmup', {...pose, sr_mode: 0, aa_mode: 2});
  if (scenario !== 'Normal') {
    if (scenario === 'EvaluateFailure')
      await Rpc('render.capture_pass', {pass_name: 'SuperResolutionEvaluate', frame_count: 1, output_format: 'dds_native',
        output_directory: path.join(output, 'failure_frame_vendor'), file_prefix: 'failure_frame_vendor'});
    const fallback = await Observe('fallback', {sr_mode: 1, sr_quality: 0, aa_mode: 2});
    Require(!fallback.dlss_active && fallback.temporal_mode === 1, 'DLSS TAA fallback failed');
    if (scenario === 'EvaluateFailure') {
      const deadline = Date.now() + 240000;
      for (;;) {
        const status = await Rpc('render.capture_status');
        if (status.state === 'completed') { Write('failure_frame_vendor_status.json', status); break; }
        if (status.state === 'failed' || Date.now() > deadline) throw Error('Failure-frame capture failed: ' + JSON.stringify(status));
        await Delay(200);
      }
    }
    await Capture('fallback_taa', 'TemporalAA', 8);
    await Capture('fallback_final', 'FinalBlit', 16, {output_format: 'png'});
    const spatial = await Observe('fallback_spatial', {aa_mode: 0});
    Require(spatial.temporal_mode === 0 && spatial.jitter.every(value => value === 0), 'Fallback retained jitter');
    await Capture('fallback_spatial_final', 'FinalBlit', 8, {output_format: 'png'});
  } else {
    for (let quality = 0; quality < 3; ++quality) {
      const camera = await Observe('quality_' + quality, {sr_mode: 1, sr_quality: quality, aa_mode: 2, render_scale: .5});
      Require(camera.dlss_active && !camera.fsr_active && camera.temporal_mode === 2 && camera.sr_quality === quality,
        'DLSS requested/effective mode mismatch');
      await Capture('quality_' + quality + '_input', 'SuperResolutionEvaluate', 4, {capture_output: false, access_index: 0});
      await Capture('quality_' + quality + '_depth', 'SuperResolutionEvaluate', 4, {capture_output: false, access_index: 1});
      await Capture('quality_' + quality + '_mv', 'SuperResolutionEvaluate', 4, {capture_output: false, access_index: 2});
      await Capture('quality_' + quality + '_vendor', 'SuperResolutionEvaluate', 4);
      await Capture('quality_' + quality + '_final', 'FinalBlit', 16, {output_format: 'png'});
    }
    const cut = await Observe('cut', {position: [8, 4, -7], reset_history: true});
    await Capture('cut_final', 'FinalBlit', 16, {output_format: 'png'});
    Require((await Rpc('editor.get_scene_camera')).history_reset_revision === cut.history_reset_revision, 'Repeated cut reset');
    await Observe('motion_begin', {...pose, snap: true});
    await Rpc('render.capture_pass', {pass_name: 'FinalBlit', frame_count: 64, output_format: 'png',
      output_directory: path.join(output, 'motion_final'), file_prefix: 'motion_final'});
    const observations = [];
    for (let step = 0; step < 24; ++step) {
      await Rpc('editor.set_scene_camera', {position: [5 + .025 * step, 4, -7], yaw_degrees: -35 + .25 * step, snap: false});
      observations.push(await Rpc('editor.get_scene_camera'));
      await Delay(40);
    }
    Write('motion_observations.json', observations);
    const deadline = Date.now() + 240000;
    for (;;) {
      const status = await Rpc('render.capture_status');
      if (status.state === 'completed') { Write('motion_final_status.json', status); break; }
      if (status.state === 'failed' || Date.now() > deadline) throw Error('Motion capture failed: ' + JSON.stringify(status));
      await Delay(200);
    }
    for (const size of [[1600, 900], [1280, 720]]) {
      Write('resize_' + size[0] + '.json', NativeResize(...size));
      const camera = await Observe('resize_' + size[0], {...pose, sr_quality: 0});
      Require(camera.dlss_active, 'DLSS lost after resize');
      await Capture('resize_' + size[0] + '_final', 'FinalBlit', 8, {output_format: 'png'});
    }
    const yaw = pose.yaw_degrees * Math.PI / 180;
    const pitch = pose.pitch_degrees * Math.PI / 180;
    const right = [Math.cos(yaw), 0, -Math.sin(yaw)];
    const up = [Math.sin(yaw) * Math.sin(pitch), Math.cos(pitch), Math.cos(yaw) * Math.sin(pitch)];
    await Sweep('camera_right_mv', right);
    await Sweep('camera_up_mv', up);
    const meshes = await Rpc('scene.query_entities', {required_components: ['Ailu.ECS.StaticMeshComponent'], limit: 32});
    Require(meshes.items.length > 0, 'No moving mesh fixture');
    Write('moving_entity_before.json', await Rpc('scene.inspect_entity', {entity_guid: meshes.items[0].entity_guid,
      include_components: false, include_properties: false}));
    await Sweep('object_right_mv', right, meshes.items[0]);
    while (undo_count) { await Rpc('editor.undo'); --undo_count; }
    Write('moving_entity_after.json', await Rpc('scene.inspect_entity', {entity_guid: meshes.items[0].entity_guid,
      include_components: false, include_properties: false}));
    Click(494); await Delay(1000);
    playing = (await Rpc('editor.get_state')).editor_mode === 'play';
    Require(playing, 'Native Play failed');
    for (let quality = 0; quality < 3; ++quality) {
      await Rpc('editor.main_camera', {sr_mode: 1, sr_quality: quality, aa_mode: 2});
      await Delay(800);
      const camera = await Rpc('editor.main_camera');
      Require(camera.sr_mode === 1 && !camera.fsr_active && camera.temporal_mode === 2 && camera.sr_quality === quality,
        'Main Camera DLSS failed');
      Write('main_quality_' + quality + '_camera.json', camera);
      await Capture('main_quality_' + quality + '_vendor', 'SuperResolutionEvaluate', 4);
      await Capture('main_quality_' + quality + '_final', 'FinalBlit', 8, {output_format: 'png'});
    }
    await StopPlay(); playing = false;
    await Rpc('scene.create_entity', {name: 'M2TemporaryBloomVolume'}); ++undo_count;
    const volumes = await Rpc('scene.query_entities', {name: 'M2TemporaryBloomVolume', name_match: 'exact'});
    await Rpc('scene.add_component', {entity_guid: volumes.items[0].entity_guid,
      component_type: 'Ailu.ECS.PostprocessVolumeComponent'}); ++undo_count;
    await Observe('bloom', {...pose, sr_mode: 1, sr_quality: 0});
    await Capture('bloom_output', 'BloomCompose', 4);
    await Capture('bloom_final', 'FinalBlit', 8, {output_format: 'png'});
    while (undo_count) { await Rpc('editor.undo'); --undo_count; }
    const taa = await Observe('taa', {sr_mode: 0, aa_mode: 2, render_scale: 1});
    Require(taa.temporal_mode === 1 && !taa.dlss_active, 'TAA did not restore');
    await Capture('taa_output', 'TemporalAA', 8);
    await Capture('taa_final', 'FinalBlit', 16, {output_format: 'png'});
    const spatial = await Observe('spatial', {aa_mode: 0, render_scale: .5});
    Require(spatial.temporal_mode === 0 && spatial.jitter.every(value => value === 0) &&
      spatial.render_width === Math.round(spatial.width * .5), 'Spatial/manual scale did not restore');
    await Capture('spatial_final', 'FinalBlit', 8, {output_format: 'png'});
    Write('gpu_timings.json', await Rpc('render.gpu_timings'));
  }
  Write('completed.json', {scenario, scope: 'DLSS three qualities, input/depth/MV/output, cut, motion, resize and fallback; SDK result verified from log separately'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  if (playing) await StopPlay();
  while (undo_count) { await Rpc('editor.undo'); --undo_count; }
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, sr_mode: original.sr_mode,
    sr_quality: original.sr_quality, render_scale: original.render_scale, aa_mode: original.aa_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
