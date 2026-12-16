"""Read-only The Shed actor. The host owns Blender/Editor, the lock and the actual Analyze button action."""
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import traceback
from collections import Counter

import bpy


def Main():
    output_text, repo_text, port_text = sys.argv[sys.argv.index('--') + 1:]
    output, repo, port = Path(output_text).resolve(), Path(repo_text).resolve(), int(port_text)
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Actor output must be inside F:/AiluEngine/TestArtifacts')
    output.mkdir(parents=True, exist_ok=True)
    if (output / 'result.json').exists():
        raise FileExistsError('Refusing to replace previous actor evidence')
    sys.path.insert(0, str(repo / 'Tools/Blender'))
    sys.path.insert(0, str(repo / 'Test/BlenderLinkValidation'))
    from ailu_live_link import addon, connection, dirty_tracker, identity, material_bake, material_sync, mesh_sync, object_sync, png_encoder, world_sync
    import shed_bake_audit as audit

    started, deadline = time.monotonic(), time.monotonic() + 600
    link = connection.connection
    report = {'status': 'INCOMPLETE', 'pid': os.getpid(), 'guard_counts': {}, 'sent_types': {}, 'assertions': [],
              'limits': ['No FullSync, scene messages, bake, pixel access/export or source blend save is authorized.',
                         'Source reference is independently collected from bpy; bake labels reuse the actual exporter route as a separate oracle.',
                         'Route labels do not certify general Blender/Engine shader equivalence.',
                         'Fingerprints cover GUIDs, datablock identities, topology counts, slots and source node graphs; no vertex/pixel buffer hashes.']}
    wire = {'objects': [], 'details': [], 'chunks': 0, 'bytes': 0, 'wire_bytes': 0, 'seconds': None, 'begin': None, 'end': None,
            'assertions': [], 'scope': 'Actual accepted send_json metadata; host TCP/Engine model confirms transport delivery.'}
    patches, registered, reference = [], False, None
    before, analyze_started, analyze_finished = None, None, False

    def Write(name, value):
        target = output / name
        temporary = target.with_name(target.name + '.writing')
        temporary.write_text(json.dumps(value, indent=2), encoding='utf-8')
        end = time.monotonic() + 2
        while True:
            try:
                temporary.replace(target)
                return
            except PermissionError:
                if time.monotonic() >= end:
                    raise
                time.sleep(.005)

    def CheckDeadline():
        if time.monotonic() >= deadline:
            raise TimeoutError('Read-only Shed actor exceeded its 600-second total deadline')

    def Progress(phase, **values):
        CheckDeadline()
        Write('progress.json', {'phase': phase, 'elapsed_seconds': time.monotonic() - started, **values})

    def Digest(value):
        return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':')).encode()).hexdigest()

    def Assert(name, passed, **values):
        item = {'name': name, 'passed': bool(passed), **values}
        report['assertions'].append(item)
        return item

    def Fingerprint():
        result = {}
        for collection_name in ('objects', 'meshes', 'materials', 'images', 'scenes', 'collections', 'curves', 'worlds', 'node_groups'):
            rows = []
            for block in sorted(getattr(bpy.data, collection_name), key=audit.Key):
                row = {'key': audit.Key(block), 'pointer': str(block.as_pointer()), 'guid': block.get(identity.OBJECT_GUID_KEY)}
                if collection_name == 'scenes':
                    row['session_guid'] = block.get(identity.SESSION_GUID_KEY)
                if collection_name == 'objects':
                    row.update(type=block.type, data=audit.Key(block.data) if block.data else None,
                               slots=[(slot.link, audit.Key(slot.material) if slot.material else None) for slot in block.material_slots])
                elif collection_name == 'meshes':
                    row.update(vertices=len(block.vertices), edges=len(block.edges), loops=len(block.loops), polygons=len(block.polygons),
                               slots=[audit.Key(material) if material else None for material in block.materials],
                               UV_layers=[(layer.name, layer.active_render) for layer in block.uv_layers])
                elif collection_name == 'curves':
                    row['splines'] = [(spline.type, len(spline.points), len(spline.bezier_points)) for spline in block.splines]
                elif collection_name == 'images':
                    row.update(path=block.filepath, source=block.source, colorspace=block.colorspace_settings.name,
                               alpha_mode=block.alpha_mode)
                tree = block if collection_name == 'node_groups' else getattr(block, 'node_tree', None)
                if tree:
                    row['node_graph_sha256'] = Digest(audit.Graph(tree))
                rows.append(row)
            result[collection_name] = {'count': len(rows), 'sha256': Digest(rows), 'rows': rows}
            CheckDeadline()
        return {'sha256': Digest(result), 'domains': result}

    def Dependencies():
        paths = set()
        for image in bpy.data.images:
            if not image.filepath or image.packed_file or image.source == 'GENERATED':
                continue
            path = bpy.path.abspath(image.filepath, library=image.library)
            if image.source == 'TILED' and ('<UDIM>' in path or '<UVTILE>' in path):
                paths.update(path.replace('<UDIM>', str(tile.number)).replace('<UVTILE>',
                    'u' + str((tile.number - 1001) % 10 + 1) + '_v' + str((tile.number - 1001) // 10 + 1)) for tile in image.tiles)
            else:
                paths.add(path)
        paths.update(bpy.path.abspath(library.filepath) for library in bpy.data.libraries)
        result = []
        for path_text in sorted(paths):
            CheckDeadline()
            path = Path(path_text).resolve()
            exists = path.is_file()
            result.append({'path': str(path), 'exists': exists, 'bytes': path.stat().st_size if exists else None,
                           'sha256': audit.FileHash(path) if exists else None})
        return result

    def MeshInfo(evaluated, graph, component=None):
        owned = component is None
        mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph) if owned else component
        try:
            if mesh is None:
                raise RuntimeError('Independent oracle cannot read evaluated mesh: ' + evaluated.name_full)
            materials = [material.original if material else None for material in mesh.materials]
            for slot_index, slot in enumerate(evaluated.material_slots):
                if slot_index < len(materials) and slot.link == 'OBJECT':
                    materials[slot_index] = slot.material.original if slot.material else None
            return {'mesh_name': mesh.name_full, 'materials': tuple(materials),
                    'has_source_uv': any(layer.active_render for layer in mesh.uv_layers), 'has_faces': bool(mesh.polygons)}
        finally:
            if owned:
                evaluated.to_mesh_clear()

    def SourceTextures(material):
        # Independent connection walk, not production analysis._SourceImages or its source-object collector.
        if not material.use_nodes or not material.node_tree:
            return []
        visited, images = set(), {}

        def Input(socket, groups):
            if socket is not None and socket.is_linked:
                Output(socket.links[0].from_socket, groups)

        def Output(socket, groups):
            key = (socket.as_pointer(), tuple(group.as_pointer() for group in groups))
            if key in visited:
                return
            if len(visited) >= 8192:
                raise ValueError('Independent source-image walk exceeded its bound')
            visited.add(key)
            node = socket.node
            if node.type == 'GROUP' and node.node_tree:
                output = next((item for item in node.node_tree.nodes if item.type == 'GROUP_OUTPUT' and item.is_active_output), None)
                if output:
                    Input(next((item for item in output.inputs if item.identifier == socket.identifier), None), groups + (node,))
                return
            if node.type == 'GROUP_INPUT' and groups:
                Input(next((item for item in groups[-1].inputs if item.identifier == socket.identifier), None), groups[:-1])
                return
            if node.type == 'TEX_IMAGE' and node.image:
                images[node.image.as_pointer()] = node.image
            for value in node.inputs:
                if value.enabled:
                    Input(value, groups)

        output = next((node for node in material.node_tree.nodes if node.type == 'OUTPUT_MATERIAL' and node.is_active_output), None)
        if output:
            for channel in ('Surface', 'Volume', 'Displacement'):
                Input(output.inputs.get(channel), ())
        result = []
        for image in images.values():
            base = {'image_key': audit.Key(image), 'name': image.name_full, 'path': '', 'source': image.source,
                    'colorspace': image.colorspace_settings.name}
            if image.packed_file or image.source == 'GENERATED':
                result.append(base)
                continue
            path = bpy.path.abspath(image.filepath, library=image.library) if image.filepath else ''
            if image.source == 'TILED' and '<UDIM>' in path:
                for tile in image.tiles:
                    result.append(dict(base, name=image.name_full + ' [' + str(tile.number) + ']',
                                       path=path.replace('<UDIM>', str(tile.number))))
            else:
                result.append(dict(base, path=path))
        return result

    def Reference():
        Progress('reference_depsgraph')
        context = bpy.context
        graph = context.evaluated_depsgraph_get()
        instances, converted_self = {}, set()
        for count, instance in enumerate(graph.object_instances, 1):
            if not instance.is_instance or instance.object.type != 'MESH':
                continue
            evaluated, source = instance.object, instance.object.original
            generated = instance.parent is not None and instance.parent.original == source
            if generated and source.type != 'MESH':
                converted_self.add(source.as_pointer())
            # Production has one generated component prototype per original source, selecting its first component.
            key = (source.as_pointer(), generated)
            if key not in instances:
                instances[key] = {'source': source, 'generated': generated, 'direct': False, 'instance_count': 0,
                                  'info': MeshInfo(evaluated, graph, evaluated.data) if generated else None}
            instances[key]['instance_count'] += 1
            if count % 4096 == 0:
                Progress('reference_instance_scan', visited_instances=count, unique_prototypes=len(instances))
        records, direct = [], {}
        for source in context.scene.objects:
            if source.type not in {'MESH', 'CURVE', 'SURFACE', 'FONT', 'META'} or source.as_pointer() in converted_self:
                continue
            row = {'source': source, 'generated': False, 'direct': True, 'instance_count': 0, 'info': None}
            records.append(row)
            direct[source.as_pointer()] = row
        for row in instances.values():
            ordinary = direct.get(row['source'].as_pointer()) if not row['generated'] else None
            if ordinary is None:
                records.append(row)
            else:
                ordinary['instance_count'] += row['instance_count']
        result, textures = [], {}
        static_merge = sum(row['instance_count'] for row in records) >= object_sync.kStaticMergeInstanceThreshold
        excluded_empty_prototypes = 0
        with material_bake.ReadOnlyAnalysisSnapshot(graph, [row['source'] for row in records]):
            for index, row in enumerate(records):
                CheckDeadline()
                source = row['source']
                info = row['info'] or MeshInfo(source.evaluated_get(graph), graph)
                if not row['direct'] and not info['has_faces'] and (not row['generated'] or static_merge):
                    excluded_empty_prototypes += 1
                    continue
                item = {'name': source.name_full + (' [Generated prototype]' if row['generated'] else ''),
                        'source_key': audit.Key(source), 'mesh_name': info['mesh_name'],
                        'instance_count': row['instance_count'], 'materials': []}
                for slot, material in enumerate(info['materials']):
                    if material is None:
                        entry = {'slot': slot, 'name': '<empty evaluated slot>', 'bake_status': 'unknown', 'textures': []}
                    else:
                        key = material.as_pointer()
                        if key not in textures:
                            textures[key] = SourceTextures(material)
                        output_node = next((node for node in material.node_tree.nodes if node.type == 'OUTPUT_MATERIAL'
                                            and node.is_active_output), None) if material.use_nodes else None
                        if output_node and not output_node.inputs['Surface'].is_linked:
                            status = 'direct'
                        elif row['generated']:
                            status = 'direct'  # Production generated-component material export passes obj=None, bypassing native material bake.
                        else:
                            status = 'bake' if material_bake.requires_bake_for_object(material, source) else 'direct'
                            if status == 'bake' and not info['has_faces']:
                                status = 'unknown'
                        entry = {'slot': slot, 'name': material.name_full, 'source_key': audit.Key(material),
                                 'bake_status': status, 'textures': textures[key]}
                    item['materials'].append(entry)
                result.append(item)
                if index % 64 == 0:
                    Progress('reference_evaluated_slots', completed=index + 1, total=len(records))
        return {'objects': result, 'scene_name': context.scene.name_full, 'source_path': bpy.data.filepath,
                'mesh_count': len(result), 'instance_count': sum(item['instance_count'] for item in result),
                'route_oracle': 'Current production requires_bake_for_object in read-only cache scope; not general shader equivalence.',
                'eligibility': {'static_merge': static_merge, 'excluded_empty_prototypes': excluded_empty_prototypes,
                                'generated': 'first component per source; object-less direct approximation',
                                'ordinary_empty': 'direct objects retain material export before mesh eligibility'},
                'coverage': ('All current-scene convertible mesh sources plus deduplicated evaluated instance/component prototypes; '
                             'all sparse slots and connected source images.')}

    def Signature(item, actual=False):
        materials = []
        for material in item['materials']:
            textures = material['textures']
            if actual:
                textures = [texture for texture in textures if texture['kind'] == 'source']
            materials.append((material['slot'], material['name'], material['bake_status'],
                              tuple(sorted((texture['name'], texture['path']) for texture in textures))))
        return (item['name'], item['mesh_name'], item['instance_count'], tuple(materials))

    def VerifyAnalysis():
        expected = Counter(Signature(item) for item in reference['objects'])
        actual = Counter(Signature(item, True) for item in wire['objects'])
        missing, extra = list((expected - actual).elements()), list((actual - expected).elements())
        Assert('independent_object_slot_texture_route_signatures', not missing and not extra,
               expected_objects=sum(expected.values()), actual_objects=sum(actual.values()), missing=missing, extra=extra)
        Assert('actual_analysis_end_completed', wire['end']['status'] == 'completed')
        Assert('planned_outputs_are_not_existing_source_files', all(not texture.get('exists') and texture['path'] == ''
               for item in wire['objects'] for material in item['materials'] for texture in material['textures'] if texture['kind'] == 'planned'))
        after = Fingerprint()
        Write('fingerprint_after_analysis.json', after)
        Assert('analysis_datablocks_GUID_topology_slots_graphs_unchanged', before['sha256'] == after['sha256'],
               before_sha256=before['sha256'], after_sha256=after['sha256'])
        wire['assertions'] = list(report['assertions'])
        details = wire['details']
        summaries = [value for value in details if value.get('kind') == 'summary']
        Assert('exactly_one_structured_summary_in_the_same_analysis', len(summaries) == 1)
        if summaries:
            snapshot = {'summary': summaries[0], 'objects': wire['objects'],
                        **{plural: [value for value in details if value.get('kind') == kind]
                           for kind, plural in (('material', 'materials'), ('binding', 'bindings'), ('identity', 'identities'))}}
            Write('material_bake_analysis.json', snapshot)
        wire['assertions'] = list(report['assertions'])
        Write('analysis_wire.json', wire)

    def Patch(owner, name, value):
        patches.append((owner, name, getattr(owner, name)))
        setattr(owner, name, value)

    def Guard(label):
        def Reject(*_args, **_kwargs):
            report['guard_counts'][label] = report['guard_counts'].get(label, 0) + 1
            raise AssertionError('Read-only actor rejected ' + label)
        return Reject

    def Snapshot():
        return {**report, 'connected': link.connected, 'connection_status': link.status, 'last_error': link.last_error,
                'queued_bytes': link.queued_bytes, 'scene_name': bpy.context.scene.name_full,
                'analysis_completed': analyze_finished, 'analysis_chunks': wire['chunks'], 'analysis_bytes': wire['bytes'],
                'analysis_seconds': wire['seconds'], 'elapsed_seconds': time.monotonic() - started}

    real_send, real_send_json = link.send, link.send_json

    def Send(kind, payload=b''):
        report['sent_types'][str(kind)] = report['sent_types'].get(str(kind), 0) + 1
        if kind not in {1, 3, 4, 41, 42, 43, 44}:
            return Guard('forbidden_scene_message_' + str(kind))()
        return real_send(kind, payload)

    def SendJson(kind, value):
        nonlocal analyze_started, analyze_finished
        CheckDeadline()
        if kind == 41:
            if wire['begin'] is not None:
                raise AssertionError('Actor expects exactly one real Analyze request')
            analyze_started = time.perf_counter()
        result = real_send_json(kind, value)
        if kind in {41, 42, 43}:
            # Encode exactly as LinkConnection.send_json, after the real call accepted its payload.
            payload = json.dumps(value, separators=(',', ':')).encode('utf-8')
            wire['bytes'] += len(payload)
            wire['wire_bytes'] += len(payload) + 20
            captured = json.loads(payload)
            if kind == 41:
                wire['begin'] = captured
                Progress('actual_analysis_begin', request_id=value['request_id'])
            elif kind == 42:
                if captured['index'] != wire['chunks']:
                    raise AssertionError('Actual analysis chunk index is not contiguous')
                wire['chunks'] += 1
                wire['objects'].extend(captured['objects'])
                wire['details'].extend(captured.get('details', []))
                Progress('actual_analysis_chunk', chunks=wire['chunks'], objects=len(wire['objects']), bytes=wire['bytes'])
            else:
                wire['end'] = captured
                wire['seconds'] = time.perf_counter() - analyze_started
                analyze_finished = True
                Progress('verify_actual_analysis', objects=len(wire['objects']), seconds=wire['seconds'])
                VerifyAnalysis()
        return result

    try:
        source_path = Path(bpy.data.filepath).resolve()
        if source_path != Path('I:/Downloads/the_shed/the_shed.blend').resolve():
            raise ValueError('This actor requires the original explicitly authorized The Shed input')
        Progress('source_fingerprint_before', source=str(source_path))
        report['source_path'] = str(source_path)
        report['source_sha256_before'] = audit.FileHash(source_path)
        report['dependencies_before'] = Dependencies()
        Write('dependencies_before.json', report['dependencies_before'])
        before = Fingerprint()
        Write('fingerprint_before.json', before)
        for owner, name in ((object_sync, 'full_sync'), (material_bake, '_export_materials'), (material_bake, 'export'),
                            (material_bake, 'ExportSession'), (material_bake, '_temporary_scene'), (material_bake, '_save_pixels'),
                            (material_sync, 'export_material'), (material_sync, '_export_material'), (material_sync, '_image_path'),
                            (material_sync, '_export_scalar_texture'), (material_sync, '_pack_base_alpha'),
                            (world_sync, '_bake'), (world_sync, 'export_world'), (mesh_sync, 'encode_mesh'), (mesh_sync, 'send_mesh'),
                            (identity, 'get_guid'), (identity, 'get_session_guid'), (identity, 'repair_duplicate_guids'),
                            (dirty_tracker, 'mark_synced'), (dirty_tracker, 'flush'), (png_encoder, 'PngEncoder')):
            label = owner.__name__ + '.' + name
            report['guard_counts'][label] = 0
            Patch(owner, name, Guard(label))
        Patch(link, 'send', Send)
        Patch(link, 'send_json', SendJson)
        reference = Reference()
        Write('reference.json', reference)
        Write('analysis_wire.json', wire)
        addon.register()
        registered = True
        # Direct connection avoids writing even add-on host/port preferences into the original scene ID properties.
        link.connect('127.0.0.1', port, False)
        Write('ready.json', {'status': 'PASS', 'pid': os.getpid(), 'reference': 'reference.json',
                             'mesh_count': reference['mesh_count'], 'instance_count': reference['instance_count']})
        Progress('ready_waiting_for_host_analyze')
        last_token, next_snapshot, quit_requested = None, 0, False
        while not quit_requested:
            CheckDeadline()
            try:
                command = json.loads((output / 'command.json').read_text(encoding='utf-8'))
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                command = None
            if command and command['token'] != last_token:
                last_token = command['token']
                if command['op'] == 'quit':
                    quit_requested = True
                elif command['op'] != 'snapshot':
                    raise ValueError('Read-only actor supports only snapshot/quit commands')
                Write('ack_' + command['token'] + '.json', Snapshot())
            if quit_requested:
                break
            addon._timer()
            if any(report['guard_counts'].values()):
                raise AssertionError('A forbidden production entry point was invoked')
            if any(not item['passed'] for item in report['assertions']):
                raise AssertionError('Independent Analyze assertion failed; see analysis_wire.json')
            if link.last_error and not link.connected:
                raise RuntimeError(link.last_error)
            if time.monotonic() >= next_snapshot:
                Write('snapshot.json', Snapshot())
                next_snapshot = time.monotonic() + .25
            time.sleep(.01)
        Assert('host_completed_one_actual_analysis_before_quit', analyze_finished and wire['end']['status'] == 'completed')
        Assert('all_forbidden_entry_guards_zero', not any(report['guard_counts'].values()), counts=report['guard_counts'])
        report['status'] = 'PASS' if all(item['passed'] for item in report['assertions']) else 'FAIL'
    except Exception as error:
        report.update(status='FAIL', error=f'{type(error).__name__}: {error}')
        traceback.print_exc()
    finally:
        try:
            if registered:
                addon.unregister()
            else:
                link.disconnect()
            if before is not None:
                after = Fingerprint()
                Write('fingerprint_after.json', after)
                Assert('final_datablocks_GUID_topology_slots_graphs_unchanged', before['sha256'] == after['sha256'])
            if report.get('source_path'):
                report['source_sha256_after'] = audit.FileHash(Path(report['source_path']))
                Assert('original_blend_bytes_unchanged', report['source_sha256_before'] == report['source_sha256_after'])
            if 'dependencies_before' in report:
                dependencies_after = Dependencies()
                Write('dependencies_after.json', dependencies_after)
                report['dependencies_unchanged'] = report['dependencies_before'] == dependencies_after
                Assert('source_dependency_bytes_unchanged', report['dependencies_unchanged'])
        except Exception as error:
            report.update(status='FAIL', cleanup_error=f'{type(error).__name__}: {error}')
        finally:
            for owner, name, original in reversed(patches):
                setattr(owner, name, original)
            report['elapsed_seconds'] = time.monotonic() - started
            if any(not item['passed'] for item in report['assertions']):
                report['status'] = 'FAIL'
            wire['assertions'] = list(report['assertions'])
            Write('analysis_wire.json', wire)
            Write('snapshot.json', Snapshot())
            Write('result.json', report)
    if report['status'] != 'PASS':
        raise RuntimeError(report.get('error', report.get('cleanup_error', 'Read-only actor failed')))


if __name__ == '__main__':
    Main()
