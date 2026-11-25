"""Prepare only S4 task-owned Editor fixtures; no user project/config lookup."""
import json
from pathlib import Path
import sys
sys.dont_write_bytecode = True
suite = Path(sys.argv[1])
manifest = json.loads((suite / 'tasks/s4.json').read_text(encoding='utf-8-sig'))
project = Path(manifest['project'])
evidence = Path(sys.argv[2])
evidence.mkdir(parents=True, exist_ok=False)
engine = evidence / 'scanner-engine'
engine.mkdir()
def Write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')
guid_a, guid_b, healthy = '30000000-0000-0000-0000-000000000001', '30000000-0000-0000-0000-000000000002', '30000000-0000-0000-0000-000000000003'
def Asset(guid, dependencies=()):
    return {'_header': {'_format_version': 1, '_guid': guid, '_asset_type': 'Ailu::Render::Material', '_asset_name': guid,
                        '_dependencies': [{'_guid': target, '_type': kind} for target, kind in dependencies]}, '_shader_guid': ''}
fixture = project / 'Assets/AssetDoctorFixture'
Write(fixture / 'a.alasset', Asset(guid_a, [(guid_b, 'kRuntime')]))
Write(fixture / 'b.alasset', Asset(guid_b, [(guid_a, 'kBuild')]))
Write(fixture / 'healthy.alasset', Asset(healthy, [(guid_b, 'kRuntime')]))
Write(fixture / 'duplicate.alasset', Asset(guid_a))
Write(fixture / '鱼鳍.alasset', Asset('unicode-fish'))
for index in range(30):
    Write(fixture / f'bad-{index:02}.alasset', Asset(''))
(fixture / 'corrupt.alasset').write_text('{broken', encoding='utf-8')
Write(project / 'Library/AssetDatabase.json', {'assets': [{'guid': guid, 'path': 'project://AssetDoctorFixture/' + name + '.alasset',
      'type': 'Ailu::Render::Material'} for guid, name in [(guid_a,'a'),(guid_b,'b'),(healthy,'healthy')]]})
scene = json.loads((Path(__file__).resolve().parents[2] / 'Player/RuntimeFixtures/minimal_scene.almap').read_text(encoding='utf-8-sig'))
scene['_header']['_guid'] = '30000000-0000-0000-0000-000000000099'
scene['_header']['_asset_name'] = 'AssetDoctorEmpty'
Write(fixture / 'main.alasset', scene)
project_file = project / 'Peripheral.ailuproject'
descriptor = json.loads(project_file.read_text(encoding='utf-8-sig'))
descriptor['_startup_scene'] = 'project://AssetDoctorFixture/main.alasset'
Write(project_file, descriptor)
database = json.loads((project / 'Library/AssetDatabase.json').read_text(encoding='utf-8-sig'))
database['assets'].append({'guid': '30000000-0000-0000-0000-000000000099', 'path': 'project://AssetDoctorFixture/main.alasset', 'type': scene['_header']['_asset_type']})
Write(project / 'Library/AssetDatabase.json', database)
Write(engine / 'assetdb.alasset', {'assets': []})
# A fixed producer-shaped offline fixture; M1 already verified the adapter against real native producer output.
nodes = []
for guid, target, kind, filename in [(guid_a,guid_b,'runtime_required','a'),(guid_b,guid_a,'build_input','b'),(healthy,guid_b,'optional_runtime','healthy')]:
    nodes.append({'guid': guid, 'domain': 'project', 'type': 'Ailu::Render::Material', 'path': 'project://AssetDoctorFixture/' + filename + '.alasset',
                  'packageRequired': True, 'buildInputs': [], 'subAssets': [], 'embeddedMaterials': [],
                  'references': [{'guid': target, 'ownerGuid': '', 'kind': kind, 'origin': 'Fixture.Header'}]})
Write(evidence / 'build-graph.json', {'version': 1, 'profile': 'fixed_panel_fixture', 'graphHash': 'fixture-only', 'nodes': nodes})
Write(evidence / 'fixture.json', {'project_file': str(project / 'Peripheral.ailuproject'), 'scanner_engine': str(engine),
      'graph': str(evidence / 'build-graph.json'), 'guid_a': guid_a, 'guid_b': guid_b, 'healthy_guid': healthy,
      'expected_rules': ['DUPLICATE_GUID', 'MISSING_GUID', 'INVALID_JSON', 'REFERENCE_CYCLE'],
      'expected_edges': 3, 'typed_graph_provenance': 'fixed offline fixture, not a new Cook or native graph producer claim'})
print((evidence / 'fixture.json').read_text(encoding='utf-8'))
