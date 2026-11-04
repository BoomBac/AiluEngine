// Programmatic Editor RPC/readback only. No image transport, pixel analysis or native input acceptance.
// node Test/UIAnimationM3Validation.mjs PROJECT F:/AiluEngine/TestArtifacts/<fresh-run> EXPECTED_PID
import assert from 'node:assert/strict';
import fs from 'node:fs';
import net from 'node:net';
import path from 'node:path';

const [project_path, output_path, expected_pid_text] = process.argv.slice(2);
if (!project_path || !output_path || !expected_pid_text)
  throw Error('Usage: node Test/UIAnimationM3Validation.mjs PROJECT OUTPUT EXPECTED_PID');
const project = path.resolve(project_path);
const output = path.resolve(output_path);
const expected_pid = Number(expected_pid_text);
assert(Number.isSafeInteger(expected_pid) && expected_pid > 0, 'EXPECTED_PID must be a positive integer');
assert(/^f:\\ailuengine\\testartifacts\\.+/i.test(output), 'OUTPUT must be under F:/AiluEngine/TestArtifacts/');
assert(!fs.existsSync(output) || fs.readdirSync(output).length === 0, 'Use a fresh, empty output directory');
fs.mkdirSync(path.join(output, 'raw'), {recursive: true});
const session_path = path.join(project, '.ailu/editor_session.json');
const methods = new Set(['editor.theme', 'editor.chrome', 'editor.ui_animation_demo']);
const target_names = ['UIAnimationDemoMove', 'UIAnimationDemoScale', 'UIAnimationDemoRotate'];
const Delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const Write = (name, value) => fs.writeFileSync(path.join(output, name), JSON.stringify(value, null, 2));
const run_deadline = Date.now() + 180000;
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

