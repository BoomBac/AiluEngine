// Debug automation acceptance only; captured PNGs still require visual review and native input acceptance.
// node Test/UIAnimationValidation.mjs PROJECT F:/AiluEngine/TestArtifacts/<unique-run> EXPECTED_PID
import assert from 'node:assert/strict';
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';

const [project_path, output_path, expected_pid_text] = process.argv.slice(2);
if (!project_path || !output_path || !expected_pid_text)
  throw Error('Usage: node Test/UIAnimationValidation.mjs PROJECT OUTPUT EXPECTED_PID');
const project = path.resolve(project_path);
const output = path.resolve(output_path);
const expected_pid = Number(expected_pid_text);
assert(Number.isSafeInteger(expected_pid) && expected_pid > 0, 'EXPECTED_PID must be a positive integer');
assert(/^f:\\ailuengine\\testartifacts\\.+/i.test(output), 'OUTPUT must be a task directory under F:/AiluEngine/TestArtifacts/');
assert(!fs.existsSync(path.join(output, 'result.json')), 'Use a fresh output directory; existing result.json must be preserved');
fs.mkdirSync(path.join(output, 'raw'), {recursive: true});
const session_path = path.join(project, '.ailu/editor_session.json');
const Delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const Write = (name, value) => fs.writeFileSync(path.join(output, name), JSON.stringify(value, null, 2));
const methods = new Set(['editor.theme', 'editor.ui_animation_demo', 'editor.chrome', 'render.capture_window', 'render.capture_status']);
const target_names = ['UIAnimationDemoMove', 'UIAnimationDemoScale', 'UIAnimationDemoRotate'];
let request_id = 0;
let session_id;
let rpc_queue = Promise.resolve();

async function WaitForSession() {
  const deadline = Date.now() + 30000;
  while (Date.now() < deadline) {
    try {
      const session = JSON.parse(fs.readFileSync(session_path, 'utf8'));
      if (session.pid === expected_pid && typeof session.session_id === 'string' && session.session_id) {
        session_id = session.session_id;
        Write('session.json', session);
        return;
      }
    } catch {}
    await Delay(100);
  }
  throw Error(`No matching Editor session for PID ${expected_pid}: ${session_path}`);
}

async function AttemptRpc(method, arguments_) {
  assert(methods.has(method), `RPC outside acceptance allowlist: ${method}`);
  const session = JSON.parse(fs.readFileSync(session_path, 'utf8'));
  assert.equal(session.pid, expected_pid, 'Editor session PID changed during acceptance');
  assert.equal(session.session_id, session_id, 'Editor automation session changed during acceptance');
  const id = ++request_id;
  return await new Promise((resolve, reject) => {
    const pipe = net.createConnection('\\\\.\\pipe\\' + session_id);
    let buffer = Buffer.alloc(0);
    let settled = false;
    let connected = false;
    const Finish = (error, response) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      pipe.destroy();
      fs.appendFileSync(path.join(output, 'raw', 'rpc.jsonl'), JSON.stringify({
        request_id: id, method, arguments: arguments_, response, error: error?.message, time: new Date().toISOString()
      }) + '\n');
      if (error) reject(error); else resolve(response.data);
    };
    const timer = setTimeout(() => Finish(Error(`RPC timeout: ${method}`)), 20000);
    pipe.once('error', error => {
      error.retry_connection = !connected && ['EBUSY', 'ENOENT', 'ECONNREFUSED'].includes(error.code);
      Finish(error);
    });
    pipe.once('close', () => Finish(Error(`Pipe closed before response: ${method}`)));
    pipe.once('connect', () => {
      connected = true;
      // The existing service gates theme changes and PNG capture as kExternalEffect through allow_destructive.
      // This client restricts itself to the five methods above; it never saves a scene or invokes destructive operations.
      const body = Buffer.from(JSON.stringify({request_id: id, method, arguments: arguments_,
        context: {caller: 'UI Animation M1 acceptance', allow_write: true, allow_destructive: true, interactive: false}}));
      const header = Buffer.alloc(4);
      header.writeUInt32LE(body.length);
      pipe.write(Buffer.concat([header, body]));
    });
    pipe.on('data', bytes => {
      buffer = Buffer.concat([buffer, bytes]);
      if (buffer.length < 4) return;
      const body_length = buffer.readUInt32LE(0);
      if (body_length > 64 * 1024 * 1024) return Finish(Error('RPC response exceeds 64 MiB'));
      if (buffer.length < body_length + 4) return;
      try {
        const response = JSON.parse(buffer.subarray(4, 4 + body_length).toString('utf8'));
        if (!response.success) Finish(Error(JSON.stringify(response)), response);
        else Finish(null, response);
      } catch (error) { Finish(error); }
    });
  });
}

function Rpc(method, arguments_ = {}) {
  // Serialize all named-pipe requests, including cleanup after a failure.
  const pending = rpc_queue.then(async () => {
    for (let attempt = 0; ; ++attempt) {
      try { return await AttemptRpc(method, arguments_); }
      catch (error) {
        // Retry only a connection which never sent a request; never replay a possibly applied mutation.
        if (!error.retry_connection || attempt === 19) throw error;
        await Delay(100);
      }
    }
  });
  rpc_queue = pending.catch(() => {});
  return pending;
}

