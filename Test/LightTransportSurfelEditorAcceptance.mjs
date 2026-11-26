import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';

const [project_arg, output_arg, expected_pid_arg, cpu_reference_policy = 'require'] = process.argv.slice(2);
if (!project_arg || !output_arg || !expected_pid_arg) {
  throw Error('Usage: node Test/LightTransportSurfelEditorAcceptance.mjs PROJECT OUTPUT EXPECTED_EDITOR_PID [require|allow-cpu-reference-reject]');
}

const project = path.resolve(project_arg);
const output = path.resolve(output_arg);
const expected_pid = Number(expected_pid_arg);
const kCpuSamplesPerSurfel = 4096;
if (!Number.isSafeInteger(expected_pid) || expected_pid <= 0) throw Error('EXPECTED_EDITOR_PID must be a positive integer');
const session_path = path.join(project, '.ailu', 'editor_session.json');
const session = JSON.parse(fs.readFileSync(session_path, 'utf8'));
if (session.pid !== expected_pid) throw Error(`Editor session pid ${session.pid} does not match requested pid ${expected_pid}`);
process.kill(expected_pid, 0);
if (fs.existsSync(output) && fs.readdirSync(output).length !== 0) throw Error(`Output directory must be new or empty: ${output}`);
fs.mkdirSync(output, {recursive: true});

const pipe_name = session.pipe_name || `\\\\.\\pipe\\${session.session_id}`;
let request_id = 0;

function RpcOnce(method, arguments_ = {}) {
  return new Promise((resolve, reject) => {
    const socket = net.createConnection(pipe_name);
    let received = Buffer.alloc(0);
    let completed = false;
    socket.setTimeout(30000, () => socket.destroy(Error(`Editor RPC timeout: ${method}`)));
    socket.on('error', reject);
    socket.on('close', () => {
      if (!completed) reject(Error(`Editor RPC closed before reply: ${method}`));
    });
    socket.on('connect', () => {
      const body = Buffer.from(JSON.stringify({
        request_id: ++request_id,
        method,
        arguments: arguments_,
        context: {caller: 'LightTransport M4 acceptance', allow_write: true, allow_destructive: true, interactive: false},
      }));
      const header = Buffer.alloc(4);
      header.writeUInt32LE(body.length);
      socket.write(Buffer.concat([header, body]));
    });
    socket.on('data', data => {
      received = Buffer.concat([received, data]);
      if (received.length < 4 || received.length < 4 + received.readUInt32LE(0)) return;
      const envelope = JSON.parse(received.subarray(4, 4 + received.readUInt32LE(0)));
      completed = true;
      socket.end();
      if (!envelope.success) reject(Error(`${method}: ${JSON.stringify(envelope.error)}`));
      else resolve(envelope.data);
    });
  });
}

async function Rpc(method, arguments_ = {}) {
  for (let attempt = 0; attempt < 4; ++attempt) {
    try { return await RpcOnce(method, arguments_); }
    catch (error) {
      if (attempt === 3) throw error;
      await new Promise(resolve => setTimeout(resolve, 100));
    }
  }
}

function Require(condition, message) {
  if (!condition) throw Error(message);
}

function VerifyFill(result, expected_mode, geometry_hash, point_count) {
  Require(result.action === 'fill' && result.operation_succeeded === true && result.last_succeeded === true,
          `${expected_mode} fill failed: ${result.error || result.message}`);
  Require(result.mode === expected_mode, `${expected_mode} fill returned mode ${result.mode}`);
  Require(result.geometry_stable === true && result.geometry_hash === geometry_hash,
          `${expected_mode} changed static Placement geometry`);
  Require(result.point_count === point_count, `${expected_mode} changed the fixed Surfel count`);
  Require(result.input_point_hash === result.output_point_hash, `${expected_mode} changed stable point identity/order`);
  Require(result.error_count === 0 && result.non_finite_count === 0, `${expected_mode} reported numerical errors`);
}