async function AttemptRpc(method, arguments_, deadline) {
  assert(methods.has(method), `RPC outside functional validation allowlist: ${method}`);
  assert(Date.now() < deadline, `RPC deadline elapsed: ${method}`);
  const session = JSON.parse(fs.readFileSync(session_path, 'utf8'));
  assert.equal(session.pid, expected_pid, 'Editor session PID changed during validation');
  assert.equal(session.session_id, session_id, 'Editor automation session changed during validation');
  const id = ++request_id;
  return await new Promise((resolve, reject) => {
    const pipe = net.createConnection('\\\\.\\pipe\\' + session_id);
    let buffer = Buffer.alloc(0);
    let settled = false;
    let connected = false;
    let sent = false;
    const Finish = (error, response) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      pipe.destroy();
      fs.appendFileSync(path.join(output, 'raw', 'rpc.jsonl'), JSON.stringify({
        request_id: id, method, arguments: arguments_, sent, response, error: error?.message, time: new Date().toISOString()
      }) + '\n');
      if (error) reject(error); else resolve(response.data);
    };
    const timer = setTimeout(() => Finish(Error(`RPC timeout: ${method}; sent=${sent}`)), Math.min(10000, deadline - Date.now()));
    pipe.once('error', error => {
      error.retry_connection = !connected && !sent && ['EBUSY', 'ENOENT', 'ECONNREFUSED'].includes(error.code);
      Finish(error);
    });
    pipe.once('close', () => Finish(Error(`Pipe closed before response: ${method}; sent=${sent}`)));
    pipe.once('connect', () => {
      connected = true;
      // Theme uses the existing external-effect permission. The three-method allowlist excludes all other operations.
      const body = Buffer.from(JSON.stringify({request_id: id, method, arguments: arguments_,
        context: {caller: 'UI Animation M3 functional validation', allow_write: true, allow_destructive: true, interactive: false}}));
      const header = Buffer.alloc(4);
      header.writeUInt32LE(body.length);
      sent = true;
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

function Rpc(method, arguments_ = {}, deadline = Math.min(run_deadline, Date.now() + 15000)) {
  const pending = rpc_queue.then(async () => {
    for (let attempt = 0; ; ++attempt) {
      try { return await AttemptRpc(method, arguments_, deadline); }
      catch (error) {
        // Never replay a connected/sent request, including one whose mutation may have succeeded before timeout.
        if (!error.retry_connection || attempt === 19 || Date.now() + 100 >= deadline) throw error;
        await Delay(100);
      }
    }
  });
  rpc_queue = pending.catch(() => {});
  return pending;
}

async function Chrome(name, deadline) {
  const chrome = await Rpc('editor.chrome', {}, deadline);
  Write(`raw/${name}_chrome.json`, chrome);
  assert(Array.isArray(chrome.widgets), 'editor.chrome missing widgets');
  assert(Number.isInteger(chrome.animation_active_count) && chrome.animation_active_count >= 0,
    'editor.chrome missing animation_active_count');
  return chrome;
}

function FindDemo(chrome, visual = false) {
  const name = visual ? 'UIVisualAnimationDemo' : 'UIAnimationDemo';
  const demos = chrome.widgets.filter(widget => widget.name === name);
  assert(demos.length <= 1, `Duplicate ${name}`);
  return demos[0];
}

async function Poll(name, ready, deadline = Math.min(run_deadline, Date.now() + 15000)) {
  let sample = 0;
  while (Date.now() < deadline) {
    const chrome = await Chrome(`${name}_${sample++}`, deadline);
    if (ready(chrome)) return chrome;
    await Delay(Math.min(150, Math.max(0, deadline - Date.now())));
  }
  throw Error(`Readback did not reach ${name} within 15 seconds`);
}

function Action(action, deadline) { return Rpc('editor.ui_animation_demo', {action}, deadline); }
function PollIdle(name, visual = false) {
  return Poll(name, chrome => chrome.animation_active_count === 0 && Boolean(FindDemo(chrome, visual)));
}
function Element(widget, name) {
  assert(Array.isArray(widget?.elements), 'Demo missing elements');
  const matches = widget.elements.filter(element => element.name === name);
  assert.equal(matches.length, 1, `Missing or duplicate demo element ${name}`);
  return matches[0];
}
function Near(actual, expected, label) {
  assert(Number.isFinite(actual) && Math.abs(actual - expected) < 0.0001, `${label}: expected ${expected}, got ${actual}`);
}
function VisualColors(widget) {
  const element = Element(widget, 'UIVisualAnimationPlain');
  const colors = ['background', 'content', 'border'].flatMap(channel => {
    assert.equal(element[channel]?.length, 4, `Missing visual ${channel}`);
    assert(element[channel].every(Number.isFinite), `Non-finite visual ${channel}`);
    return element[channel];
  });
  return {element, colors};
}

const result = {status: 'FAIL', editor_pid: expected_pid, project, themes: [], errors: [], cleanup: [],
  scope: 'Programmatic real Editor demo actions and runtime readback only; no pixels, images or native-input acceptance.'};
let original_theme;
let theme_changed = false;
let owns_demo = false;
let owns_visual_demo = false;
try {
  await WaitForSession();
  const initial = await Chrome('initial');
  assert(!FindDemo(initial) && !FindDemo(initial, true), 'Close existing animation demos before validation');
  assert.equal(initial.animation_active_count, 0, 'Validation requires no unrelated active UI animations');
  original_theme = await Rpc('editor.theme');
  Write('original_theme.json', original_theme);
  assert(typeof original_theme.preset === 'string' && original_theme.preset, 'Theme query must expose its preset for restoration');
  for (const theme of ['Light', 'Dark']) {
    theme_changed = true;
    const applied = await Rpc('editor.theme', {preset: theme});
    Write(`raw/${theme}_theme.json`, applied);
    assert.equal(applied.preset, theme, `Failed to apply ${theme}`);
    owns_demo = true;
    await Action('popup_show');
    const opened = await PollIdle(`${theme}_popup_open`);
    const opened_widget = FindDemo(opened);
    for (const name of target_names) Element(opened_widget, name);
    await Action('fade');
    const faded = await PollIdle(`${theme}_fade_complete`);
    assert(FindDemo(faded).invalidation_count > opened_widget.invalidation_count, 'Fade did not invalidate the real demo');
    await Action('reverse');
    const reversed = await PollIdle(`${theme}_reverse_complete`);
    for (const name of target_names) {
      const target = Element(FindDemo(reversed), name);
      assert.equal(target.presented_transform?.length, 5, `${name} missing presented transform`);
      [0, 0, 1, 1, 0].forEach((expected, index) => Near(target.presented_transform[index], expected, `${name}[${index}]`));
    }
    await Delay(250);
    const idle_a = await Chrome(`${theme}_idle_a`);
    await Delay(250);
    const idle_b = await Chrome(`${theme}_idle_b`);
    for (const chrome of [idle_a, idle_b]) {
      assert.equal(chrome.animation_active_count, 0, 'Idle retained active animation instances');
      const widget = FindDemo(chrome);
      assert(widget, 'Demo vanished while idle');
      assert.equal(widget.texture_cache_status, 'Geometry', 'Popup must retain its Geometry fallback');
      assert(Number.isSafeInteger(widget.invalidation_count), 'Missing widget invalidation_count');
    }
    assert.equal(FindDemo(idle_a).invalidation_count, FindDemo(idle_b).invalidation_count, 'Idle demo keeps invalidating');
    for (let request = 0; request < 3; ++request) await Action('popup_close');
    const closed = await Poll(`${theme}_popup_closed`, chrome => !FindDemo(chrome) && chrome.animation_active_count === 0);
    owns_demo = false;
    owns_visual_demo = true;
    await Action('visual_show');
    await PollIdle(`${theme}_visual_open`, true);
    await Action('visual_normal');
    const normal = await PollIdle(`${theme}_visual_normal`, true);
    const normal_colors = VisualColors(FindDemo(normal, true)).colors;
    await Action('visual_hover');
    const hovered = await PollIdle(`${theme}_visual_hover`, true);
    const hover_visual = VisualColors(FindDemo(hovered, true));
    assert.equal(hover_visual.element.hovered, true, 'visual_hover did not set actual hovered state');
    assert.equal(hover_visual.element.pressed, false, 'visual_hover unexpectedly retained pressed state');
    assert(hover_visual.colors.some((value, index) => Math.abs(value - normal_colors[index]) > 0.00001),
      'Theme transition final presented colors did not change');
    await Action('visual_close');
    await Poll(`${theme}_visual_closed`, chrome => !FindDemo(chrome, true) && chrome.animation_active_count === 0);
    owns_visual_demo = false;
    result.themes.push({theme, status: 'PASS', popup_open: true, fade_action_idle: true, reverse_endpoints: true,
      idle_invalidation_count: FindDemo(idle_b).invalidation_count, popup_cache_status: 'Geometry',
      repeated_close_absent: !FindDemo(closed), visual_hover_final_color_changed: true,
      boundary: 'Widget Update sleep verified by runtime smoke; Editor chrome verifies stable invalidation/cache only',
      fade_readback_limit: 'Transform-demo opacity is not exposed by editor.chrome; action, invalidation and completion are checked.'});
  }
  result.status = 'PASS';
} catch (error) {
  result.errors.push(error.stack ?? String(error));
} finally {
  // New cleanup requests are intentional; failed/sent mutations are never retried by Rpc.
  const cleanup_deadline = Date.now() + 30000;
  for (const [owned, action] of [[owns_visual_demo, 'visual_close'], [owns_demo, 'popup_close']]) {
    if (!owned || !session_id) continue;
    try {
      await Action(action, cleanup_deadline);
      await Poll(`cleanup_${action}`, chrome => !FindDemo(chrome, action === 'visual_close'),
        Math.min(cleanup_deadline, Date.now() + 15000));
      result.cleanup.push({action, status: 'PASS'});
    } catch (error) { result.errors.push(`Cleanup ${action}: ${error.message}`); }
  }
  if (theme_changed && original_theme && session_id) {
    try {
      const restore = {preset: original_theme.preset};
      if (original_theme.ui_path) restore.ui_path = original_theme.ui_path;
      if (original_theme.style_path) restore.style_path = original_theme.style_path;
      const restored = await Rpc('editor.theme', restore, cleanup_deadline);
      Write('restored_theme.json', restored);
      assert.equal(restored.preset, original_theme.preset, 'Original theme restoration failed');
      result.cleanup.push({action: 'restore_theme', ...restore, status: 'PASS'});
    } catch (error) { result.errors.push(`Cleanup theme: ${error.message}`); }
  }
  if (result.errors.length) result.status = 'FAIL';
  Write('result.json', result);
}
console.log(JSON.stringify(result));
process.exitCode = result.status === 'PASS' ? 0 : 1;
