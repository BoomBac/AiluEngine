"""Validate frozen external IRON ROOM inputs and prepare a fresh, editable relative-mouse Player QA project."""

import sys
sys.dont_write_bytecode = True

import argparse
from pathlib import Path
import shutil

from PlayerDeliverySmoke import Fingerprint, RejectLinks, SaveJson


kDefaultFixture = Path('F:/AiluEngine/TestArtifacts/LuaRoomFPS/20261129-001/project')
kAdaptedLuaSha256 = '5e6c0fac3ea76114ecfcb79773d41fa523f2f1713ba10656f7a72f1e909e13cb'
kInputs = {
    'Assets/Input/Room.alasset': 'af42b9dad27cc1cc1c97ecab62d9dee817f9b3dd05ae78c009d883da9128f479',
    'Assets/Materials/Cover.alasset': '75455a69a47fb5f3ca58c01bd6caa97fdf2de630347cf22c2fdd7141fb952ad3',
    'Assets/Materials/Dark.alasset': '8da5c9171e183e4baa81837618623499b76f484238128db91000fc98fbe5b1eb',
    'Assets/Materials/Floor.alasset': '1cc11ca5312f9e47330c6e97243c671514fb462403b6b587a1416887ba80dbd4',
    'Assets/Materials/Light.alasset': 'a4fbf1fbdd705536b50c4ae7896e8c45c3f67af39fb438784686a844317933e4',
    'Assets/Materials/Robot.alasset': '2ed461debaef7259e96e8c12cae2d3c83689a42d7c373f37f56136ffd77cc7a6',
    'Assets/Materials/Steel.alasset': '1d37a4100dd4295d22d8b580873b13d1b31096a6f63cea3bd9f803dcbdef4a77',
    'Assets/Scenes/Room.almap': '9e6aba2ac321308cad7dfb9e3319c0b5208b814d6e646643ce21196032d1ced1',
    'Assets/Scripts/Room.alasset': '36d60ec7dfbc7cd3a9ac098001050005c5368637efb0c2cce62ae4787146471e',
    'Assets/Scripts/Room.lua': '765ab2908f67b3787e397fd42a9140519995d415b1d4414ebd77719f57247470',
    'Assets/UI/HUD.alasset': '5e3609ac605f0a0785902c0d9cee938944e69f7404682d81dbacd3842d246711',
    'Config/BuildProfiles.json': 'e07fcec5d189e2a936511f961186b40ef36951485e204b791b4cb0f0d58f0b20',
    'Config/ProjectSettings.json': '15584ab1968735cfe0ec963eeeafd0c2a53ff73d103af910609453d50e912152',
    'Library/AssetDatabase.json': 'bd487ba14715c7d87671d4541e7679129be23e95f148969403f0e7deeec8b358',
    'Room.ailuproject': '883e3bac9742b68f5e3df2e2f30bb9d82f7fbeb1823fe3d4e8e98c357e7004ed',
}


def AdaptLua(source):
    def Replace(old, new):
        nonlocal source
        assert source.count(old) == 1, ('Frozen Lua transformation marker changed', old)
        source = source.replace(old, new)

    Replace('function Room:Reset()', 'function Room:Reset()\n    input:set_relative_mouse_mode(false)')
    Replace("then self.state='paused';self:Notice('PAUSED - ENTER resumes')",
            "then input:set_relative_mouse_mode(false);self.state='paused';self:Notice('PAUSED - ENTER resumes')")
    Replace("then self.state='playing';self.skip_look=3;self:Notice('ENGAGED')",
            "then\n"
            '        local relative_from=self.state\n'
            "        local relative_before_x,relative_before_y=input:axis('LookX'),input:axis('LookY')\n"
            "        self.state='playing'\n"
            '        local relative_ok=input:set_relative_mouse_mode(true)\n'
            "        local relative_after_x,relative_after_y=input:axis('LookX'),input:axis('LookY')\n"
            "        gameplay.emit_event('room_relative_transition',string.format(\n"
            "            'ROOM_RELATIVE_TRANSITION from=%s frame=%d before_x=%.5f before_y=%.5f after_x=%.5f after_y=%.5f ok=%s active=%s requested=%s',\n"
            '            relative_from,(self.qa_frame or 0)+1,relative_before_x,relative_before_y,relative_after_x,relative_after_y,\n'
            '            tostring(relative_ok),tostring(input:is_relative_mouse_mode()),tostring(input:is_relative_mouse_mode_requested())))\n'
            "        self:Notice('ENGAGED')")
    Replace('        if self.skip_look>0 then mx,my=0,0;self.skip_look=self.skip_look-1 end',
            '        -- No sample-side look skip: engine activation-frame suppression is under test.')
    Replace('    local sy,cy=math.sin(self.yaw*.5),math.cos(self.yaw*.5)',
            "    if self.state~='playing' and input:is_relative_mouse_mode_requested() then input:set_relative_mouse_mode(false) end\n"
            '    self.qa_frame=(self.qa_frame or 0)+1\n'
            "    gameplay.emit_event('room_qa',string.format('ROOM_QA frame=%d state=%s active=%s requested=%s mx=%.5f my=%.5f "
            "yaw=%.8f pitch=%.8f x=%.4f z=%.4f',self.qa_frame,self.state,tostring(input:is_relative_mouse_mode()),"
            "tostring(input:is_relative_mouse_mode_requested()),input:axis('LookX'),input:axis('LookY'),self.yaw,self.pitch,self.x,self.z))\n"
            '    local sy,cy=math.sin(self.yaw*.5),math.cos(self.yaw*.5)')
    Replace('return Room', 'function Room:on_destroy()\n    input:set_relative_mouse_mode(false)\nend\nreturn Room')
    return source.encode('utf-8')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixture', type=Path, default=kDefaultFixture)
    parser.add_argument('--output', type=Path, required=True, help='Fresh preparation directory under F:/AiluEngine/TestArtifacts')
    parser.add_argument('--project-name', default='project', choices=('project', 'project-v2'))
    args = parser.parse_args()
    fixture, output = args.fixture.resolve(strict=True), args.output.resolve()
    RejectLinks(fixture)
    RejectLinks(output)
    assert output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()) and not output.exists(), 'Use a fresh artifact directory'
    actual = {path.relative_to(fixture).as_posix() for name in ('Assets', 'Config') for path in (fixture / name).rglob('*') if path.is_file()}
    expected = {name for name in kInputs if name.startswith(('Assets/', 'Config/'))}
    assert actual == expected, ('Frozen input file set changed', actual ^ expected)
    for relative, expected_sha in kInputs.items():
        path = fixture / relative
        RejectLinks(path)
        assert Fingerprint(path) == expected_sha, ('Frozen input bytes changed', relative)
    project = output / args.project_name
    for relative in kInputs:
        destination = project / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(fixture / relative, destination)
    lua = project / 'Assets/Scripts/Room.lua'
    lua.write_bytes(AdaptLua(lua.read_bytes().decode('utf-8-sig')))
    assert Fingerprint(lua) == kAdaptedLuaSha256, 'Adapted Lua differs from the accepted QA fixture bytes'
    SaveJson(output / 'preparation.json', dict(schema_version=1, status='PASS', fixture=str(fixture), inputs_sha256=kInputs,
                                             project=str(project / 'Room.ailuproject'), startup_scene='project://Scenes/Room.almap',
                                             adapted_lua_sha256=kAdaptedLuaSha256, cache_copied=False, runtime_started=False))
    print(project / 'Room.ailuproject')


if __name__ == '__main__':
    Main()