function ReadCsv(path_name) {
  const lines = fs.readFileSync(path_name, 'utf8').trimEnd().split(/\r?\n/);
  const metadata = Object.fromEntries(lines[0].slice(2).split(',').map(field => {
    const separator = field.indexOf('=');
    return [field.slice(0, separator), field.slice(separator + 1)];
  }));
  const data_lines = lines.filter(line => line.length > 0 && !line.startsWith('#'));
  const header = data_lines[0].split(',');
  Require(header[0] === 'stable_id' && header.includes('sample_count'), 'CSV data header is missing');
  const rows = data_lines.slice(1).map(line => {
    const values = line.split(',');
    Require(values.length === header.length, 'CSV point row has an unexpected field count');
    return Object.fromEntries(values.map((value, index) => [header[index], value]));
  });
  return {metadata, rows};
}

function VerifyConstantCsv(csv_path, expected_rgb, count) {
  const {rows} = ReadCsv(csv_path);
  Require(rows.length === count, `manual export row count ${rows.length} differs from ${count}`);
  for (const row of rows) {
    for (const [channel, expected] of [['irradiance_r', expected_rgb[0]], ['irradiance_g', expected_rgb[1]],
                                      ['irradiance_b', expected_rgb[2]]])
      Require(Math.abs(Number(row[channel]) - expected) <= 1e-7, `manual export ${channel} differs from requested RGB`);
    Require(Number(row.sample_count) === 0, 'manual values must not claim traced samples');
  }
}

function VerifyGradientCsv(csv_path, count, axis, scale, offset) {
  const {rows} = ReadCsv(csv_path);
  Require(rows.length === count, `gradient export row count ${rows.length} differs from ${count}`);
  for (const row of rows) {
    const position_axis = Number(row.position_x) * axis[0] + Number(row.position_y) * axis[1] + Number(row.position_z) * axis[2];
    const expected = offset.map((value, channel) => Math.max(0, value + scale[channel] * position_axis));
    for (const [channel, column] of ['irradiance_r', 'irradiance_g', 'irradiance_b'].entries())
      Require(Math.abs(Number(row[column]) - expected[channel]) <= 2e-6,
              `gradient export ${column} differs from its analytic world-space function`);
    Require(Number(row.sample_count) === 0, 'gradient values must not claim traced samples');
  }
}

function VerifyStableReferenceStatus(status, expected_hash, point_count) {
  Require(status.result_succeeded === true, `reference result became invalid: ${status.message || status.error}`);
  Require(status.lighting_hash === expected_hash, 'lighting hash changed without an explicit fill/reset');
  Require(status.point_count === point_count, 'point count changed while checking reference stability');
}

