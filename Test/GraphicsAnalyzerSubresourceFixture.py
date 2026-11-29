"""Write a fresh v4 Scene input for native M2 mip/slice validation; never connects to Editor."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import sys
import uuid


kSceneName = 'M2Subresources'
kTextureGuid = '7b23d109-715f-4944-8669-d0ba3c40e06a'
kEvidenceRoot = Path('F:/AiluEngine/TestArtifacts/GraphicsAnalyzer')


def MakeEntity(name, sibling_index):
    # SceneEntityDocument::Serialize emits component objects without legacy _has_* flags.
    # EntitySerializer::BuildEntityDocument stores local transforms and a root parent as an empty GUID.
    return {
        '_entity_guid': str(uuid.uuid4()),
        '_tag_component': {
            '_name': name, '_tag': 'Untagged', '_layer_mask': 1,
            '_source_scene_guid': '', '_source_object_guid': '', '_prefab_entity': ''},
        '_disabled_components': [],
        '_transform_component': {'_position': [0.0, 0.0, 0.0], '_rotation': [0.0, 0.0, 0.0, 1.0], '_scale': [1.0, 1.0, 1.0]},
        '_hierarchy_component': {'_parent_guid': '', '_sibling_index': sibling_index, '_inv_matrix_attach': '', '_enabled': True},
    }


def BuildScene(template, multiview=False):
    if template['_scene_format_version'] != 4 or template['_entities'] or template['_prefab_instances']:
        raise ValueError('Expected the repository empty v4 template scene')
    if template['_header']['_asset_type'] != 'Ailu::SceneManagement::Scene' or template['_header']['_format_version'] != 1:
        raise ValueError('Unexpected template asset header')
    scene = copy.deepcopy(template)
    scene['_header'].update(_guid=str(uuid.uuid4()), _asset_name='M2Multiview' if multiview else kSceneName,
                            _dependencies=[{'_guid': kTextureGuid, '_type': 'kRuntime'}])
    environment = MakeEntity('M2 Texture Environment', 0)
    # SceneEnvironmentComponentDocument + AssetHandlers Scene load, not the runtime component's different GUID field names.
    environment['_environment_component'] = {
        '_source': 'kTexture', '_texture_guid': kTextureGuid, '_background_texture_guid': kTextureGuid,
        '_sky_color': [1.0, 1.0, 1.0, 1.0], '_ground_color': [0.0, 0.0, 0.0, 1.0],
        '_intensity': 1.0, '_rotation': 0.0, '_render_sky': True, '_enable_ibl': True,
    }
    light = MakeEntity('M2 Directional Shadow Light', 1)
    # Schema 1 explicitly stores physical intensity/unit; schema 0 would migrate legacy color alpha as intensity.
    light['_light_component'] = {
        '_type': 'kDirectional', '_light_schema_version': 1,
        '_shadow': {'_is_cast_shadow': True, '_constant_bias': 0.0, '_slope_bias': 0.0},
        '_light': {
            '_light_color': [1.0, 1.0, 1.0, 10000.0], '_use_color_temperature': False, '_color_temperature_kelvin': 6500.0,
            '_light_param': [0.0, 0.0, 0.0, 0.265], '_is_two_side': False,
            '_intensity': 10000.0, '_intensity_unit': 'kLux', '_range': 10.0, '_source_radius': 0.05,
            '_angular_radius': 0.265, '_spot_inner_angle': 30.0, '_spot_outer_angle': 45.0,
            '_area_width': 1.0, '_area_height': 1.0, '_area_disc_radius': 0.5, '_area_shape': 'kRectangle',
        },
    }
    scene['_entities'] = [environment, light]
    if multiview:
        probe = MakeEntity('M2 Realtime Reflection Probe', 2)
        # SceneLightProbeComponentDocument -> SceneAssetHandler restores this flag without UI interaction.
        probe['_lightprobe_component'] = {'_size': 10.0, '_is_update_every_tick': True}
        scene['_entities'].append(probe)
    scene['_game_ui_asset_guid'] = ''
    return scene


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True, help='Existing private F: project directory or .ailuproject')
    parser.add_argument('--source-root', type=Path, default=Path(__file__).resolve().parents[1], help='Source owning the template and built-in LUT')
    parser.add_argument('--multiview', action='store_true', help='Create independent M2Multiview scene with one continuously updating reflection probe')
    args = parser.parse_args()
    project = args.project.resolve()
    project_files = [project] if project.suffix.lower() == '.ailuproject' else list(project.glob('*.ailuproject'))
    if len(project_files) != 1 or not project_files[0].is_file():
        raise ValueError('Expected exactly one existing private project descriptor')
    project_file = project_files[0].resolve()
    project = project_file.parent
    if not project.is_relative_to(kEvidenceRoot.resolve()):
        raise ValueError('Fixture destination must remain under F:/AiluEngine/TestArtifacts/GraphicsAnalyzer')
    descriptor = json.loads(project_file.read_text(encoding='utf-8-sig'))
    if descriptor['_asset_directory'] != 'Assets':
        raise ValueError('Expected the private template project Assets mount')
    source = args.source_root.resolve()
    template_path = source / 'Engine/Res/ProjTemplate/empty/Assets/Scenes/Main.almap'
    texture_path = source / 'Engine/Res/Textures/ibl_brdf_lut.alasset'
    texture = json.loads(texture_path.read_text(encoding='utf-8-sig'))
    setting = texture['_import_setting']
    if texture['_header']['_guid'] != kTextureGuid or setting['_content'] != 'kColor' or setting['_compression'] != 'kNone':
        raise ValueError('Built-in LUT identity/import format changed; recheck the fixture source')
    if not setting['_generate_mipmap'] or setting['_is_srgb']:
        raise ValueError('Built-in LUT mip/color-space settings changed')
    scene = BuildScene(json.loads(template_path.read_text(encoding='utf-8-sig')), args.multiview)
    scene_name = scene['_header']['_asset_name']
    target = (project / 'Assets/Scenes' / (scene_name + '.almap')).resolve()
    if not target.is_relative_to(project):
        raise ValueError('Resolved fixture destination escapes the private project')
    target.parent.mkdir(parents=True, exist_ok=True)
    payload = (json.dumps(scene, ensure_ascii=False, indent=4) + '\n').encode('utf-8')
    with target.open('xb') as stream:  # Exclusive creation: never replaces Main, a user scene or previous fixture evidence.
        stream.write(payload)
    print(json.dumps(dict(status='CREATED_INPUT', scene_path=str(target), scene_uri='project://Scenes/' + scene_name + '.almap',
                          scene_guid=scene['_header']['_guid'], entity_guids=[entity['_entity_guid'] for entity in scene['_entities']],
                          sha256=hashlib.sha256(payload).hexdigest(), template=str(template_path), texture_asset=str(texture_path),
                          realtime_probe=args.multiview,
                          runtime_validation='NOT_RUN; verify subresources and View count using the real Editor'), indent=2))
    return 0


if __name__ == '__main__':
    try:
        sys.exit(Main())
    except Exception as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
