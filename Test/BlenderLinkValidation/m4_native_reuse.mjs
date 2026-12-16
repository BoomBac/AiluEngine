// RPC observer only. The existing Performance Runner owns the Editor, peer and machine lock.
import fs from 'node:fs';
import path from 'node:path';
import {Rpc, Delay} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, pidText] = process.argv.slice(2);
const expectedPid = Number(pidText);
process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '2000';
function Read(name) {
  try { return JSON.parse(fs.readFileSync(path.join(output, name), 'utf8')); }
  catch (error) {
    if (['ENOENT', 'EACCES', 'EPERM', 'EBUSY'].includes(error.code)) return null;
    throw error;
  }
}
async function Write(name, value) {
  const destination = path.join(output, name), temporary = destination + '.writing';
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
  if (session.pid !== expectedPid) throw Error('M4 observer Editor PID mismatch');
}
async function Snapshot() {
  CheckOwner();
  const queried = [];
  for (let offset = 0;;) {
    const page = await Rpc('scene.query_entities', {offset, limit: 256});
    queried.push(...page.items);
    if (!page.has_more) break;
    if (!page.items.length || queried.length > 4096) throw Error('Invalid bounded fixture pagination');
    offset += page.items.length;
  }
  const meshes = queried.filter(item => item.component_types.some(type => type.includes('StaticMeshComponent')));
  const max_meshes = process.env.AILU_BLENDER_M4_ENTITY_LIFECYCLE === '1' ? 7 : 4;
  if (meshes.length > max_meshes) throw Error('M4 lifecycle fixture mesh bound exceeded: ' + max_meshes);
  const inspections = [];
  for (const mesh of meshes) inspections.push(await Rpc('scene.inspect_entity', {
    entity_guid: mesh.entity_guid, include_components: false, include_mesh_summary: true, include_mesh_data: true}));
  const index = JSON.parse(fs.readFileSync(path.join(project, 'Library/AssetDatabase.json'), 'utf8'));
  return {state: await Rpc('editor.get_state'), queried_entities: queried, inspections, index};
}
async function Residency(guids, trim) {
  if (process.env.AILU_BLENDER_M4_ENTITY_LIFECYCLE !== '1') throw Error('Residency operations require the explicit entity lifecycle case');
  if (!Array.isArray(guids) || !guids.length || guids.length > 16 || guids.some(guid => !/^[0-9a-f-]{36}$/.test(guid))) {
    throw Error('Invalid bounded asset identity list');
  }
  const trim_result = trim ? await Rpc('asset.residency.trim') : null;
  const assets = [];
  for (const guid of guids) assets.push(await Rpc('asset.inspect', {asset_guid: guid}));
  return {assets, stats: await Rpc('asset.residency.stats'), trim_result,
    evidence: 'Actual owner-thread Registry residency/pin diagnostics; no automation asset.load or explicit_keep pin.'};
}
let lastToken;
await Write('observer_ready.json', {status: 'PASS', editor_pid: expectedPid, observer_pid: process.pid});
for (;;) {
  const command = Read('observer_command.json');
  if (!command || command.token === lastToken) { await Delay(15); continue; }
  lastToken = command.token;
  let response = {token: command.token, status: 'INCOMPLETE'};
  try {
    CheckOwner();
    if (!['snapshot', 'exit', 'residency', 'trim_residency'].includes(command.op)) throw Error('Unsupported M4 observer command');
    const actual = command.op === 'exit' ? {exiting: true} : command.op === 'snapshot' ? await Snapshot() :
      await Residency(command.asset_guids, command.op === 'trim_residency');
    response = {...response, status: 'PASS', actual};
  } catch (error) { response = {...response, status: 'FAIL', error: String(error), stack: error.stack}; }
  await Write('observer_ack_' + command.token + '.json', response);
  if (command.op === 'exit') break;
}
