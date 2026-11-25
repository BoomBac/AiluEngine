"""Independent, CPU-only acceptance fixtures for Asset Doctor."""
import hashlib
import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'Tools' / 'AssetDoctor'))
import asset_doctor as doctor

kEvidence = Path(os.environ['AILU_ASSET_DOCTOR_EVIDENCE'])


def Write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False), encoding='utf-8')


def HashTree(root):
    return {str(path.relative_to(root)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in root.rglob('*') if path.is_file() and not path.is_symlink()}


def Document(guid, asset_type='Ailu::Render::Material', **fields):
    return {'_header': {'_guid': guid, '_asset_type': asset_type, '_format_version': 1}, **fields}


class ScanAcceptance(unittest.TestCase):
    def setUp(self):
        self._root = kEvidence / self.id().split('.')[-1]
        self._project = self._root / 'project'
        self._engine = self._root / 'engine'
        self._engine.mkdir(parents=True, exist_ok=True)
        self._project_file = self._project / 'Fixture.ailuproject'
        Write(self._project_file, {'_file_version': 1, '_asset_directory': 'Assets', '_library_directory': 'Library'})
        Write(self._engine / 'assetdb.alasset', {'assets': []})
        Write(self._project / 'Library' / 'AssetDatabase.json', {'assets': []})
        (self._project / 'Assets').mkdir(exist_ok=True)

    def Scan(self, graph=None):
        return doctor.Scan(self._project_file, self._engine, graph)

    def test_deterministic_read_only_unicode_embedded_subasset(self):
        Write(self._project / 'Assets/鱼.alasset', Document('mesh-guid', 'Ailu::Render::Mesh',
              _embedded_materials=[{'_local_id': 'body', '_slot': 0, '_legacy_slots': [2], '_name': '鱼鳍'}], _material_identity_version=1))
        Write(self._project / 'Assets/atlas.alasset', Document('atlas-guid', 'Ailu::SpriteAtlas', _sprites=[{'_guid': 'sprite-guid'}]))
        before = HashTree(self._root)
        first, second = self.Scan(), self.Scan()
        self.assertEqual(first, second)
        self.assertEqual(before, HashTree(self._root))
        identities = {item['guid']: item for item in first['sub_assets']}
        self.assertEqual(identities['mesh-guid:EmbeddedMaterial:body']['owner_guid'], 'mesh-guid')
        self.assertEqual(identities['mesh-guid:EmbeddedMaterial:2']['identity'], 'legacy_alias')
        self.assertEqual(identities['sprite-guid']['owner_guid'], 'atlas-guid')

    def test_duplicate_missing_corrupt_and_unreadable_are_distinct(self):
        for name in ('one', 'two'):
            Write(self._project / f'Assets/{name}.alasset', Document('same-guid'))
        Write(self._project / 'Assets/no-guid.alasset', Document(''))
        bad = self._project / 'Assets/bad.alasset'
        bad.write_text('{invalid json', encoding='utf-8')
        Write(self._project / 'Library/AssetDatabase.json', {'assets': [
            {'guid': 'missing', 'path': 'project://missing.alasset', 'type': 'Material'}]})
        report = self.Scan()
        codes = {item['code'] for item in report['diagnostics']}
        self.assertTrue({'DUPLICATE_GUID', 'MISSING_GUID', 'INVALID_JSON', 'MISSING_DOCUMENT'} <= codes)
        duplicate = next(item for item in report['diagnostics'] if item['code'] == 'DUPLICATE_GUID')
        self.assertEqual(len(duplicate['sources']), 2)
        original = Path.read_text
        def Denied(path, *args, **kwargs):
            if path.name == 'one.alasset':
                raise PermissionError('fixture unreadable')
            return original(path, *args, **kwargs)
        with patch.object(Path, 'read_text', Denied):
            self.assertIn('UNREADABLE_FILE', {item['code'] for item in self.Scan()['diagnostics']})

    def test_path_escape_and_empty_project(self):
        empty = self.Scan()
        self.assertEqual(empty['assets'], [])
        Write(self._project_file, {'_asset_directory': '../outside', '_library_directory': 'Library'})
        with self.assertRaises(doctor.InputError):
            self.Scan()
        Write(self._project_file, {'_asset_directory': 'C:\\outside', '_library_directory': 'Library'})
        with self.assertRaises(doctor.InputError):
            self.Scan()

    def test_graph_v1_preserves_typed_reference_and_coverage(self):
        Write(self._project / 'Assets/one.alasset', Document('source'))
        graph = self._root / 'build-graph.json'
        Write(graph, {'version': 1, 'profile': 'fixture', 'graphHash': 'fixed', 'nodes': [
            {'guid': 'source', 'path': 'project://one.alasset', 'type': 'Material', 'domain': 'project',
             'packageRequired': True, 'buildInputs': [], 'subAssets': [], 'embeddedMaterials': [],
             'references': [{'guid': 'target', 'ownerGuid': '', 'kind': 'runtime_required', 'origin': 'Fixture.Field'}]}]})
        report = self.Scan(graph)
        self.assertEqual(report['graph']['references'][0]['origin'], 'Fixture.Field')
        self.assertEqual(report['graph']['references'][0]['kind'], 'runtime_required')
        self.assertIsNone(report['graph']['roots'])
        self.assertTrue(report['coverage_gaps'])
        Write(graph, {'version': 99, 'nodes': []})
        self.assertIn('UNSUPPORTED_GRAPH_SCHEMA', {item['code'] for item in self.Scan(graph)['diagnostics']})

    def test_directory_link_is_rejected(self):
        outside = self._root / 'outside'
        outside.mkdir(exist_ok=True)
        Write(outside / 'escape.alasset', Document('escaped'))
        link = self._project / 'Assets/link'
        import subprocess
        subprocess.run(['cmd', '/c', 'mklink', '/J', str(link), str(outside)], check=True, capture_output=True)
        report = self.Scan()
        self.assertNotIn('escaped', {item['guid'] for item in report['assets']})
        self.assertIn('UNSAFE_PATH', {item['code'] for item in report['diagnostics']})


if __name__ == '__main__':
    unittest.main(verbosity=2)