async function Chrome(name) {
  const chrome = await Rpc('editor.chrome');
  Write(`raw/${name}_chrome.json`, chrome);
  assert(Array.isArray(chrome.widgets), 'editor.chrome missing widgets');
  assert(Number.isInteger(chrome.animation_active_count), 'editor.chrome missing animation_active_count');
  assert(Number.isInteger(chrome.animation_evaluated_count), 'editor.chrome missing animation_evaluated_count');
  assert(Number.isFinite(chrome.animation_tick_ms), 'editor.chrome missing animation_tick_ms');
  return chrome;
}

function Demo(chrome) {
  const demos = chrome.widgets.filter(widget => widget.name === 'UIAnimationDemo');
  assert.equal(demos.length, 1, 'Expected exactly one demo Widget');
  return demos[0];
}

function Targets(chrome) {
  const demo = Demo(chrome);
  assert.equal(demo.rect?.length, 4, 'Missing demo bounds');
  assert(demo.rect.every(Number.isFinite), 'Non-finite demo bounds');
  const [demo_x, demo_y, demo_width, demo_height] = demo.rect;
  assert(demo_width > 0 && demo_height > 0, 'Demo bounds must have positive dimensions');
  return target_names.map(name => {
    const matches = demo.elements.filter(element => element.name === name);
    assert.equal(matches.length, 1, `Missing or duplicate target: ${name}`);
    const target = matches[0];
    assert.equal(target.presented_transform?.length, 5, `Missing transform: ${name}`);
    assert(target.presented_transform.every(Number.isFinite), `Non-finite transform: ${name}`);
    assert.equal(target.rect?.length, 4, `Missing arranged rect: ${name}`);
    assert(target.rect.every(Number.isFinite), `Non-finite transformed bounds: ${name}`);
    const [x, y, width, height] = target.rect;
    assert(width > 0 && height > 0, `Target has empty bounds: ${name}`);
    assert(x >= demo_x - 1 && y >= demo_y - 1 && x + width <= demo_x + demo_width + 1 && y + height <= demo_y + demo_height + 1,
      `${name} bounds ${JSON.stringify(target.rect)} escape demo ${JSON.stringify(demo.rect)}`);
    return target;
  });
}

function Near(actual, expected, label, tolerance = 0.0001) {
  assert(Math.abs(actual - expected) <= tolerance, `${label}: expected ${expected}, got ${actual}`);
}

function AssertEndpoints(forward, neutral, middle) {
  const endpoints = Targets(forward), bases = Targets(neutral), intermediates = Targets(middle);
  const expected = [[80, 0, 1, 1, 0], [0, 0, 1.4, 1.3, 0], [0, 0, 1, 1, 25 * Math.PI / 180]];
  for (let index = 0; index < endpoints.length; ++index) {
    const end = endpoints[index].presented_transform, base = bases[index].presented_transform;
    const mid = intermediates[index].presented_transform;
    for (let axis = 0; axis < 5; ++axis) {
      const wanted = axis === 2 || axis === 3 ? base[axis] * expected[index][axis] : base[axis] + expected[index][axis];
      Near(end[axis], wanted, `${target_names[index]} endpoint[${axis}]`);
    }
    const axis = index === 0 ? 0 : index === 1 ? 2 : 4;
    assert(mid[axis] > Math.min(base[axis], end[axis]) && mid[axis] < Math.max(base[axis], end[axis]),
      `${target_names[index]} reverse must be observed between endpoints`);
  }
  assert.equal(forward.animation_active_count, 0, 'Forward animations did not finish');
  assert.equal(neutral.animation_active_count, 0, 'Reverse animations did not finish');
  assert.equal(middle.animation_active_count, 3, 'Reverse midpoint must retain three active animations');
}

async function Capture(name) {
  const directory = path.join(output, 'captures', name);
  fs.mkdirSync(directory, {recursive: true});
  const started = await Rpc('render.capture_window', {output_directory: directory});
  Write(`raw/${name}_capture_start.json`, started);
  const statuses = [];
  const deadline = Date.now() + 60000;
  try {
    while (Date.now() < deadline) {
      const status = await Rpc('render.capture_status');
      statuses.push(status);
      assert.equal(status.session_id, started.session_id, 'Another capture replaced this acceptance capture');
      if (status.state === 'failed' || status.state === 'cancelled') throw Error(`Capture ${name}: ${JSON.stringify(status)}`);
      if (status.state === 'completed') {
        assert.equal(status.completed_frames, 1, 'Expected one completed window frame');
        const files = status.files?.filter(file => file.toLowerCase().endsWith('.png')) ?? [];
        assert.equal(files.length, 1, 'Expected one captured PNG');
        const png = fs.readFileSync(files[0]);
        assert(png.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])), 'Capture is not a PNG');
        assert(png.readUInt32BE(16) > 0 && png.readUInt32BE(20) > 0, 'Capture has invalid dimensions');
        return status;
      }
      await Delay(200);
    }
    throw Error(`Capture timeout: ${name}`);
  } finally { Write(`raw/${name}_capture_status.json`, statuses); }
}

