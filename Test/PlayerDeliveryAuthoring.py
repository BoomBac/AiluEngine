"""M5 public Editor authoring of frozen Neon content; never launches Editor or Player.

The parent supplies an already-running Editor and a fresh Empty-template project. Only six PNG initial inputs are copied.
All documents/identities are authored through public RPC. Action-layer checks, ordinary Player input and static packaging
remain independent stages. Controlled callback variants are only authored; they are never executed here.
--validate-actions --authoring-report <authoring-report.json> runs ordinary Editor Play followed by fixed-step action checks.
--update-viewport-layout --authoring-report <previous-report.json> updates an existing project's Lua through public APIs without recreating assets.
"""
import sys
sys.dont_write_bytecode = True

import argparse
import copy
import difflib
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import time
import traceback

from WidgetAuthoringEditorAcceptance import RpcClient, SaveJson


FROZEN_HASHES = {
    'Assets/Input/NeonInput.alasset': '794060281e03d14511015f53e4ca73b3f2a7cec165387ae3e2bfe8d67babe887',
    'Assets/Scenes/Main.almap': '2aa9c8e69495577bc93c011be12ea95e956602a5e5b5f15d3170fd88be4f4f98',
    'Assets/Scripts/Neon.alasset': '7d031145c163bed6aaa190908b82bdaf749bb1467adffdf9f33a700dcbb78e0c',
    'Assets/Scripts/Neon.lua': '0a2fb2aac8060dbe3d9d9df151422a5a9f85d815146b18a8f1b55fdb2dffa05a',
    'Assets/Sprites/arena.alasset': 'b5c26951195e64361da5cf18396ea5c57afe99d0565307846e954de1a22cc97e',
    'Assets/Sprites/dot.alasset': '5ea06528d3ac4d15831e05e04348027845763ce1c43626e170051b96f8aa9a33',
    'Assets/Sprites/enemy.alasset': '8751c7ba11cb31466e82d26089d1bc6da95014c7cdcec399aed1bef6577735ac',
    'Assets/Sprites/player.alasset': 'c50af51512f4a2c6e4aa0038d05b6d4d95ecbe31d00b4c22cc5f9242531aa491',
    'Assets/Sprites/ring.alasset': 'dece55cbef33fb889bb23a8c791c7975533ef1533ad1c99dac316710ae285582',
    'Assets/Sprites/tank.alasset': 'a366619303f91550cfad73cdee5c757b4e894d67ccbcf56642b79eacbe5b6eaf',
    'Assets/Textures/arena.alasset': '305b729ea8015f2cf4ea45a9c37b67eea211eee44f5951e463ef7a9a2e8bd916',
    'Assets/Textures/arena.png': '9cb36fde082f9d23ab814015e188e7152791a6e1fb81801c52003f5fe834e1bb',
    'Assets/Textures/dot.alasset': '0c770d25ca3d530fb133975d0b87aec9cbde25c1072b4fb82b96ca01e5043be4',
    'Assets/Textures/dot.png': '8268f040314699ef8c1ce8781b9881bf6d40473a678257f11d1ad1f198caf7f9',
    'Assets/Textures/enemy.alasset': '77676014a1f3c9da70122180656a7113e970a5c462a194c015f1dc9694c3461f',
    'Assets/Textures/enemy.png': '18d182451aa8a312525756cdddb7695d3d4e5c33283094a67467021c491555fd',
    'Assets/Textures/player.alasset': 'd7685f090fe32d3fda21ead12e7e7f15a9d6506bd38acd87933f96c4617717b2',
    'Assets/Textures/player.png': 'f39b16e192de25e5be8a6fb87c244c90c4a7e146ce321543473d0e672597766c',
    'Assets/Textures/ring.alasset': '1a289f9fb929d6b9f3b5cca1be0f7d46b648e117c21ff9232e9e16c8e2dbce57',
    'Assets/Textures/ring.png': '0cfe5798e600dc7e88f833d5780290d6a94fc4eaf09fab9f4b6b13e92f9a8dce',
    'Assets/Textures/tank.alasset': '9a1a99c2636e2c5185211578aafaf87129eb3eb0074f3bd9129b852fe283ba58',
    'Assets/Textures/tank.png': '7a8e07b37ba0649773dc3f0d392089d5915199858189b9f7b146bcb5f8a7add4',
    'Assets/Widgets/HUD.alasset': 'a93d5a51af19a929f3e7f85edb53928f956b039fb6a8ad571d03dd55ab19d8b9',
    'Assets/Widgets/Menu.alasset': 'db3bd674488c639ffe2f2f66c700ea3b12a417392c2347961d9391119146a66c',
    'Assets/Widgets/Pause.alasset': '240c501a7e60dae0c0ccaf4f769ab675c2cfae5460ff2e4cfd3ffec8cd0ef24a',
    'Assets/Widgets/Result.alasset': 'f96ee39688a790445722be731d8c45395f8fe13831344b73f6981c0ae4f0675c',
    'Assets/Widgets/Upgrade.alasset': 'fb3a61c5c5a93be6166fa079318acd22b066662885fb318f92b35e430cc7780a',
    'game.recipe.json': 'c7682ea6ed7df9e2360a50471618ddb6fd5e2d54226ac06bdf4e54ad04c94370',
}
TEXTURES = ('player', 'enemy', 'tank', 'dot', 'ring', 'arena')
PAGES = ('HUD', 'Menu', 'Pause', 'Upgrade', 'Result')


def Hash(data):
    return hashlib.sha256(data).hexdigest()


