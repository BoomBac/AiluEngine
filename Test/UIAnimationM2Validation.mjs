// Debug automation acceptance only; captured PNGs still require visual review and native input acceptance.
// node Test/UIAnimationM2Validation.mjs PROJECT F:/AiluEngine/TestArtifacts/<unique-run> EXPECTED_PID
import assert from 'node:assert/strict';
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';

const [project_path, output_path, expected_pid_text] = process.argv.slice(2);
if (!project_path || !output_path || !expected_pid_text)
  throw Error('Usage: node Test/UIAnimationM2Validation.mjs PROJECT OUTPUT EXPECTED_PID');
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
        context: {caller: 'UI Animation M2 acceptance', allow_write: true, allow_destructive: true, interactive: false}}));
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


// Optional one-step probes for native-input acceptance of the separately owned test instance.
const probe = process.argv[5];
if (probe) {
  await WaitForSession();
  if (['visual_show', 'visual_close'].includes(probe)) await Rpc('editor.ui_animation_demo', {action: probe});
  else if (['theme_Light', 'theme_Dark'].includes(probe)) await Rpc('editor.theme', {preset: probe.substring(6)});
  else assert(['inspect', 'capture'].includes(probe), 'Unsupported native probe');
  const chrome = await Rpc('editor.chrome');
  Write('native_chrome.json', chrome);
  Write('native_theme.json', await Rpc('editor.theme'));
  if (probe === 'capture') Write('native_capture.json', await Capture('native'));
  console.log(JSON.stringify({probe, widgets: chrome.widgets.filter(widget => widget.name === 'UIVisualAnimationDemo'),
    animation_active_count: chrome.animation_active_count}));
  process.exit(0);
}

function Demo(chrome) {
  const matches = chrome.widgets.filter(widget => widget.name === 'UIVisualAnimationDemo');
  assert.equal(matches.length, 1);
  return matches[0];
}
function Target(chrome, name = 'UIVisualAnimationPlain') {
  const matches = Demo(chrome).elements.filter(element => element.name === name);
  assert.equal(matches.length, 1, name);
  return matches[0];
}
async function Chrome(name) {
  const value = await Rpc('editor.chrome'); Write(`raw/${name}_chrome.json`, value); return value;
}
function Different(first, second) { return first.some((value, index) => Math.abs(value - second[index]) > 0.0001); }
const result = {status: 'FAIL', editor_pid: expected_pid, project, themes: [], errors: [],
  scope: 'Native Widget programmatic transitions, actual PNG intermediate frames and opacity. Native input is reported separately.'};
let original_theme, owns_demo = false;
try {
  await WaitForSession();
  const initial = await Chrome('initial');
  assert(!initial.widgets.some(widget => widget.name === 'UIVisualAnimationDemo'));
  original_theme = await Rpc('editor.theme'); Write('original_theme.json', original_theme);
  assert(original_theme.preset);
  for (const theme of ['Light', 'Dark']) {
    const applied = await Rpc('editor.theme', {preset: theme}); Write(`raw/${theme}_theme.json`, applied);
    assert.equal(applied.preset, theme);
    owns_demo = true; await Rpc('editor.ui_animation_demo', {action: 'visual_show'});
    await Delay(1500);
    const normal = await Chrome(`${theme}_normal`);
    const normal_capture = await Capture(`${theme}_normal`);
    await Rpc('editor.ui_animation_demo', {action: 'visual_slow'});
    await Rpc('editor.ui_animation_demo', {action: 'visual_hover'});
    await Delay(500);
    const middle = await Chrome(`${theme}_middle`);
    const middle_capture = await Capture(`${theme}_middle`);
    await Delay(4500);
    const hover = await Chrome(`${theme}_hover`);
    const hover_capture = await Capture(`${theme}_hover`);
    const a = Target(normal).background, b = Target(middle).background, c = Target(hover).background;
    assert(Different(a, c), 'Configured Hover must change actual target');
    assert(Different(a, b) && Different(b, c), 'Hover must expose an intermediate presented color');
    for (let axis = 0; axis < 4; ++axis) assert(b[axis] >= Math.min(a[axis], c[axis]) - .0001 && b[axis] <= Math.max(a[axis], c[axis]) + .0001);
    assert.equal(Target(hover).hovered, true);
    assert.equal(Target(hover, 'UIVisualAnimationDisabled').enabled, false);
    const alpha = Target(normal, 'UIVisualAnimationAlpha'); assert.equal(alpha.opacity, .5);
    for (const action of ['visual_pressed', 'visual_hover', 'visual_normal', 'visual_hover', 'visual_pressed', 'visual_focused']) {
      await Rpc('editor.ui_animation_demo', {action}); await Delay(70); await Chrome(`${theme}_${action}_${request_id}`);
    }
    await Delay(4500);
    const focused = await Chrome(`${theme}_focused`);
    assert.equal(Target(focused).focused, true); assert.equal(Target(focused).hovered, false); assert.equal(Target(focused).pressed, false);
    const focused_capture = await Capture(`${theme}_focused`);
    await Rpc('editor.ui_animation_demo', {action: 'visual_fast'});
    await Rpc('editor.ui_animation_demo', {action: 'visual_normal'}); await Delay(500);
    await Rpc('editor.ui_animation_demo', {action: 'visual_fade'}); await Delay(1800);
    const faded = await Chrome(`${theme}_faded`);
    assert.equal(Target(faded).opacity_multiplier, .25);
    const faded_capture = await Capture(`${theme}_faded`);
    const idle_before = await Chrome(`${theme}_idle_before`); await Delay(500);
    const idle_after = await Chrome(`${theme}_idle_after`);
    assert.equal(idle_after.animation_active_count, 0); assert.equal(idle_after.animation_evaluated_count, 0);
    assert.equal(Demo(idle_after).invalidation_count, Demo(idle_before).invalidation_count, 'Idle must stop invalidation');
    await Rpc('editor.ui_animation_demo', {action:'visual_close'}); owns_demo = false;
    result.themes.push({theme, status:'PASS', normal_capture, middle_capture, hover_capture, focused_capture, faded_capture});
  }
} catch (error) { result.errors.push(error.stack ?? String(error)); }
finally {
  if (owns_demo) try { await Rpc('editor.ui_animation_demo', {action:'visual_close'}); } catch(error) { result.errors.push(`close: ${error}`); }
  if (original_theme) try {
    const restore = {preset:original_theme.preset};
    if(original_theme.ui_path) restore.ui_path = original_theme.ui_path;
    if(original_theme.style_path) restore.style_path = original_theme.style_path;
    const restored = await Rpc('editor.theme', restore); Write('restored_theme.json', restored);
    assert.equal(restored.preset,original_theme.preset); result.restored = true;
  } catch(error) { result.errors.push(`restore: ${error}`); }
}
if(result.themes.length === 2 && !result.errors.length && result.restored) result.status = 'PASS';
Write('result.json',result); console.log(`${result.status}: UI Animation M2; ${path.join(output,'result.json')}`);
if(result.status !== 'PASS') process.exitCode = 1;