const result = {status: 'FAIL', editor_pid: expected_pid, project, themes: [], errors: [],
  scope: 'Programmatic native Widget animation and PNG transport; visual review and native clicks are not automated here.'};
let original_theme;
let theme_changed = false;
let owns_demo = false;
try {
  await WaitForSession();
  const initial = await Chrome('initial');
  assert(!initial.widgets.some(widget => widget.name === 'UIAnimationDemo'), 'Close the existing animation demo before acceptance');
  assert.equal(initial.animation_active_count, 0, 'Acceptance requires no unrelated active UI animations');
  const existing_capture = await Rpc('render.capture_status');
  Write('raw/initial_capture_status.json', existing_capture);
  assert(!['pending', 'capturing', 'finalizing'].includes(existing_capture.state), 'An existing capture is active');
  original_theme = await Rpc('editor.theme');
  Write('original_theme.json', original_theme);
  assert(typeof original_theme.preset === 'string' && original_theme.preset, 'Theme query must return its preset for restoration');
  for (const theme of ['Light', 'Dark']) {
    theme_changed = true;
    const applied = await Rpc('editor.theme', {preset: theme});
    Write(`raw/${theme}_theme.json`, applied);
    assert.equal(applied.preset, theme, `Failed to apply ${theme}`);
    owns_demo = true;
    await Rpc('editor.ui_animation_demo', {action: 'show'});
    await Delay(2000);
    const forward = await Chrome(`${theme}_forward`);
    Targets(forward);
    const forward_capture = await Capture(`${theme}_forward`);
    await Rpc('editor.ui_animation_demo', {action: 'reverse'});
    await Delay(300);
    const middle = await Chrome(`${theme}_reverse_middle`);
    await Delay(2000);
    const neutral = await Chrome(`${theme}_neutral`);
    AssertEndpoints(forward, neutral, middle);
    const neutral_capture = await Capture(`${theme}_neutral`);
    await Delay(300);
    const idle = await Chrome(`${theme}_idle`);
    assert.equal(idle.animation_active_count, 0);
    assert.equal(idle.animation_evaluated_count, 0, 'Idle frame must not evaluate animations');
    assert.equal(Demo(idle).invalidation_count, Demo(neutral).invalidation_count, 'Completed animations must stop invalidating the demo');
    await Rpc('editor.ui_animation_demo', {action: 'start'});
    await Delay(300);
    const before_remove = await Chrome(`${theme}_before_remove`);
    assert.equal(before_remove.animation_active_count, 3, 'Removal test must occur during animation');
    await Rpc('editor.ui_animation_demo', {action: 'remove'});
    await Delay(200);
    const removed = await Chrome(`${theme}_removed`);
    assert(!Demo(removed).elements.some(element => target_names.includes(element.name)), 'Detached animation targets remain in UI tree');
    assert.equal(removed.animation_active_count, 0, 'Detach left orphan animations');
    await Rpc('editor.ui_animation_demo', {action: 'close'});
    const closed = await Chrome(`${theme}_closed`);
    assert(!closed.widgets.some(widget => widget.name === 'UIAnimationDemo'), 'Demo Widget was not unregistered');
    assert.equal(closed.animation_active_count, 0, 'Closing demo left active animations');
    owns_demo = false;
    result.themes.push({theme, status: 'PASS', forward_capture, neutral_capture,
      checks: ['three exact endpoints', 'reverse midpoint', 'finite transformed bounds inside demo', 'idle stops evaluation/invalidation',
        'detach cancels active targets', 'close unregisters demo']});
  }
} catch (error) {
  result.errors.push(error.stack ?? String(error));
} finally {
  if (owns_demo) {
    try { await Rpc('editor.ui_animation_demo', {action: 'close'}); }
    catch (error) { result.errors.push(`Demo cleanup: ${error.message}`); }
  }
  if (theme_changed && original_theme) {
    try {
      const restore = {preset: original_theme.preset};
      if (original_theme.ui_path) restore.ui_path = original_theme.ui_path;
      if (original_theme.style_path) restore.style_path = original_theme.style_path;
      const restored = await Rpc('editor.theme', restore);
      Write('restored_theme.json', restored);
      assert.equal(restored.preset, original_theme.preset, 'Original theme preset not restored');
      if (original_theme.ui_path) assert.equal(restored.ui_path, original_theme.ui_path, 'Original UI theme path not restored');
      if (original_theme.style_path) assert.equal(restored.style_path, original_theme.style_path, 'Original Editor style path not restored');
      result.restored = true;
    } catch (error) { result.errors.push(`Theme restoration: ${error.stack ?? error}`); }
  }
}
if (result.themes.length === 2 && result.errors.length === 0 && result.restored) result.status = 'PASS';
Write('result.json', result);
console.log(`${result.status}: UI Animation M1 automation; ${path.join(output, 'result.json')}`);
if (result.status !== 'PASS') process.exitCode = 1;
