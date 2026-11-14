import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const original = await Rpc('editor.get_scene_camera');
Write('original_camera.json', original);
const startup_deadline = Date.now() + 240000;
while ((await Rpc('editor.get_scene_camera')).frame < original.frame + 12) {
  if (Date.now() > startup_deadline) throw Error('Startup frame warm-up timed out');
  await Delay(250);
}
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35,
    fov_degrees: 60, aa_mode: 2, sr_mode: 1, sr_quality: 0, reset_history: true, snap: true});
  await Delay(1500);
  const active = await Rpc('editor.get_scene_camera');
  Write('active_camera.json', active);
  if (!active.dlss_active || active.temporal_mode !== 2) throw Error('PIX capture requires actual DLSS dispatch');
  await Capture('dlss_before', 'FinalBlit', 4, {output_format: 'png'});
  // Query a live camera immediately before requesting the next frame; do not use buffered CSV frame indices.
  Write('capture_camera.json', await Rpc('editor.get_scene_camera'));
  Write('capture_request.json', await Rpc('render.capture_gpu', {backend: 'pix', open_ui: false}));
  const deadline = Date.now() + 180000;
  let previous_size = -1;
  let stable_samples = 0;
  let captured = false;
  while (Date.now() < deadline) {
    const captures = fs.readdirSync(output).filter(name => name.endsWith('.wpix'));
    if (captures.length === 1) {
      const source = path.join(output, captures[0]);
      const size = fs.statSync(source).size;
      stable_samples = size > 0 && size === previous_size ? stable_samples + 1 : 0;
      previous_size = size;
      if (stable_samples >= 10) {
        const destination = path.join(output, 'dlss.wpix');
        fs.copyFileSync(source, destination, fs.constants.COPYFILE_EXCL);
        Write('native_capture.json', {path: destination, bytes: size,
          sha256: crypto.createHash('sha256').update(fs.readFileSync(destination)).digest('hex')});
        captured = true;
        break;
      }
    }
    await Delay(300);
  }
  if (!captured) throw Error('No completed PIX capture within the deadline');
  await Capture('dlss_after', 'FinalBlit', 4, {output_format: 'png'});
  Write('after_camera.json', await Rpc('editor.get_scene_camera'));
  Write('completed.json', {scope: 'Actual DLSS PIX capture transport; GPU replay/state inspection remain separate'});
} catch (error) {
  Write('driver-failure.json', {message: String(error), stack: error.stack});
  throw error;
} finally {
  await Rpc('editor.set_scene_camera', {position: original.target_position, pitch_degrees: original.pitch_degrees,
    yaw_degrees: original.yaw_degrees, fov_degrees: original.fov_degrees, aa_mode: original.aa_mode,
    sr_mode: original.sr_mode, sr_quality: original.sr_quality, render_scale: original.render_scale, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
