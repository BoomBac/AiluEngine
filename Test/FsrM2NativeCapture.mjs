import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {Rpc, Write, Capture, Delay} from './TaaEditorAcceptanceClient.mjs';

const output = process.argv[3];
const camera = await Rpc('editor.get_scene_camera');
Write('original_camera.json', camera);
const startup_frame = (await Rpc('editor.get_scene_camera')).frame;
for (let startup_attempt = 0; ; ++startup_attempt) {
  if ((await Rpc('editor.get_scene_camera')).frame >= startup_frame + 8) break;
  if (startup_attempt >= 400) throw Error('Startup frame warm-up timed out');
  await Delay(250);
}
try {
  await Rpc('editor.set_scene_camera', {position: [5, 4, -7], pitch_degrees: 23, yaw_degrees: -35,
    aa_mode: 2, sr_mode: 2, reset_history: true, snap: true});
  await Delay(1500);
  const active = await Rpc('editor.get_scene_camera');
  Write('active_camera.json', active);
  if (!active.fsr_active) throw Error('Native capture requires actual FSR dispatch');
  await Capture('fsr_before', 'FinalBlit', 2, {output_format: 'png'});
  Write('capture_request.json', await Rpc('render.capture_gpu', {backend: 'renderdoc', open_ui: false}));
  let previous_size = -1;
  let stable_samples = 0;
  let copied = false;
  for (let attempt = 0; attempt < 150; ++attempt) {
    const directory = path.join(output, 'RenderDocCapture');
    const captures = fs.existsSync(directory) ? fs.readdirSync(directory, {recursive: true}).filter(name => name.endsWith('.rdc')) : [];
    if (captures.length) {
      const source = path.join(directory, captures[0]);
      const size = fs.statSync(source).size;
      stable_samples = size > 0 && size === previous_size ? stable_samples + 1 : 0;
      previous_size = size;
      if (stable_samples >= 4) {
        const destination = path.join(output, 'fsr.rdc');
        fs.copyFileSync(source, destination, fs.constants.COPYFILE_EXCL);
        Write('native_capture.json', {path: destination, bytes: size,
          sha256: crypto.createHash('sha256').update(fs.readFileSync(destination)).digest('hex')});
        copied = true;
        break;
      }
    }
    await Delay(200);
  }
  if (!copied) throw Error('No completed RenderDoc file within the capture deadline');
  await Capture('fsr_after', 'FinalBlit', 2, {output_format: 'png'});
  Write('completed.json', {scope: 'Native FSR capture transport; replay/state inspection is separate'});
} finally {
  await Rpc('editor.set_scene_camera', {position: camera.target_position, pitch_degrees: camera.pitch_degrees,
    yaw_degrees: camera.yaw_degrees, fov_degrees: camera.fov_degrees, aa_mode: camera.aa_mode,
    sr_mode: camera.sr_mode, snap: true});
  Write('restored_camera.json', await Rpc('editor.get_scene_camera'));
}
