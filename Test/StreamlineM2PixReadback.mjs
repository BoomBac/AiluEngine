import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
const startup_deadline = Date.now() + 240000;
while ((await Rpc('editor.get_scene_camera')).frame < original.frame + 12) {
  if (Date.now() > startup_deadline) throw Error('PIX readback startup frame wait timed out');
  await Delay(250);
}
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35,
    fov_degrees: 60, aa_mode: 2, sr_mode: 1, sr_quality: 0, render_scale: 1, reset_history: true, snap: true});
  const first = (await Rpc('editor.get_scene_camera')).frame;
  const warmup_deadline = Date.now() + 240000;
  while ((await Rpc('editor.get_scene_camera')).frame < first + 24) {
    if (Date.now() > warmup_deadline) throw Error('PIX readback warm-up timed out');
    await Delay(250);
  }
  const active = await Rpc('editor.get_scene_camera');
  Write('active_camera.json', active);
  if (!active.dlss_active) throw Error('Readback probe requires active DLSS');
  await Capture('final_before', 'FinalBlit', 4, {output_format: 'png'});
  Write('readback_request.json', await Rpc('render.capture_pass', {pass_name: 'SuperResolutionEvaluate', frame_count: 128,
    output_format: 'dds_native', output_directory: path.join(output, 'live_vendor'), file_prefix: 'live_vendor'}));
  Write('before_request_camera.json', await Rpc('editor.get_scene_camera'));
  Write('capture_request.json', await Rpc('render.capture_gpu', {backend: 'pix', open_ui: false}));
  Write('after_request_camera.json', await Rpc('editor.get_scene_camera'));
  const deadline = Date.now() + 240000;
  let previous_size = -1;
  let stable = 0;
  let captured = false;
  let readback_completed = false;
  while (Date.now() < deadline) {
    const status = await Rpc('render.capture_status');
    if (status.state === 'failed') throw Error(JSON.stringify(status));
    if (status.state === 'completed' && !readback_completed) {
      Write('live_vendor_status.json', status);
      readback_completed = true;
    }
    const files = fs.readdirSync(output).filter(name => name.endsWith('.wpix') && name !== 'dlss.wpix');
    if (files.length === 1 && !captured) {
      const source = path.join(output, files[0]);
      const size = fs.statSync(source).size;
      stable = size > 0 && size === previous_size ? stable + 1 : 0;
      previous_size = size;
      if (stable >= 10) {
        const destination = path.join(output, 'dlss.wpix');
        fs.copyFileSync(source, destination, fs.constants.COPYFILE_EXCL);
        Write('native_capture.json', {path: destination, bytes: size,
          sha256: crypto.createHash('sha256').update(fs.readFileSync(destination)).digest('hex')});
        captured = true;
      }
    }
    if (captured && readback_completed) break;
    await Delay(300);
  }
  if (!captured || !readback_completed) throw Error('PIX/readback probe incomplete');
  await Capture('final_after', 'FinalBlit', 4, {output_format: 'png'});
  Write('completed.json', {scope: 'Concurrent PIX native capture and live SR GPU readback; replay is a separate check'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, sr_quality: original.sr_quality, render_scale: original.render_scale, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
