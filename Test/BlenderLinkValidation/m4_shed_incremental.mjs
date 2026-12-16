// Read-only single-entity observer; the existing Performance Runner owns every process and the Blender peer.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import zlib from 'node:zlib';
import {Rpc, Delay} from '../TaaEditorAcceptanceClient.mjs';

const [project, output, pidText] = process.argv.slice(2);
const expectedPid = Number(pidText);
const deadline = Date.now() + 300000;
process.env.AILU_ACCEPTANCE_RPC_TIMEOUT_MS = '3000';
const report = {schema_version: 1, status: 'INCOMPLETE', steps: [],
  limits: ['One exact-name entity resolution at setup; all later reads inspect only that entity.',
    'Independent source matrix/mesh/factors and actual durable material/texture/source bytes; no GPU completion or pixel acceptance.',
    'Final topology comparison preserves triangle winding and submesh grouping while allowing native BVH triangle permutation.']};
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
  const end = Math.min(deadline, Date.now() + 5000);
  for (;;) {
    try { fs.renameSync(temporary, destination); return; }
    catch (error) {
      if (!['EACCES', 'EPERM', 'EBUSY'].includes(error.code) || Date.now() >= end) throw error;
      await Delay(10);
    }
  }
}
async function Wait(name, predicate) {
  while (Date.now() < deadline) {
    const value = Read(name);
    if (value && predicate(value)) return value;
    await Delay(20);
  }
  throw Error('Controlled incremental observer timeout: ' + name);
}
function Near(actual, expected, tolerance = 1e-4) {
  if (Array.isArray(expected)) return Array.isArray(actual) && actual.length === expected.length &&
    expected.every((value, index) => Near(actual[index], value, tolerance));
  if (typeof expected === 'number') return typeof actual === 'number' && Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance;
  if (expected && typeof expected === 'object') return !!actual && typeof actual === 'object' &&
    Object.keys(actual).length === Object.keys(expected).length &&
    Object.entries(expected).every(([key, value]) => Near(actual[key], value, tolerance));
  return actual === expected;
}
function Topology(submeshes) {
  return submeshes.map(indices => {
    if (indices.length % 3) throw Error('Actual/source triangle index stream is incomplete');
    const triangles = [];
    for (let index = 0; index < indices.length; index += 3) triangles.push(indices.slice(index, index + 3));
    return triangles.sort((left, right) => left[0] - right[0] || left[1] - right[1] || left[2] - right[2]);
  });
}
function Shape(value) {
  const mesh = value.mesh_data;
  return {vertex_count: mesh.vertex_count, triangle_count: mesh.triangle_count, vertices: mesh.vertices, normals: mesh.normals,
    tangents: mesh.tangents, uv0: mesh.uv0, submeshes: Topology(mesh.submeshes)};
}
async function Owner() {
  const session = JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8'));
  const state = await Rpc('editor.get_state');
  if (session.pid !== expectedPid || state.editor_mode !== 'edit' ||
      path.resolve(state.project_path).toLowerCase() !== path.resolve(project).toLowerCase()) throw Error('Editor PID/project ownership mismatch');
}
function Contained(file) {
  const root = fs.realpathSync(path.join(project, 'Assets'));
  const actual = fs.realpathSync(file);
  const relative = path.relative(root, actual);
  if (!relative || path.isAbsolute(relative) || relative === '..' || relative.startsWith('..' + path.sep)) throw Error('Source escaped owned project assets');
  return actual;
}
function PngRgba(bytes) {
  if (!bytes.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]))) throw Error('Expected controlled PNG source');
  let width, height, channels, colorType;
  const blocks = [];
  for (let offset = 8; offset < bytes.length;) {
    const length = bytes.readUInt32BE(offset), kind = bytes.toString('ascii', offset + 4, offset + 8);
    if (offset + length + 12 > bytes.length) throw Error('Truncated source PNG chunk');
    if (kind === 'IHDR') {
      width = bytes.readUInt32BE(offset + 8); height = bytes.readUInt32BE(offset + 12);
      colorType = bytes[offset + 17]; channels = colorType === 6 ? 4 : colorType === 2 ? 3 : 0;
      if (!width || !height || width > 64 || height > 64 || bytes[offset + 16] !== 8 || !channels ||
          bytes[offset + 18] || bytes[offset + 19] || bytes[offset + 20]) throw Error('Controlled PNG must be bounded non-interlaced RGB/RGBA8');
    }
    if (kind === 'IDAT') blocks.push(bytes.subarray(offset + 8, offset + 8 + length));
    offset += length + 12;
  }
  const raw = zlib.inflateSync(Buffer.concat(blocks)), stride = width * channels;
  if (raw.length !== (stride + 1) * height) throw Error('Controlled PNG scanline bytes mismatch');
  const rgba = Buffer.alloc(width * height * 4);
  let previous = Buffer.alloc(stride), cursor = 0;
  for (let rowIndex = 0; rowIndex < height; ++rowIndex) {
    const filter = raw[cursor++], row = Buffer.alloc(stride);
    if (filter > 4) throw Error('Unsupported PNG filter');
    for (let index = 0; index < stride; ++index) {
      const left = index >= channels ? row[index - channels] : 0, up = previous[index];
      const upperLeft = index >= channels ? previous[index - channels] : 0;
      const predictor = left + up - upperLeft;
      const a = Math.abs(predictor - left), b = Math.abs(predictor - up), c = Math.abs(predictor - upperLeft);
      const paeth = a <= b && a <= c ? left : b <= c ? up : upperLeft;
      const base = filter === 0 ? 0 : filter === 1 ? left : filter === 2 ? up : filter === 3 ? Math.floor((left + up) / 2) : paeth;
      row[index] = (raw[cursor++] + base) & 255;
    }
    for (let column = 0; column < width; ++column) {
      const input = column * channels, output = (rowIndex * width + column) * 4;
      row.copy(rgba, output, input, input + 3);
      rgba[output + 3] = channels === 4 ? row[input + 3] : 255;
    }
    previous = row;
  }
  return {width, height, color_type: colorType, rgba, rgba_sha256: crypto.createHash('sha256').update(rgba).digest('hex')};
}
const texturePaths = new Map();
let entityGuid, baseline, setup, lastIndex = -1, failed = false;
async function Inspect(expected, final, beforeRevision = null) {
  await Owner();
  const actual = await Rpc('scene.inspect_entity', {entity_guid: entityGuid, include_components: false,
    include_mesh_summary: true, include_mesh_data: true});
  const mesh = actual.mesh_data;
  if (!mesh || actual.name !== setup.name || !Near(actual.world_matrix, expected.world_matrix, expected.tolerance) ||
      mesh.vertex_count !== expected.vertex_count || mesh.triangle_count !== expected.triangle_count ||
      !Near(mesh.vertices, expected.vertices, expected.tolerance) ||
      !Near(Topology(mesh.submeshes), Topology(expected.submeshes), 0)) throw Error('Actual matrix/mesh differs from independent evaluated source');
  const evidence = {entity: actual};
  if (expected.material_source_guid) {
    const slots = mesh.material_slots;
    if (!slots.length || slots.some(slot => slot.is_fallback || slot.source_guid !== expected.material_source_guid ||
        !Near(slot.base_color, expected.base_color) || !Near(slot.roughness, expected.roughness) || !Near(slot.metallic, expected.metallic))) {
      throw Error('Actual controlled material identity/factors differ from the source node graph');
    }
    const base = path.join(project, 'Assets/BlenderLiveLink', setup.session_guid);
    const materialFile = Contained(path.join(base, 'Materials', expected.material_source_guid + '.alasset'));
    const material = JSON.parse(fs.readFileSync(materialFile, 'utf8'));
    if (material._header?._guid !== slots[0].asset_guid) throw Error('Bound material does not resolve to its actual durable document');
    let publishedRevision;
    if (beforeRevision !== null) {
      const inspected = await Rpc('asset.inspect', {asset_path: 'project://BlenderLiveLink/' + setup.session_guid +
        '/Materials/' + expected.material_source_guid + '.alasset'});
      publishedRevision = Number(inspected.published_revision);
      if (!(publishedRevision > beforeRevision)) throw Error('Actual material publication has not advanced beyond the pre-trigger state');
    }
    const textureGuid = material._texture_properties?.find(item => item._name === '_AlbedoTex')?._texture_guid;
    if (!texturePaths.has(textureGuid)) {
      const index = JSON.parse(fs.readFileSync(path.join(project, 'Library/AssetDatabase.json'), 'utf8'));
      for (const item of index.assets) texturePaths.set(item.guid, item.path);
    }
    const textureUri = texturePaths.get(textureGuid);
    if (!textureUri?.startsWith('project://BlenderLiveLink/' + setup.session_guid + '/Textures/')) throw Error('Actual texture URI missing from its source scope');
    const textureFile = Contained(path.join(project, 'Assets', textureUri.slice('project://'.length)));
    const texture = JSON.parse(fs.readFileSync(textureFile, 'utf8'));
    if (!textureGuid || texture._header?._guid !== textureGuid) throw Error('Actual material-to-texture GUID chain differs');
    const stored = texture._file;
    const source = Contained(stored.startsWith('project://') ? path.join(project, 'Assets', stored.slice('project://'.length))
      : path.resolve(path.dirname(textureFile), stored));
    const bytes = fs.readFileSync(source);
    const pixels = PngRgba(bytes);
    if (pixels.width !== expected.texture.width || pixels.height !== expected.texture.height) {
      throw Error('Actual source PNG dimensions differ from the controlled node image');
    }
    const expectedPixel = expected.texture.first_pixel.map(value => Math.round(value * 255));
    if (!pixels.rgba.every((value, index) => value === expectedPixel[index % 4])) throw Error('Actual PNG pixels differ from the controlled uniform source image');
    const sha256 = crypto.createHash('sha256').update(bytes).digest('hex');
    if (sha256 !== expected.texture.exported_sha256) throw Error('Actual durable texture source bytes differ from the exported source image');
    evidence.texture = {material_file: materialFile, material_guid: material._header._guid, texture_file: textureFile,
      texture_guid: textureGuid, texture_uri: textureUri, source_file: source, source_sha256: sha256,
      source_rgba_sha256: pixels.rgba_sha256, source_png_color_type: pixels.color_type,
      published_revision: publishedRevision,
      expected_image_float_sha256: expected.texture.image_float_sha256, expected_image_first_pixel: expected.texture.first_pixel};
  }
  if (final && (!Near(Shape(actual), Shape(baseline)) || !Near(actual.mesh_data.material_slots, baseline.mesh_data.material_slots))) {
    throw Error('Restored actual original shape/material bindings differ from the initial baseline');
  }
  return evidence;
}
async function Converge(expected, final = false, beforeRevision = null) {
  const end = Math.min(deadline, Date.now() + 45000);
  let error;
  while (Date.now() < end) {
    try { return await Inspect(expected, final, beforeRevision); }
    catch (failure) { error = String(failure); }
    await Delay(30);
  }
  throw Error('Actual controlled incremental state did not converge: ' + error);
}
try {
  await Owner();
  await Write('m4_shed_incremental_observer_ready.json', {status: 'PASS', editor_pid: expectedPid, observer_pid: process.pid});
  setup = await Wait('m4_shed_incremental_setup.json', value => value.schema_version === 1);
  if (!/^[0-9a-f-]{36}$/.test(setup.run_id) || !/^[0-9a-f-]{36}$/.test(setup.session_guid)) throw Error('Invalid source setup identity');
  const found = await Rpc('scene.query_entities', {name: setup.name, name_match: 'exact', offset: 0, limit: 8});
  if (found.items.length !== 1 || found.has_more) throw Error('Expected one exact-name ordinary source entity');
  entityGuid = found.items[0].entity_guid;
  const initial = await Converge(setup.expected);
  baseline = initial.entity;
  report.setup = {source: setup, editor_pid: expectedPid, observer_pid: process.pid, baseline};
  await Write('m4_shed_incremental_setup_ack.json', {status: 'PASS', run_id: setup.run_id, token: 'setup', entity_guid: entityGuid});
  for (;;) {
    const prepare = await Wait('m4_shed_incremental_prepare.json', value => value.run_id === setup.run_id && value.index > lastIndex);
    if (!/^[a-z_]{1,64}$/.test(prepare.token)) throw Error('Invalid step token');
    lastIndex = prepare.index;
    let beforeRevision = null;
    if (prepare.requires_material_publication) {
      const uri = 'project://BlenderLiveLink/' + setup.session_guid + '/Materials/' + prepare.material_source_guid + '.alasset';
      const file = path.join(project, 'Assets', uri.slice('project://'.length));
      beforeRevision = fs.existsSync(file) ? Number((await Rpc('asset.inspect', {asset_path: uri})).published_revision) : 0;
      if (!Number.isFinite(beforeRevision)) throw Error('Pre-trigger material publication revision unavailable');
    }
    await Write('m4_shed_incremental_ready_' + prepare.token + '.json', {status: 'PASS', run_id: setup.run_id, token: prepare.token});
    const command = await Wait('m4_shed_incremental_command.json', value => value.run_id === setup.run_id &&
      value.index === prepare.index && value.token === prepare.token);
    const step = {index: command.index, token: command.token, status: 'INCOMPLETE', expected: command.expected};
    report.steps.push(step);
    try {
      if (command.abort) throw Error('Sender aborted pending step: ' + command.error);
      if (['transform_changed', 'transform_restored', 'vertex_changed', 'vertex_restored'].includes(command.token)) {
        const baseline_step = report.steps.find(item => item.token === 'temporary_setup' && item.status === 'PASS');
        if (!baseline_step?.expected) throw Error('Independent temporary source baseline is unavailable');
        const transform = command.token.startsWith('transform_');
        const source_before = transform ? baseline_step.expected.world_matrix : {
          vertex_count: baseline_step.expected.vertex_count, triangle_count: baseline_step.expected.triangle_count,
          vertices: baseline_step.expected.vertices, submeshes: Topology(baseline_step.expected.submeshes)};
        const source_after = transform ? command.expected.world_matrix : {
          vertex_count: command.expected.vertex_count, triangle_count: command.expected.triangle_count,
          vertices: command.expected.vertices, submeshes: Topology(command.expected.submeshes)};
        const same_source_state = Near(source_after, source_before, command.expected.tolerance);
        const requires_change = command.token.endsWith('_changed');
        step.source_expected_delta_oracle = {baseline_token: 'temporary_setup', field: transform ? 'world_matrix' : 'geometry',
          requires_change, same_source_state, tolerance: command.expected.tolerance, pass: same_source_state !== requires_change};
        if (!step.source_expected_delta_oracle.pass) throw Error('Independent source edit did not change or restore the baseline: ' + command.token);
      }
      step.actual = await Converge(command.expected, command.final, beforeRevision);
      if (!command.final && command.token === 'pixels_changed') {
        const original = report.steps.find(item => item.token === 'temporary_setup');
        if (step.actual.texture.source_rgba_sha256 === original?.actual?.texture?.source_rgba_sha256 ||
            command.expected.texture.image_float_sha256 === original?.expected?.texture?.image_float_sha256) {
          throw Error('Source pixels and actual durable texture bytes did not both change');
        }
      }
      if (!command.final && command.token === 'pixels_restored') {
        const original = report.steps.find(item => item.token === 'temporary_setup');
        if (step.actual.texture.source_rgba_sha256 !== original?.actual?.texture?.source_rgba_sha256 ||
            command.expected.texture.image_float_sha256 !== original?.expected?.texture?.image_float_sha256) {
          throw Error('Original source pixels and actual durable texture bytes did not both restore');
        }
      }
      step.status = 'PASS';
      await Write('m4_shed_incremental_ack_' + command.token + '.json', {status: 'PASS', run_id: setup.run_id, token: command.token});
    } catch (error) {
      failed = true;
      step.status = 'FAIL'; step.error = String(error);
      await Write('m4_shed_incremental_ack_' + command.token + '.json', {status: 'FAIL', run_id: setup.run_id,
        token: command.token, error: String(error)});
    }
    await Write('m4_shed_incremental.json', report);
    if (command.final) {
      if (command.sender_failed || report.steps.length !== 10) failed = true;
      report.restored_original_actual = step.status === 'PASS';
      break;
    }
  }
  report.status = failed ? 'FAIL' : 'PASS';
} catch (error) {
  report.status = 'FAIL'; report.error = String(error);
  if (setup && !baseline) await Write('m4_shed_incremental_setup_ack.json', {status: 'FAIL', run_id: setup.run_id,
    token: 'setup', error: String(error)});
} finally {
  await Write('m4_shed_incremental.json', report);
}
process.exitCode = report.status === 'PASS' ? 0 : 1;
