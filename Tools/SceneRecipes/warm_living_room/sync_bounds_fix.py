"""Apply only the reviewed bounds fix to the isolated Editor checkout, preserving its other dirty changes."""
from pathlib import Path
import subprocess
import hashlib
import json

workspace=Path(__file__).resolve().parents[3]
target=Path('C:/Users/BoomBac/.codex/worktrees/editor-content-authoring/AiluEngine')
evidence=Path('F:/AiluEngine/TestArtifacts/fbx_submesh_bounds_20261203/isolated_before')
relative='Engine/Src/Framework/Parser/FbxParser.cpp'
start='    void FbxParser::GenerateIndexdMesh('
end='    static Vector3f AxisToVector('
def region(text):
    return text[text.index(start):text.index(end)]
baseline=subprocess.check_output(['git','show',f'HEAD:{relative}'],cwd=workspace).decode('utf8')
old=(target/relative).read_text(encoding='utf8')
fixed=(workspace/relative).read_text(encoding='utf8')
if region(old)!=region(baseline):
    raise RuntimeError('Isolated deduplication function has additional changes; refusing to overwrite')
changes={relative:old.replace(region(old),region(fixed),1)}
version_path='Engine/Inc/Assets/AssetArtifact.h'
version=(target/version_path).read_text(encoding='utf8')
needle='inline constexpr u32 kMeshImporterVersion = 4u;'
if version.count(needle)!=1:
    raise RuntimeError('Unexpected isolated importer version')
changes[version_path]=version.replace(needle,'inline constexpr u32 kMeshImporterVersion = 6u;')
cmake_path='Test/CMakeLists.txt'
cmake=(target/cmake_path).read_text(encoding='utf8')
if 'FbxSubmeshBoundsSmoke' in cmake:
    raise RuntimeError('Target already exists')
changes[cmake_path]=cmake+'''
add_executable(FbxSubmeshBoundsSmoke FbxSubmeshBoundsSmoke.cpp)
ailu_configure_test_target(FbxSubmeshBoundsSmoke)
target_link_libraries(FbxSubmeshBoundsSmoke PRIVATE Engine)
add_custom_command(TARGET FbxSubmeshBoundsSmoke POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:FbxSubmeshBoundsSmoke>"
    VERBATIM)
'''
test='Test/FbxSubmeshBoundsSmoke.cpp'
if (target/test).exists():
    raise RuntimeError('Regression source already exists')
changes[test]=(workspace/test).read_text(encoding='utf8')
manifest=[]
for name,text in changes.items():
    path=target/name
    before=path.read_bytes() if path.exists() else b''
    if path.exists():
        backup=evidence/name
        backup.parent.mkdir(parents=True,exist_ok=True)
        backup.write_bytes(before)
    newline='\r\n' if b'\r\n' in before else '\n'
    after=text.replace('\n',newline).encode('utf8')
    path.write_bytes(after)
    manifest.append(dict(path=name,before_sha256=hashlib.sha256(before).hexdigest(),after_sha256=hashlib.sha256(after).hexdigest()))
(evidence/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf8')
print('Applied bounds fix to isolated Editor checkout; existing function matched primary HEAD exactly.')
