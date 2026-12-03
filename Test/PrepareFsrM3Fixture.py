"""Prepare native two-view dock layout or actual water/grass assets in runner-owned clones only."""
import copy
import json
import sys
import uuid
from pathlib import Path

kind, source, destination = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
if not str(destination.resolve()).lower().startswith('f:\\ailuengine\\testartifacts\\'):
    raise RuntimeError('Fixture outputs must stay under F: task artifacts')
if kind == 'WaterGrass':
    resources = destination / 'Engine/Res'
    scene_path = destination / 'Assets/Scenes/Baseline3D.almap'
    scene = json.loads(scene_path.read_text(encoding='utf-8-sig'))
    template = next(entity for entity in scene['_entities'] if '_static_mesh_component' in entity)
    def Read(name):
        return json.loads((resources / ('WaterTest/' + name + '.alasset')).read_text(encoding='utf-8-sig'))
    water_mesh, water_material = Read('water_plane'), Read('M_Water')
    grass_mesh, original_grass, grass_texture = Read('Grass_Wildgrass08'), Read('MAT_Grass'), Read('Grass_Wildgrass08_D')
    grass = json.loads((resources / 'Materials/StandardPBR.alasset').read_text(encoding='utf-8-sig'))
    grass['_header']['_guid'] = original_grass['_header']['_guid']
    grass['_header']['_asset_name'] = 'M3ActualGrassAlphaTest'
    grass['_header'].setdefault('_dependencies', []).append({'_guid': grass_texture['_header']['_guid'], '_type': 'kRuntime'})
    grass['_keywords'] = ['ALPHA_TEST']
    grass['_float_properties'] = [prop for prop in grass['_float_properties'] if prop['_name'] != '_SamplerMask']
    for prop in grass['_uint_properties']:
        if prop['_name'] == '_SamplerMask': prop['_value'] = 1
        if prop['_name'] == '_cull': prop['_value'] = 0
    for prop in grass['_float_properties']:
        if prop['_name'] == '_AlphaCulloff': prop['_value'] = .45
    for prop in grass['_vector_properties']:
        if prop['_name'] == '_AlbedoValue': prop['_value'] = [1, 1, 1, 1]
        if prop['_name'] == '_EmissionValue': prop['_value'] = [0, 0, 0, 0]
    for prop in grass['_texture_properties']:
        if prop['_name'] == '_AlbedoTex': prop['_texture_guid'] = grass_texture['_header']['_guid']
    (resources / 'WaterTest/MAT_Grass.alasset').write_text(json.dumps(grass, indent=2), encoding='utf-8')
    added = []
    for name, mesh, material, position, scale in [
        ('M3AnimatedTransparentWater', {'_header': {'_guid': template['_static_mesh_component']['_mesh_guid']}}, water_material, [0, .15, 0], [7, .025, 7]),
        ('M3ActualGrassLeft', grass_mesh, grass, [-2, .1, -1], [4, 4, 4]),
        ('M3ActualGrassRight', grass_mesh, grass, [2, .1, 1], [4, 4, 4])]:
        entity = copy.deepcopy(template)
        entity['_entity_guid'] = str(uuid.uuid4())
        entity['_tag_component']['_name'] = name
        entity['_transform_component'].update(_position=position, _scale=scale)
        entity['_static_mesh_component'].update(_mesh_guid=mesh['_header']['_guid'], _material_guids=[material['_header']['_guid']])
        entity['_hierarchy_component']['_sibling_index'] = len(scene['_entities'])
        scene['_entities'].append(entity)
        added.append({'name': name, 'entity_guid': entity['_entity_guid'], 'mesh': mesh['_header']['_guid'], 'material': material['_header']['_guid']})
    scene_path.write_text(json.dumps(scene, indent=2), encoding='utf-8')
    (destination.parent / 'water-grass-fixture.json').write_text(json.dumps({'added': added, 'source': 'Actual WaterTest animated transparent shader on a known fixture cube flattened into a surface; actual grass mesh x4, clone material upgraded to current StandardPBR schema'}, indent=2), encoding='utf-8')
else:
    raise RuntimeError('Unknown fixture kind')
