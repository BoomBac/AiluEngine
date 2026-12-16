// One persistent, read-only RPC observer. The Performance Runner owns the Editor and the global execution lock.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {Rpc, Delay} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, pidText] = process.argv.slice(2);
const expectedPid = Number(pidText);
process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '1500';
const hash = value => crypto.createHash('sha256').update(JSON.stringify(value)).digest('hex');
const read = filename => {
  try { return JSON.parse(fs.readFileSync(path.join(output, filename), 'utf8')); }
  catch (error) {
    if (['ENOENT', 'EACCES', 'EPERM', 'EBUSY'].includes(error.code)) return null;
    throw error;
  }
};
async function Write(filename, value) {
  const destination = path.join(output, filename), temporary = destination + '.writing';
  fs.writeFileSync(temporary, JSON.stringify(value, null, 2));
  const deadline = Date.now() + 5000;
  for (;;) {
    try { fs.renameSync(temporary, destination); return; }
    catch (error) {
      if (!['EACCES', 'EPERM', 'EBUSY'].includes(error.code) || Date.now() >= deadline) throw error;
      await Delay(10);
    }
  }
}
function CheckOwner() {
  const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
  if (session.pid !== expectedPid) throw Error('Owned Editor PID mismatch');
}
async function State() {
  CheckOwner();
  const state = await Rpc('editor.get_state');
  const camera = await Rpc('editor.get_scene_camera');
  if (state.editor_mode !== 'edit' || !Number.isFinite(Number(camera.frame))) throw Error('Editing scene/frame unavailable');
  return {state, frame: Number(camera.frame)};
}
async function Stable() {
  const deadline = Date.now() + 20000;
  let start = null, previous = null, equal = 0;
  while (Date.now() < deadline) {
    const value = await State();
    const key = JSON.stringify(['scene_edit_revision', 'scene_structure_revision', 'entity_count',
      'software_geometry_rebuild_count', 'tlas_rebuild_count'].map(field => value.state[field]));
    if (key !== previous) { start = value.frame; equal = 0; previous = key; }
    else ++equal;
    if (equal >= 2 && value.frame >= start + 3) return value;
    await Delay(25);
  }
  throw Error('Scene did not settle across advancing frames');
}
async function Query() {
  const items = [];
  for (let offset = 0;;) {
    const page = await Rpc('scene.query_entities', {offset, limit: 128});
    items.push(...page.items);
    if (items.length > 128) throw Error('M3 negative fixture requires a bounded scene of at most 128 entities');
    if (!page.has_more) return items;
    if (!page.items.length) throw Error('Invalid entity pagination');
    offset += page.items.length;
  }
}
const environmentPaths = ['_source', '_texture', '_background_texture', '_intensity', '_rotation', '_render_sky', '_enable_ibl'];
let config, targets;
async function Snapshot() {
  const state = await Stable(), queried = await Query(), inspections = [];
  for (const target of targets) {
    const value = await Rpc('scene.inspect_entity', {entity_guid: target.entity_guid, include_components: true,
      include_mesh_data: target.mesh, include_mesh_summary: target.mesh,
      components: [{type: 'Ailu.ECS.EnvironmentComponent', property_paths: environmentPaths}]});
    const environment = value.components.find(item => item.type === 'Ailu.ECS.EnvironmentComponent');
    if (environment && environmentPaths.some(field => !(field in (environment.properties ?? {})))) {
      throw Error('Required Environment property inspection is unavailable');
    }
    inspections.push(value);
  }
  const assets = [];
  for (const asset_path of config.asset_paths) assets.push(await Rpc('asset.inspect', {asset_path}));
  const signature = {
    entities: queried.map(item => ({entity_guid: item.entity_guid, name: item.name,
      component_types: [...item.component_types].sort()})).sort((a, b) => a.entity_guid.localeCompare(b.entity_guid)),
    inspected: inspections.map(value => ({entity_guid: value.entity_guid, name: value.name, visible: value.visible,
      parent_guid: value.parent_guid ?? null, world_transform: value.world_transform,
      environment: value.components.find(item => item.type === 'Ailu.ECS.EnvironmentComponent')?.properties ?? null,
      geometry_sha256: value.mesh_data ? hash({vertices: value.mesh_data.vertices, normals: value.mesh_data.normals,
        tangents: value.mesh_data.tangents, uv0: value.mesh_data.uv0, submeshes: value.mesh_data.submeshes,
        vertex_count: value.mesh_data.vertex_count, triangle_count: value.mesh_data.triangle_count}) : null,
      material_slots: value.mesh_data?.material_slots ?? null})),
    assets: assets.map(value => ({asset_guid: value.asset_guid, path: value.path, type: value.type,
      dependencies: value.dependencies, dependency_state: value.dependency_state}))};
  return {state, queried_entities: queried, inspections, assets, signature, signature_sha256: hash(signature),
    mesh_guids: inspections.filter(value => value.mesh_data).map(value => ({entity_guid: value.entity_guid, mesh_guid: value.mesh_data.mesh_guid}))};
}
async function Execute(command) {
  CheckOwner();
  if (command.op === 'initialize') {
    config = command.config;
    const queried = await Query();
    targets = config.targets.map(target => {
      const found = queried.filter(item => item.name === target.name);
      if (found.length !== 1) throw Error('Cannot uniquely resolve baseline source entity: ' + target.name);
      return {entity_guid: found[0].entity_guid, mesh: target.object_type === 'MESH', source_guid: target.guid};
    });
    const roots = queried.filter(item => item.name === '__BlenderLiveLink_' + config.session_guid.slice(0, 8));
    if (roots.length !== 1) throw Error('Missing/ambiguous actual Live Link root');
    targets.push({entity_guid: roots[0].entity_guid, mesh: false});
    if (targets.filter(item => item.mesh).length > 4) throw Error('M3 negative CPU mesh inspection is bounded to four meshes');
    return {...await Snapshot(), targets};
  }
  if (command.op === 'snapshot') return await Snapshot();
  if (command.op === 'wait_name') {
    const deadline = Date.now() + 20000;
    while (Date.now() < deadline) {
      const queried = await Query();
      const found = queried.filter(item => item.name === command.name && (!command.entity_guid || item.entity_guid === command.entity_guid));
      if (found.length === 1) return {entity: found[0], applied_receipt: 'Actual CPU entity name', ...await Stable()};
      await Delay(25);
    }
    throw Error('Actual command effect did not converge: ' + command.name);
  }
  if (command.op === 'asset_absent') {
    try { await Rpc('asset.inspect', {asset_path: command.asset_path}); }
    catch (error) {
      let response;
      try { response = JSON.parse(error.message); } catch {}
      if (response?.error?.code === 'asset_not_found') return {asset_path: command.asset_path, actual_error: response.error};
      throw error;
    }
    throw Error('Rejected material unexpectedly exists in the catalog: ' + command.asset_path);
  }
  if (command.op === 'exit') return {exiting: true};
  throw Error('Unknown observer command: ' + command.op);
}
let lastToken;
await Write('observer_ready.json', {status: 'PASS', editor_pid: expectedPid, observer_pid: process.pid});
for (;;) {
  const command = read('observer_command.json');
  if (!command || command.token === lastToken) { await Delay(10); continue; }
  lastToken = command.token;
  let response = {token: command.token, run_id: command.run_id, status: 'INCOMPLETE'};
  try { response = {...response, status: 'PASS', actual: await Execute(command)}; }
  catch (error) { response = {...response, status: 'FAIL', error: String(error), stack: error.stack}; }
  await Write('observer_ack_' + command.token + '.json', response);
  if (command.op === 'exit') break;
}