def ReadJson(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def FrozenSnapshot(root):
    result = {name: Hash((root / name).read_bytes()) for name in FROZEN_HASHES}
    assert result == FROZEN_HASHES, ('Frozen 28-file fixture differs from the independently inspected standard_002 delivery',
                                     [name for name in result if result[name] != FROZEN_HASHES[name]])
    return result


def ProjectPath(project, uri):
    assert uri.startswith('project://'), uri
    path = (project / 'Assets' / uri.removeprefix('project://')).resolve()
    assert path.is_relative_to((project / 'Assets').resolve()), uri
    return path


def AdaptSource(original, viewport_layout=True):
    newline = '\r\n' if '\r\n' in original else '\n'
    definitions = [('hud_asset', 'HUD'), ('menu_asset', 'Menu'), ('pause_asset', 'Pause'),
                   ('upgrade_asset', 'Upgrade'), ('result_asset', 'Result')]
    block = ''.join(f"-- @property{newline}script.{field} = Widget('project://Widgets/{page}.alasset'){newline}"
                    for field, page in definitions)
    block += f"-- @property{newline}script.input_asset = InputAction('project://Input/NeonInput.alasset'){newline}"
    anchor = 'local script = {}' + newline
    assert original.count(anchor) == 1, 'Frozen source anchor changed'
    adapted = original.replace(anchor, anchor + block, 1)
    replacements = [(f"ui.create_widget('project://Widgets/{page}.alasset')", f'ui.create_widget(self.{field})') for field, page in definitions]
    replacements.append(("input:load_action_asset('project://Input/NeonInput.alasset')", 'input:load_action_asset(self.input_asset)'))
    if viewport_layout:
        replacements.append(("ui.set_scale_mode('constant_pixel_size',0.5)",
                             "ui.set_scale_mode('scale_with_screen_size',0.5)" + newline + " ui.set_reference_resolution(1280,720)"))
    for before, after in replacements:
        assert adapted.count(before) == 1, ('Expected one frozen loader call', before)
        adapted = adapted.replace(before, after, 1)
    reversed_source = adapted
    for before, after in replacements:
        assert reversed_source.count(after) == 1
        reversed_source = reversed_source.replace(after, before, 1)
    reversed_source = reversed_source.replace(anchor + block, anchor, 1)
    assert reversed_source == original, 'Adaptation changed content outside typed properties, loader arguments and explicit viewport configuration'
    return adapted


def ViewportLayout():
    return dict(mode='scale_with_screen_size', reference_resolution=[1280, 720], match_width_or_height=0.5,
                design_resolution=[1280, 720], authored_through='Lua UI public scale/reference-resolution APIs',
                previous_mode='constant_pixel_size', window_size_unchanged=True, widget_geometry_unchanged=True)


def NormalAdaptation(output):
    return dict(diff=str(output / 'lua-adaptation.diff'),
                scope='Six typed properties and six loader arguments plus explicit 1280x720 scale-with-screen-size UI configuration',
                inverse_transform_matches_frozen=True, seed=7019, duration_seconds=90,
                unchanged_balance=dict(speed=4.8, damage=26, fire_interval=0.34, regen=0.2, dash_cooldown=2.5))


def ControlledSource(base_source, variant):
    newline = '\r\n' if '\r\n' in base_source else '\n'
    callbacks = {
        'create-loop': 'function script:on_create() while true do end end',
        'update-loop': 'function script:on_update(dt) if dt > 0 then while true do end end end',
        'destroy-loop': 'function script:on_destroy() while true do end end',
    }
    block = '-- M5 controlled callback override: ' + variant + newline + callbacks[variant] + newline
    return_index = base_source.rfind('return script')
    assert return_index >= 0 and base_source[return_index:].strip() == 'return script', 'Expected the frozen final module return'
    return base_source[:return_index] + block + base_source[return_index:], block


def EditorContentHash(data):
    # Matches the existing asset.write_script optimistic expected_hash contract over exact UTF-8 bytes.
    value = 1469598103934665603
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & 0xffffffffffffffff
    return f'{value:016x}'


def InputArguments(document):
    maps = []
    for source_map in document['_action_maps']:
        actions = []
        for source in source_map['_actions']:
            action = dict(name=source['_name'])
            assert source['_merge_strategy'] == 0 and not any(binding['_processors'] or binding['_interactions']
                                                            for binding in source['_bindings'] + source['_composite_bindings'])
            if source['_composite_type'] == 'Axis1D':
                bindings = source['_composite_bindings']
                assert len(bindings) == 2
                action.update(type='axis1d', positive=bindings[0]['_control_path'], negative=bindings[1]['_control_path'])
            else:
                assert source['_action_type'] == 0 and not source['_composite_type'], source
                action.update(type='button', bindings=[binding['_control_path'] for binding in source['_bindings']])
            actions.append(action)
        maps.append(dict(name=source_map['_name'], actions=actions))
    contexts = [dict(name=context['_name'], priority=context['_priority'], consume_input=context['_consume_input'],
                     block_lower_contexts=context['_block_lower_contexts'], action_maps=context['_action_map_names'])
                for context in document['_contexts']]
    return dict(kind='input_action', asset_path='project://Input/NeonInput.alasset', action_maps=maps, contexts=contexts)


def Inspect(rpc, uri):
    data = rpc.Call('asset.inspect', dict(asset_path=uri))
    assert data['path'] == uri and data['asset_guid'], data
    return dict(asset_path=uri, asset_guid=data['asset_guid'], type=data['type'], revision=data['revision'])


def QueryEntity(rpc, name):
    items = rpc.Call('scene.query_entities', dict(name=name, name_match='exact', limit=2))['items']
    assert len(items) == 1, (name, items)
    return dict(name=items[0]['name'], entity_guid=items[0]['entity_guid'])


def ProfileState(rpc, project, scene_uri):
    path = project / 'Config/BuildProfiles.json'
    data = ReadJson(path)
    assert data['version'] == 1 and 'windows_development' in data['profiles'], 'Public Empty template must provide windows_development'
    profiles = {}
    for name, profile in data['profiles'].items():
        roots = rpc.Call('build.profile_roots.get', dict(profile=name))
        assert roots['assets'] == [], ('Ordinary content must not use supplemental roots', roots)
        assert profile['scenes'] == [scene_uri], (name, profile)
        profiles[name] = dict(assets=roots['assets'], configuration=profile['configuration'],
                              dynamic_reference_policy=profile['dynamicReferencePolicy'])
    return dict(path=str(path), sha256=Hash(path.read_bytes()), profiles=profiles)


def ApplyRecipe(rpc, recipe, output):
    SaveJson(output / 'authored.recipe.json', recipe)
    preview = rpc.Call('game.recipe.preview', dict(recipe=recipe))
    assert preview['valid'], preview
    applied = rpc.Call('game.recipe.apply', dict(recipe=recipe))
    assert applied['valid'], applied
    rpc.Call('scene.save')
    return dict(preview=preview, applied=applied)


def AuthorNeon(rpc, project, fixture, output):
    assets = {}
    copied = []
    for name in TEXTURES:
        source = fixture / f'Assets/Textures/{name}.png'
        destination = ProjectPath(project, f'project://Textures/{name}.png')
        assert not destination.exists(), ('Fresh project already contains an initial image input', destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, destination)
        assert Hash(destination.read_bytes()) == FROZEN_HASHES[f'Assets/Textures/{name}.png']
        copied.append(dict(source=str(source), destination=str(destination), sha256=Hash(destination.read_bytes())))
        uri = f'project://Textures/{name}.alasset'
        created = rpc.Call('asset.create', dict(kind='texture', asset_path=uri, source_path=f'project://Textures/{name}.png'))
        assert created['created'], created
        assets['texture_' + name] = Inspect(rpc, uri)
    input_arguments = InputArguments(ReadJson(fixture / 'Assets/Input/NeonInput.alasset'))
    assert rpc.Call('asset.create', input_arguments)['created']
    assets['input'] = Inspect(rpc, input_arguments['asset_path'])
    for page in PAGES:
        original = ReadJson(fixture / f'Assets/Widgets/{page}.alasset')
        body = {name: value for name, value in original.items() if name != '_header'}
        uri = f'project://Widgets/{page}.alasset'
        created = rpc.Call('asset.create', dict(kind='widget', asset_path=uri, widget=body))
        assert created['created'] and not created['reused'], created
        assets['widget_' + page] = Inspect(rpc, uri)
    frozen_source = (fixture / 'Assets/Scripts/Neon.lua').read_bytes().decode('utf-8')
    adapted = AdaptSource(frozen_source)
    diff = ''.join(difflib.unified_diff(frozen_source.splitlines(keepends=True), adapted.splitlines(keepends=True),
                                      fromfile='frozen-final/Neon.lua', tofile='typed-defaults/Neon.lua'))
    (output / 'lua-adaptation.diff').write_bytes(diff.encode('utf-8'))
    recipe = copy.deepcopy(ReadJson(fixture / 'game.recipe.json'))
    assert len(recipe['scripts']) == 1 and recipe['scripts'][0]['id'] == 'controller'
    embedded_hash = Hash(recipe['scripts'][0]['source'].encode('utf-8'))
    assert recipe['scripts'][0]['source'].replace('\r\n', '\n') == frozen_source.replace('\r\n', '\n'), 'Frozen recipe/source differ beyond newline encoding'
    recipe['scripts'][0]['source'] = adapted
    recipe_result = ApplyRecipe(rpc, recipe, output)
    for name in TEXTURES:
        assets['sprite_' + name] = Inspect(rpc, f'project://Sprites/{name}.alasset')
    assets['script'] = Inspect(rpc, 'project://Scripts/Neon.alasset')
    assert ProjectPath(project, 'project://Scripts/Neon.lua').read_bytes() == adapted.encode('utf-8'), 'Public script creation changed supplied source bytes'
    return dict(assets=assets, controller=QueryEntity(rpc, 'NeonController'), player=QueryEntity(rpc, 'Player'), recipe=recipe_result,
                copied_initial_inputs=copied, input_arguments=input_arguments, frozen_lua_sha256=FROZEN_HASHES['Assets/Scripts/Neon.lua'],
                recipe_embedded_lua_sha256=embedded_hash, recipe_source_matches_frozen_except_newlines=True,
                adapted_lua_sha256=Hash(adapted.encode('utf-8')), viewport_layout=ViewportLayout(), adaptation=NormalAdaptation(output))


def AuthorControlledVariant(rpc, project, fixture, output, variant):
    result = AuthorNeon(rpc, project, fixture, output)
    script = result['assets']['script']
    path = ProjectPath(project, 'project://Scripts/Neon.lua')
    base_source = path.read_bytes().decode('utf-8')
    base_hash = Hash(base_source.encode('utf-8'))
    assert base_hash == result['adapted_lua_sha256'], 'Controlled variant must start with the publicly authored full Neon game'
    source, block = ControlledSource(base_source, variant)
    written = rpc.Call('asset.write_script', dict(asset_guid=script['asset_guid'], source=source, validate=True))
    assert written['asset_guid'] == script['asset_guid'] and path.read_bytes() == source.encode('utf-8'), written
    rpc.Call('scene.save')
    override_path = output / 'controlled-override.lua'
    override_path.write_bytes(block.encode('utf-8'))
    result['base_adaptation'] = result.pop('adaptation')
    result.update(base_adapted_lua_sha256=base_hash, adapted_lua_sha256=Hash(source.encode('utf-8')),
                  controlled_lua_sha256=Hash(source.encode('utf-8')), expected_failure=variant,
                  controlled_override=dict(code=block, code_path=str(override_path), sha256=Hash(block.encode('utf-8')),
                                           insertion='Immediately before the final return script', write_script=written),
                  adaptation=dict(scope='Normal typed-reference and viewport adaptation plus an explicit controlled callback override',
                                  inverse_transform_matches_frozen=False, final_source_is_normal_game=False))
    result['assets']['script'] = Inspect(rpc, script['asset_path'])
    return result


def AssetsInventory(project):
    root = project / 'Assets'
    result = {}
    for path in (root, *root.rglob('*')):
        assert not path.is_symlink() and not (getattr(path.stat(), 'st_file_attributes', 0) & 0x400), ('Linked Assets path is forbidden', path)
        if path.is_file():
            result[path.relative_to(root).as_posix()] = dict(size=path.stat().st_size, sha256=Hash(path.read_bytes()))
    return dict(sorted(result.items()))


def ViewportPackageAnchor(project, authored, allowed_sources):
    package = project / 'Build/Windows-x64/windows_development'
    config = ReadJson(package / 'player.json')
    manifest_path = (package / config['manifest']).resolve(strict=True)
    assert manifest_path.is_relative_to(package.resolve()), 'Published manifest escaped the formal package'
    manifest = ReadJson(manifest_path)
    assert config['startupScene'] == authored['scene_uri'] and manifest['startupSceneGuid'] == authored['scene_guid']
    indexed = {asset['logicalPath']: asset for asset in manifest['assets']}
    checked = {}
    for name, expected in {**authored['assets'], 'scene': authored['scene']}.items():
        asset = indexed[expected['asset_path']]
        assert asset['guid'] == expected['asset_guid'] and asset['type'].replace('::', '.') == expected['type'], ('Formal package identity changed', name)
        payload = (manifest_path.parent / asset['payload']).resolve(strict=True)
        assert payload.is_relative_to(manifest_path.parent), ('Published payload escaped Data', payload)
        packed = ReadJson(payload)
        current = ReadJson(ProjectPath(project, expected['asset_path']))
        assert packed['_header']['_guid'] == expected['asset_guid'], ('Published document GUID mismatch', name)
        if name == 'script':
            assert {key: value for key, value in current.items() if key != '_header'} == {
                key: value for key, value in packed.items() if key != '_header'}, 'Script document payload drifted from public creation'
            lua_path = (payload.parent / packed['_file']).resolve(strict=True)
            assert lua_path.is_relative_to(manifest_path.parent), 'Published Lua escaped Data'
            relative = lua_path.relative_to(manifest_path.parent).as_posix()
            assert any(item['role'] == 'sidecar' and item['path'] == relative for item in asset['files']), 'Published Lua lacks manifest sidecar identity'
            assert lua_path.read_bytes() in allowed_sources, 'Published Lua is outside the frozen typed/viewport adapters'
        elif name == 'scene':
            assert {key: value for key, value in current.items() if key != '_header'} == {
                key: value for key, value in packed.items() if key != '_header'}, 'Scene logical payload drifted from the public package'
        else:
            assert current == packed, ('Non-script asset content drifted from the public package', name)
        checked[name] = dict(guid=asset['guid'], uri=asset['logicalPath'], payload=str(payload), sha256=Hash(payload.read_bytes()))
    # Cooked texture packages retain the descriptor and artifact, not necessarily the original PNG sidecar.
    for name in TEXTURES:
        relative = f'Assets/Textures/{name}.png'
        assert Hash((project / relative).read_bytes()) == FROZEN_HASHES[relative], ('Initial PNG drifted from frozen input', relative)
    return dict(package=str(package), manifest=str(manifest_path), manifest_sha256=Hash(manifest_path.read_bytes()),
                build_id=manifest['buildId'], assets=checked, initial_pngs_match_frozen=True)


def UpdateViewportLayout(rpc, project, fixture, output, authored, authoring_report):
    assert authored['status'] == 'PASS' and authored['root_frozen'], 'Update requires successful prior public authoring evidence'
    assert Path(authored['project']).resolve() == project and Path(authored['fixture_root']).resolve() == fixture, 'Prior evidence identifies other inputs'
    variant = authored['variant']
    assert variant in ('normal', 'create-loop', 'update-loop', 'destroy-loop'), variant
    path = ProjectPath(project, 'project://Scripts/Neon.lua')
    previous = path.read_bytes()
    assert Hash(previous) == authored['adapted_lua_sha256'], 'Current Lua bytes differ from the prior authoring report; nothing was written'
    frozen_source = (fixture / 'Assets/Scripts/Neon.lua').read_bytes().decode('utf-8')
    old_base, new_base = AdaptSource(frozen_source, viewport_layout=False), AdaptSource(frozen_source)
    old_source, source, block = old_base, new_base, ''
    if variant != 'normal':
        old_source, _ = ControlledSource(old_base, variant)
        source, block = ControlledSource(new_base, variant)
    assert previous in (old_source.encode('utf-8'), source.encode('utf-8')), 'Existing source is outside the controlled adapters; nothing was written'
    inventory_before = AssetsInventory(project)
    anchor = ViewportPackageAnchor(project, authored, (old_source.encode('utf-8'), source.encode('utf-8')))
    scene_path = ProjectPath(project, authored['scene_uri'])
    scene_before = ReadJson(scene_path)
    if '\r\n' in frozen_source:
        assert '\n' not in source.replace('\r\n', ''), 'Viewport update introduced bare LF into CRLF source'
    state = rpc.Call('editor.get_state')
    assert state['editor_mode'] == 'edit' and state['scene_guid'] == authored['scene_guid'], 'Update must use the original edit scene'
    actors_before = {role: QueryEntity(rpc, authored[role]['name']) for role in ('player', 'controller')}
    for role, actual in actors_before.items():
        assert actual == authored[role], ('Current scene actor differs from prior authoring evidence', role, actual)
    assets = {}
    for name, expected in authored['assets'].items():
        actual = Inspect(rpc, expected['asset_path'])
        assert actual['asset_guid'] == expected['asset_guid'] and actual['type'] == expected['type'], ('Registered asset identity changed', name)
        assets[name] = actual
    script = assets['script']
    written = rpc.Call('asset.write_script', dict(asset_guid=script['asset_guid'], source=source, validate=True, expected_hash=EditorContentHash(previous)))
    assert written['asset_guid'] == script['asset_guid'] and path.read_bytes() == source.encode('utf-8'), 'Public update did not preserve identity/source bytes'
    saved = rpc.Call('scene.save')
    saved_scene = Inspect(rpc, authored['scene_uri'])
    assert saved_scene['asset_guid'] == authored['scene_guid'], 'Public scene save changed the existing Scene identity'
    for name, expected in assets.items():
        actual = Inspect(rpc, expected['asset_path'])
        assert actual['asset_guid'] == expected['asset_guid'] and actual['type'] == expected['type'], ('Update replaced an existing asset', name)
        assets[name] = actual
    actors_after = {role: QueryEntity(rpc, authored[role]['name']) for role in ('player', 'controller')}
    assert actors_after == actors_before, 'Viewport update changed persistent scene actor identities'
    scene_after = ReadJson(scene_path)
    assert {key: value for key, value in scene_after.items() if key != '_header'} == {
        key: value for key, value in scene_before.items() if key != '_header'}, 'Scene save changed logical payload during viewport-only update'
    inventory_after = AssetsInventory(project)
    allowed = {'Scripts/Neon.lua', assets['script']['asset_path'].removeprefix('project://'), authored['scene_uri'].removeprefix('project://')}
    assert inventory_before.keys() == inventory_after.keys(), 'Viewport update created or removed Assets files'
    changed = [name for name in inventory_before if inventory_before[name] != inventory_after[name]]
    assert set(changed) <= allowed, ('Viewport update changed unrelated Assets bytes', changed)
    diff = ''.join(difflib.unified_diff(frozen_source.splitlines(keepends=True), new_base.splitlines(keepends=True),
                                      fromfile='frozen-final/Neon.lua', tofile='typed-viewport/Neon.lua'))
    (output / 'lua-adaptation.diff').write_bytes(diff.encode('utf-8'))
    update_diff = ''.join(difflib.unified_diff(previous.decode('utf-8').splitlines(keepends=True), source.splitlines(keepends=True),
                                             fromfile='previous-public-authoring/Neon.lua', tofile='viewport-update/Neon.lua'))
    (output / 'viewport-update.diff').write_bytes(update_diff.encode('utf-8'))
    result = dict(assets=assets, player=actors_after['player'], controller=actors_after['controller'],
                  frozen_lua_sha256=FROZEN_HASHES['Assets/Scripts/Neon.lua'],
                  adapted_lua_sha256=Hash(source.encode('utf-8')), viewport_layout=ViewportLayout(), adaptation=NormalAdaptation(output),
                  based_on=dict(authoring_report=str(authoring_report.resolve()), authoring_report_sha256=Hash(authoring_report.read_bytes()),
                                previous_mode=authored['mode'], previous_adapted_lua_sha256=Hash(previous)),
                  update=dict(kind='viewport-layout', previous_lua_sha256=Hash(previous), current_lua_sha256=Hash(source.encode('utf-8')),
                              write_script=written, scene_save=saved, preserved_asset_guids=True, public_operations=['asset.write_script', 'scene.save'],
                              recreated_assets=False, copied_initial_inputs=False, diff=str(output / 'viewport-update.diff'),
                              published_anchor=anchor, assets_before=inventory_before, assets_after=inventory_after,
                              changed_assets=changed, allowed_changed_assets=sorted(allowed), actors_before=actors_before, actors_after=actors_after,
                              scene_logical_payload_unchanged=True))
    if variant != 'normal':
        override_path = output / 'controlled-override.lua'
        override_path.write_bytes(block.encode('utf-8'))
        result['base_adaptation'] = result.pop('adaptation')
        result.update(base_adapted_lua_sha256=Hash(new_base.encode('utf-8')), controlled_lua_sha256=Hash(source.encode('utf-8')), expected_failure=variant,
                      controlled_override=dict(code=block, code_path=str(override_path), sha256=Hash(block.encode('utf-8')),
                                               insertion='Immediately before the final return script', write_script=written),
                      adaptation=dict(scope='Normal typed-reference and viewport adaptation plus the unchanged controlled callback override',
                                      inverse_transform_matches_frozen=False, final_source_is_normal_game=False))
    return result


def ParseController(entity):
    match = re.search(r'^NeonController \[(\w+)\] time=([\d.]+) hp=([\d.]+) level=(\d+) kills=(\d+) xp=(\d+)', entity['name'])
    assert match, ('Controller has not published initialized gameplay state', entity)
    return dict(mode=match[1], time=float(match[2]), hp=float(match[3]), level=int(match[4]), kills=int(match[5]), xp=int(match[6]))


def CaptureEditorView(rpc, project, output, label, run_id, expected_step=None):
    # Capture ids/session directories can restart with Editor. Existing files must never establish freshness.
    root = project / 'Saved/Automation/ViewCapture'
    previous = {str(path.resolve()): path.stat().st_mtime_ns for path in root.rglob('*.png')} if root.exists() else {}
    requested_ns = time.time_ns()
    method = 'gameplay.capture' if expected_step is not None else 'render.capture_view'
    arguments = dict(view_kind='game')
    if expected_step is None:
        arguments['run_id'] = run_id
    requested = rpc.Call(method, arguments)
    capture_id = requested['capture_id']
    deadline = time.monotonic() + 60
    try:
        while time.monotonic() < deadline:
            status = rpc.Call('render.capture_view_status', dict(capture_id=capture_id))
            assert status['capture_id'] == capture_id and status['run_id'] == run_id, status
            assert status['state'] not in ('failed', 'cancelled'), status
            if status['state'] == 'completed':
                if expected_step is not None:
                    assert status['gameplay_step'] == expected_step, ('Capture belongs to another fixed step', status, expected_step)
                files = [Path(value).resolve() for value in status['files'] if Path(value).name == f'view_{capture_id}_0000.png']
                assert len(files) == 1, ('Capture must identify exactly its own image', status)
                source = files[0]
                assert source.is_relative_to(root.resolve()), ('Capture escaped the private project artifact tree', source)
                modified = source.stat().st_mtime_ns
                assert modified >= requested_ns and previous.get(str(source)) != modified, ('Old PNG cannot satisfy this capture', source, status)
                directory = output / 'captures'
                directory.mkdir(exist_ok=True)
                destination = directory / f'{label}-{capture_id}.png'
                assert not destination.exists(), destination
                shutil.copyfile(source, destination)
                from PIL import Image
                with Image.open(destination) as image:
                    image.load()
                    assert image.format == 'PNG' and image.size == (status['width'], status['height']), status
                    extrema = image.convert('RGB').getextrema()
                    assert any(high > low for low, high in extrema), 'Uniform/black image cannot establish scene content'
                result = dict(path=str(destination), sha256=Hash(destination.read_bytes()), status=status, request_time_ns=requested_ns,
                              source_mtime_ns=modified, transport='completed', basic_image_check='PNG dimensions and nonuniform RGB',
                              visual_acceptance='PENDING_PARENT_REVIEW')
                SaveJson(directory / f'{label}-{capture_id}.json', result)
                return result
            time.sleep(0.1)
        raise TimeoutError(f'Editor view capture did not complete: {label}')
    finally:
        rpc.Call('render.capture_view_cancel', dict(capture_id=capture_id))


def OrdinaryEditorPlay(rpc, project, output, authored, run_id, result):
    before = rpc.Call('editor.observe', dict(max_entities=1, max_logs=50))
    since = max((entry['id'] for entry in before['logs']), default=0)
    entered = False
    try:
        result['start'] = rpc.Call('editor.play_mode', dict(action='play'))
        entered = True
        assert result['start']['play_mode'], result['start']
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            entities = rpc.Call('scene.query_entities', dict(name='NeonController', name_match='prefix', limit=2))['items']
            observed = rpc.Call('editor.observe', dict(since_log_id=since, max_entities=1, max_logs=50))
            errors = [entry for entry in observed['logs'] if entry['level'] == 'error']
            assert not errors, ('Ordinary Editor Play logged scene/script errors', errors)
            if len(entities) == 1 and '[menu]' in entities[0]['name']:
                assert entities[0]['entity_guid'] == authored['controller']['entity_guid'], entities
                controller = ParseController(entities[0])
                assert controller['time'] == 0 and controller['hp'] == 100 and controller['level'] == 1, controller
                result.update(controller=entities[0], state=controller, observation=observed, script_ready=True,
                              observed_scene_errors=errors, error_scope='New warning/error log window, at most 50 records; menu initialization also verified')
                result['capture'] = CaptureEditorView(rpc, project, output, 'ordinary-play-menu', run_id)
                result['post_capture_observation'] = rpc.Call('editor.observe', dict(since_log_id=since, max_entities=1, max_logs=50))
                assert not any(entry['level'] == 'error' for entry in result['post_capture_observation']['logs']), result['post_capture_observation']
                return
            time.sleep(0.1)
        raise TimeoutError('Ordinary Editor Play did not initialize the frozen Neon menu')
    finally:
        if entered:
            result['stop'] = rpc.Call('editor.play_mode', dict(action='stop'))
            assert not result['stop']['play_mode'], result['stop']


class EditorActionRun:
    def __init__(self, rpc, authored, project, output, run_id, result):
        self._rpc, self._authored, self._project, self._output = rpc, authored, project, output
        self._run_id, self._result = run_id, result
        self._result['checkpoints'], self._result['captures'] = {}, {}

    def Step(self, count):
        old = self._rpc.Call('gameplay.status')
        target = old['steps_completed'] + count
        self._rpc.Call('gameplay.step', dict(steps=count))
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            status = self._rpc.Call('gameplay.status')
            assert status['run_id'] == self._run_id and not status.get('error_code') and status['state'] != 'failed', status
            if status['steps_completed'] >= target:
                assert status['steps_completed'] == target, ('Unexpected extra fixed steps', status, target)
                return status
            time.sleep(0.03)
        raise TimeoutError(f'Fixed action run did not reach step {target}')

    def Press(self, action):
        self._rpc.Call('gameplay.input', dict(action=action, value=dict(type='button', value=True), hold_steps=1))

    def Move(self, x, y, steps):
        for name, value in (('MoveX', x), ('MoveY', y)):
            self._rpc.Call('gameplay.input', dict(action=name, value=dict(type='axis1d', value=value), hold_steps=steps))

    def Read(self, label, all_entities=False):
        guids = [self._authored['player']['entity_guid'], self._authored['controller']['entity_guid']]
        tracked = self._rpc.Call('gameplay.snapshot', dict(max_entities=128, max_events=128, entity_guids=guids))
        assert tracked['status']['run_id'] == self._run_id and not tracked['status'].get('error_code'), tracked['status']
        player = next(entry for entry in tracked['entities'] if entry['entity_guid'] == guids[0])
        controller = next(entry for entry in tracked['entities'] if entry['entity_guid'] == guids[1])
        data = dict(tracked=tracked, player=player, controller=controller, state=ParseController(controller))
        if all_entities:
            data['world'] = self._rpc.Call('gameplay.snapshot', dict(max_entities=128, max_events=128))
        self._result['checkpoints'][label] = data
        return data

    def Capture(self, label):
        status = self._rpc.Call('gameplay.status')
        result = CaptureEditorView(self._rpc, self._project, self._output, label, self._run_id, status['steps_completed'])
        self._result['captures'][label] = result

    def Freeze(self, label, mode):
        self.Move(0, 0, 180)
        before = self.Read(label + '-before', True)
        assert before['state']['mode'] == mode, before['state']
        self.Capture(label)
        self.Step(180)
        after = self.Read(label + '-after', True)
        assert after['tracked']['status']['steps_completed'] == before['tracked']['status']['steps_completed'] + 180
        assert after['state'] == before['state'] and after['state']['mode'] == mode, ('Simulation time/state advanced during a frozen UI', before, after)

        def Transforms(snapshot):
            return {entry['entity_guid']: (entry['position'], entry['scale'], entry['rotation']) for entry in snapshot['entities']}

        assert Transforms(before['world']) == Transforms(after['world']), ('Observed entities moved during paused/upgrade steps', label)
        self._result.setdefault('freeze_checks', {})[label] = dict(passed=True, actual_steps=180,
                                                                  observed_entity_count=len(before['world']['entities']),
                                                                  scope='All entities in the bounded 128-entry world snapshot plus pinned player/controller')

    def Execute(self):
        actions = [dict(name=name, type='axis1d' if name in ('MoveX', 'MoveY') else 'button')
                   for name in ('MoveX', 'MoveY', 'Dash', 'Pause', 'Confirm', 'Choice1', 'Choice2', 'Choice3')]
        started = False
        try:
            self._result['start'] = self._rpc.Call('gameplay.start', dict(scene_guid=self._authored['scene_guid'], seed=7019,
                                                                       fixed_delta_time=1 / 60, max_steps=6000, run_id=self._run_id,
                                                                       input_actions=actions))
            started = True
            assert self._result['start']['active'] and self._result['start']['play_mode'], self._result['start']
            assert self._result['start']['seed'] == 7019 and math.isclose(self._result['start']['fixed_delta_time'], 1 / 60, abs_tol=1e-8)
            self.Step(1)
            assert self.Read('action-menu')['state']['mode'] == 'menu'
            self.Press('Confirm')
            self.Step(2)
            begun = self.Read('action-start')
            assert begun['state']['mode'] == 'playing' and begun['state']['hp'] == 100 and begun['state']['level'] == 1, begun
            self.Move(1, 0, 30)
            self.Step(30)
            moved = self.Read('action-move-right')
            assert moved['player']['position'][0] > begun['player']['position'][0] + 1, 'MoveX did not move right by more than one world unit'
            self.Move(0, 1, 1)
            self.Step(1)
            dash_before = self.Read('action-dash-before')
            self.Press('Dash')
            self.Move(0, 1, 12)
            self.Step(12)
            dashed = self.Read('action-dash-after')
            assert dashed['player']['position'][1] > dash_before['player']['position'][1] + 2, 'Dash did not exceed two world units in twelve steps'
            self.Capture('action-move-dash')
            self.Press('Pause')
            self.Step(2)
            self.Freeze('pause-freeze', 'paused')
            self.Press('Pause')
            self.Step(2)
            assert self.Read('action-resumed')['state']['mode'] == 'playing'
            reached_upgrade = False
            for index in range(101):
                snapshot = self.Read(f'xp-seek-{index:03}', True)
                mode = snapshot['state']['mode']
                if mode == 'upgrade':
                    reached_upgrade = True
                    break
                assert mode == 'playing', ('Game ended before the first XP upgrade', snapshot['state'])
                if index == 100:
                    break
                player = snapshot['player']['position']
                gems = [entry for entry in snapshot['world']['entities'] if entry['name'] == 'XP']
                enemies = [entry for entry in snapshot['world']['entities'] if entry['name'] in ('Chaser', 'Bulwark')]
                targets = gems or enemies
                if targets:
                    target = min(targets, key=lambda entry: math.hypot(entry['position'][0] - player[0], entry['position'][1] - player[1]))
                    dx, dy = target['position'][0] - player[0], target['position'][1] - player[1]
                    distance = max(0.01, math.hypot(dx, dy))
                    self.Move(dx / distance, dy / distance, 30)
                else:
                    self.Move(0, 0, 30)
                self.Step(30)
            assert reached_upgrade, 'Fixed fifty-second XP-seeking budget did not reach an upgrade; thresholds were not relaxed'
            self.Freeze('upgrade-freeze', 'upgrade')
            self.Press('Choice2')
            self.Step(2)
            assert self.Read('action-upgrade-selected')['state']['mode'] == 'playing'
            self._result['assertions'] = self._rpc.Call('gameplay.assert', dict(assertions=[
                dict(type='scene_error_count', max=0), dict(type='event_occurred', event_type='dash'),
                dict(type='event_occurred', event_type='level_up'), dict(type='event_occurred', event_type='upgrade')]))
            assert self._result['assertions']['passed'], self._result['assertions']
            self.Capture('action-upgrade-selected')
            self._result['passed'] = True
        finally:
            if started:
                self._result['stop'] = self._rpc.Call('gameplay.stop', dict(cancel=False))
                assert not self._result['stop']['active'] and not self._result['stop']['play_mode'], self._result['stop']


def ValidateEditorActions(rpc, project, output, authored, result):
    assert authored['status'] == 'PASS' and authored['variant'] == 'normal' and Path(authored['project']).resolve() == project
    assert Hash(ProjectPath(project, 'project://Scripts/Neon.lua').read_bytes()) == authored['adapted_lua_sha256'], 'Authored gameplay source changed'
    initial = rpc.Call('editor.get_state')
    assert initial['editor_mode'] == 'edit' and initial['scene_guid'] == authored['scene_guid'], 'Expected the authored edit scene'
    assert not rpc.Call('gameplay.status')['active'], 'An unrelated action run is already active'
    asset_bytes = {path.relative_to(project).as_posix(): Hash(path.read_bytes()) for path in (project / 'Assets').rglob('*') if path.is_file()}
    run_id = 'M5EditorActions_' + Hash(str(output).encode('utf-8'))[:12]
    result.update(run_id=run_id, authoring_source_hash=authored['adapted_lua_sha256'], ordinary_play={}, action_layer={})
    try:
        OrdinaryEditorPlay(rpc, project, output, authored, run_id + '_ordinary', result['ordinary_play'])
        EditorActionRun(rpc, authored, project, output, run_id, result['action_layer']).Execute()
    finally:
        status = rpc.Call('gameplay.status')
        if status['active'] and status['run_id'] == run_id:
            result['cleanup_stop'] = rpc.Call('gameplay.stop', dict(cancel=False))
        state = rpc.Call('editor.get_state')
        if state['editor_mode'] == 'play':
            rpc.Call('editor.play_mode', dict(action='stop'))
        state = rpc.Call('editor.get_state')
        if state['scene_guid'] != initial['scene_guid']:
            rpc.Call('scene.open', dict(scene_path=authored['scene_uri']))
            state = rpc.Call('editor.get_state')
        assert state['editor_mode'] == 'edit' and state['scene_guid'] == initial['scene_guid'], ('Edit scene was not restored', state)
        actual = {path.relative_to(project).as_posix(): Hash(path.read_bytes()) for path in (project / 'Assets').rglob('*') if path.is_file()}
        assert actual == asset_bytes, 'Action validation saved or changed authored asset/source bytes'
        result['restored'] = dict(editor_mode=state['editor_mode'], scene_guid=state['scene_guid'], authored_asset_bytes_unchanged=True)
    result['scope'] = 'Ordinary Editor Play initialization plus fixed-step action-layer preconditions; no ordinary Player input acceptance'


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--session', type=Path, required=True)
    parser.add_argument('--fixture-root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--variant', choices=('normal', 'create-loop', 'update-loop', 'destroy-loop'), default='normal')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--validate-actions', action='store_true')
    modes.add_argument('--update-viewport-layout', action='store_true')
    parser.add_argument('--authoring-report', type=Path)
    args = parser.parse_args()
    if (args.validate_actions or args.update_viewport_layout) != bool(args.authoring_report):
        parser.error('--validate-actions or --update-viewport-layout requires --authoring-report; fresh authoring does not accept it')
    if args.update_viewport_layout:
        previous_authoring = ReadJson(args.authoring_report)
        if args.variant != 'normal' and args.variant != previous_authoring['variant']:
            parser.error('--variant must match the prior authoring report')
        args.variant = previous_authoring['variant']
    if args.validate_actions and args.variant != 'normal':
        parser.error('Controlled callback variants must never be executed by the Editor action driver')
    project_file = args.project.resolve()
    if project_file.is_dir():
        descriptors = list(project_file.glob('*.ailuproject'))
        assert len(descriptors) == 1, descriptors
        project_file = descriptors[0]
    project, fixture, output = project_file.parent, args.fixture_root.resolve(), args.output.resolve()
    assert project.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()), 'Author only a private test project'
    assert output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()), 'Evidence must stay under the task artifact root'
    assert not project.is_relative_to(fixture) and not fixture.is_relative_to(project) and not output.is_relative_to(fixture), 'Frozen root must stay separate'
    output.mkdir(parents=True, exist_ok=False)
    session = ReadJson(args.session)
    assert Path(session['project_path']).resolve() == project, 'Editor session belongs to another project'
    before = FrozenSnapshot(fixture)
    rpc = RpcClient(session, output, allow_destructive=not (args.validate_actions or args.update_viewport_layout), caller='M5PlayerDeliveryAuthoring')
    report_path = output / ('editor-actions-report.json' if args.validate_actions else 'authoring-report.json')
    mode = 'editor-actions' if args.validate_actions else 'viewport-layout-update' if args.update_viewport_layout else 'author'
    report = dict(status='FAIL', mode=mode, variant=args.variant,
                  project=str(project), project_file=str(project_file),
                  session=str(args.session.resolve()), pid=session['pid'], fixture_root=str(fixture), frozen_before=before,
                  versions={key: session.get(key) for key in ('editor_version', 'componentIdentity', 'engineIdentity')})
    try:
        methods = rpc.Call('automation.list_methods')['methods']
        required = {'asset.inspect', 'scene.save', 'scene.query_entities', 'editor.get_state', 'build.profile_roots.get'}
        if args.update_viewport_layout:
            required.add('asset.write_script')
        else:
            required |= {'asset.create', 'game.recipe.preview', 'game.recipe.apply'}
        if args.validate_actions:
            required |= {'editor.play_mode', 'editor.observe', 'gameplay.start', 'gameplay.input', 'gameplay.step', 'gameplay.snapshot',
                         'gameplay.assert', 'gameplay.capture', 'gameplay.status', 'gameplay.stop', 'render.capture_view',
                         'render.capture_view_status', 'render.capture_view_cancel', 'scene.open'}
        assert required <= {entry['name'] for entry in methods}, 'Required public authoring APIs are unavailable'
        state = rpc.Call('editor.get_state')
        assert state['editor_mode'] == 'edit', 'Authoring must not enter Play or Simulate'
        scene = rpc.Call('asset.inspect', dict(asset_guid=state['scene_guid']))
        assert scene['path'] == 'project://Scenes/Main.almap', 'Use the public Empty template startup scene'
        profile_before = ProfileState(rpc, project, scene['path'])
        if args.validate_actions:
            authored = ReadJson(args.authoring_report)
            report.update(authoring_report=str(args.authoring_report.resolve()), authoring_report_sha256=Hash(args.authoring_report.read_bytes()))
            ValidateEditorActions(rpc, project, output, authored, report)
        elif args.update_viewport_layout:
            report.update(UpdateViewportLayout(rpc, project, fixture, output, previous_authoring, args.authoring_report))
        elif args.variant == 'normal':
            report.update(AuthorNeon(rpc, project, fixture, output))
        else:
            report.update(AuthorControlledVariant(rpc, project, fixture, output, args.variant))
        report['scene'] = Inspect(rpc, scene['path'])
        report['scene_uri'] = scene['path']
        report['scene_guid'] = scene['asset_guid']
        profile_after = ProfileState(rpc, project, scene['path'])
        assert profile_before == profile_after, 'Authoring changed profile configuration'
        report['profiles_empty'] = True
        report['profiles'] = profile_after
        report['project_provenance'] = ReadJson(project_file)
        assert report['versions']['componentIdentity'] and report['versions']['engineIdentity'], 'Editor must expose actual component identities'
        report['status'] = 'PASS'
        if args.update_viewport_layout:
            report['scope'] = 'Public viewport-layout update of existing assets only; no asset recreation, gameplay rebalance or replacement creation evidence'
        elif not args.validate_actions:
            report['scope'] = 'Public content authoring only; static Verify, runtime startup and ordinary Player input remain separate'
    except Exception:
        report['failure'] = traceback.format_exc()
        raise
    finally:
        try:
            report['frozen_after'] = FrozenSnapshot(fixture)
            assert report['frozen_after'] == before, 'Frozen content changed during authoring'
            report['root_frozen'] = True
        except Exception:
            report['status'], report['frozen_failure'] = 'FAIL', traceback.format_exc()
        SaveJson(report_path, report)
    assert report['status'] == 'PASS', report
    print(json.dumps(dict(status=report['status'], variant=args.variant, scene_uri=report['scene_uri'],
                          report=str(report_path)), indent=2))


if __name__ == '__main__':
    Main()