async function WaitForFrameAdvance(initial_frame, timeout_ms = 10000) {
  const deadline = Date.now() + timeout_ms;
  let status;
  while (Date.now() < deadline) {
    status = await Rpc('render.surfel_cpu_static', {action: 'status'});
    if (status.frame_index > initial_frame) return status;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  throw Error(`Editor did not advance a rendered frame from ${initial_frame}`);
}

const report = {
  editor_pid: expected_pid,
  project,
  session_id: session.session_id,
  outputs: {},
  operations: {},
};

try {
  const rebuild = await Rpc('render.surfel_cpu_static', {action: 'rebuild', sample_spacing: 0.5, seed: 20261126});
  Require(rebuild.operation_succeeded === true && rebuild.has_result === true, `CPU Static rebuild failed: ${rebuild.message}`);
  const placement = await Rpc('render.surfel_cpu_static', {action: 'status'});
  // The existing Placement command emits decimal checksums; the reference command emits fixed-width hex hashes.
  const geometry_hash = BigInt(placement.geometry_checksum).toString(16).padStart(16, '0');
  const point_count = placement.point_count;
  Require(typeof geometry_hash === 'string' && geometry_hash.length > 0 && point_count > 0,
          'CPU Static placement produced no stable geometry snapshot');
  report.placement = {geometry_hash, point_count, build_serial: placement.build_serial};

  // Set visualization flags before producing a scene-bound CPU result so this
  // automation does not mutate Scene edit state after publication.
  const debug_state = await Rpc('render.surfel_debug_settings', {debug_draw_surfels: true, debug_show_irradiance: true,
    debug_lighting_mode: 1});
  Require(debug_state.debug_draw_surfels === true && debug_state.debug_show_irradiance === true &&
          debug_state.debug_lighting_mode === 1, 'Surfel irradiance debug flags were not applied');

  const manual_rgb = [0.25, 0.5, 0.75];
  const manual = await Rpc('render.surfel_reference', {action: 'fill', mode: 'manual_constant', rgb: manual_rgb});
  report.operations.manual_constant = manual;
  VerifyFill(manual, 'manual_constant', geometry_hash, point_count);
  const manual_path = path.join(output, 'manual_constant.csv');
  await Rpc('render.surfel_reference', {action: 'export', path: manual_path});
  VerifyConstantCsv(manual_path, manual_rgb, point_count);
  report.outputs.manual_constant = {path: manual_path, input_point_hash: manual.input_point_hash,
    geometry_hash: manual.geometry_hash, lighting_hash: manual.lighting_hash};

  const gradient_axis = [0, 0, 1];
  const gradient_scale = [0.25, 0.5, 0.75];
  const gradient_offset = [1, 1.5, 2];
  const gradient = await Rpc('render.surfel_reference', {action: 'fill', mode: 'analytic_gradient',
    gradient_axis, gradient_scale, gradient_offset});
  report.operations.analytic_gradient = gradient;
  VerifyFill(gradient, 'analytic_gradient', geometry_hash, point_count);
  Require(gradient.input_point_hash === manual.input_point_hash, 'gradient fill must reuse the ManualConstant point snapshot');
  const gradient_path = path.join(output, 'analytic_gradient.csv');
  await Rpc('render.surfel_reference', {action: 'export', path: gradient_path});
  VerifyGradientCsv(gradient_path, point_count, gradient_axis, gradient_scale, gradient_offset);
  report.outputs.analytic_gradient = {path: gradient_path, input_point_hash: gradient.input_point_hash,
    geometry_hash: gradient.geometry_hash, lighting_hash: gradient.lighting_hash};

  const cpu_reference = await Rpc('render.surfel_reference', {action: 'fill', mode: 'cpu_reference',
    samples_per_surfel: kCpuSamplesPerSurfel, seed: 731, profile: 'opaque_ggx_single_surface_scatter',
    environment_enabled: true, constant_environment: [0.1, 0.12, 0.15]});
  report.operations.cpu_reference = cpu_reference;
  if (cpu_reference.operation_succeeded === true) {
    VerifyFill(cpu_reference, 'cpu_reference', geometry_hash, point_count);
    Require(cpu_reference.input_point_hash === manual.input_point_hash, 'CPU reference fill must reuse the same fixed point snapshot');
    Require(cpu_reference.total_samples === String(point_count * kCpuSamplesPerSurfel), 'CPU reference sample count differs from requested budget');
    const cpu_path = path.join(output, 'cpu_reference.csv');
    await Rpc('render.surfel_reference', {action: 'export', path: cpu_path});
    const {rows} = ReadCsv(cpu_path);
    Require(rows.length === point_count && rows.every(row => Number(row.sample_count) === kCpuSamplesPerSurfel),
            'CPU reference export has incomplete point/sample data');
    report.outputs.cpu_reference = {status: 'passed', path: cpu_path, input_point_hash: cpu_reference.input_point_hash,
      geometry_hash: cpu_reference.geometry_hash, lighting_hash: cpu_reference.lighting_hash,
      total_samples: cpu_reference.total_samples};

    const repeated = await Rpc('render.surfel_reference', {action: 'fill', mode: 'cpu_reference',
      samples_per_surfel: kCpuSamplesPerSurfel, seed: 731, profile: 'opaque_ggx_single_surface_scatter',
      environment_enabled: true, constant_environment: [0.1, 0.12, 0.15]});
    VerifyFill(repeated, 'cpu_reference', geometry_hash, point_count);
    Require(repeated.lighting_hash === cpu_reference.lighting_hash &&
      repeated.input_point_hash === cpu_reference.input_point_hash && repeated.output_point_hash === cpu_reference.output_point_hash,
      'identical CPU reference inputs were not deterministic');
    report.outputs.cpu_reference.repeat_lighting_hash = repeated.lighting_hash;

    const camera_before = await Rpc('editor.get_scene_camera');
    Require(Array.isArray(camera_before.position) && camera_before.position.length === 3,
      'SceneView camera pose was unavailable for camera-independence check');
    const camera_position = camera_before.target_position;
    Require(Array.isArray(camera_position) && camera_position.length === 3,
      'SceneView target camera position was unavailable');
    await Rpc('editor.set_scene_camera', {position: [camera_position[0] + 0.25, camera_position[1], camera_position[2]],
      pitch_degrees: camera_before.pitch_degrees, yaw_degrees: camera_before.yaw_degrees, snap: true});
    const moved_status = await Rpc('render.surfel_reference', {action: 'status'});
    VerifyStableReferenceStatus(moved_status, repeated.lighting_hash, point_count);
    await Rpc('editor.set_scene_camera', {position: camera_position,
      pitch_degrees: camera_before.pitch_degrees, yaw_degrees: camera_before.yaw_degrees, snap: true});
    const restored_status = await Rpc('render.surfel_reference', {action: 'status'});
    VerifyStableReferenceStatus(restored_status, repeated.lighting_hash, point_count);

    const failed_fill = await Rpc('render.surfel_reference', {action: 'fill', mode: 'manual_constant', rgb: [-1, 0.5, 0.75]});
    Require(failed_fill.operation_succeeded === false && failed_fill.last_succeeded === false,
      'invalid manual fill was not rejected');
    Require(failed_fill.lighting_hash === repeated.lighting_hash && failed_fill.result_succeeded === true,
      'failed fill did not preserve the previous complete CPU reference result');
    const preserved = await Rpc('render.surfel_reference', {action: 'status'});
    VerifyStableReferenceStatus(preserved, repeated.lighting_hash, point_count);
    report.failed_fill_preserved_result = true;
  } else {
    Require(cpu_reference.last_succeeded === false && typeof cpu_reference.error === 'string' && cpu_reference.error.length > 0,
            'Unsupported CPU reference scene was not explicitly rejected');
    report.outputs.cpu_reference = {status: 'explicitly_rejected', error: cpu_reference.error,
      geometry_hash: cpu_reference.geometry_hash, input_point_hash: cpu_reference.input_point_hash};
    if (cpu_reference_policy !== 'allow-cpu-reference-reject')
      throw Error(`CPU Reference fixture was rejected: ${cpu_reference.error}`);
  }

  const reference_status = await Rpc('render.surfel_reference', {action: 'status'});
  const frame_before = Number(placement.frame_index);
  const next_placement = await WaitForFrameAdvance(frame_before);
  const upload_status = await Rpc('render.surfel_cpu_static', {action: 'status'});
  Require(upload_status.buffer_ready === true && upload_status.runtime_buffer_ready === true &&
          upload_status.runtime_surfel_count === point_count,
    'Debug Surfel upload path did not report ready with the expected runtime count');
  VerifyStableReferenceStatus(await Rpc('render.surfel_reference', {action: 'status'}),
    reference_status.lighting_hash, point_count);
  report.runtime_upload = {debug_buffer_ready: upload_status.buffer_ready,
    runtime_buffer_ready: upload_status.runtime_buffer_ready, runtime_surfel_count: upload_status.runtime_surfel_count,
    frame_before: frame_before, frame_after: next_placement.frame_index,
    evidence: 'CPU-side resource readiness/count only; no GPU readback or image validation'};

  const original_theme = await Rpc('editor.theme');
  const original_preset = original_theme.preset;
  const alternate_preset = original_preset === 'Light' ? 'Dark' : 'Light';
  const alternate_theme = await Rpc('editor.theme', {preset: alternate_preset});
  Require(alternate_theme.preset === alternate_preset, `Editor theme did not switch to ${alternate_preset}`);
  await Rpc('editor.theme', {preset: original_preset});
  report.theme_commands = {switched_to: alternate_preset, restored_to: original_preset,
    evidence: 'theme RPC accepted; native visual interaction not verified'};

  const reset = await Rpc('render.surfel_reference', {action: 'reset'});
  Require(reset.operation_succeeded === true && reset.result_succeeded === false && reset.point_count === point_count,
    'reference reset failed or altered fixed point count');
  report.reset = {operation_succeeded: reset.operation_succeeded, point_count: reset.point_count};
  fs.writeFileSync(path.join(output, 'validation.json'), JSON.stringify(report, null, 2));
  console.log(`LightTransportSurfelEditorAcceptance PASS pid=${expected_pid} points=${point_count}`);
} catch (error) {
  report.error = String(error?.stack || error);
  fs.writeFileSync(path.join(output, 'validation.json'), JSON.stringify(report, null, 2));
  throw error;
}
