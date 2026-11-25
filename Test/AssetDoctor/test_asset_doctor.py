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
        try:
            report = self.Scan()
        finally:
            link.rmdir()
        self.assertNotIn('escaped', {item['guid'] for item in report['assets']})
        self.assertIn('UNSAFE_PATH', {item['code'] for item in report['diagnostics']})


    def test_malformed_metadata_and_duplicate_local_identity(self):
        Write(self._project / 'Assets/mesh.alasset', Document('mesh', 'Ailu::Render::Mesh', _embedded_materials=None))
        Write(self._project / 'Assets/atlas.alasset', Document('atlas', 'Ailu::SpriteAtlas', _sprites=[{'_guid': 'dup'}, {'_guid': 'dup'}]))
        self.assertTrue({'INVALID_METADATA', 'DUPLICATE_SUBASSET_IDENTITY'} <= {item['code'] for item in self.Scan()['diagnostics']})
        Write(self._project / 'Assets/mesh.alasset', Document('mesh', 'Ailu::Render::Mesh',
              _embedded_materials=[{'_local_id': '0', '_slot': 0, '_legacy_slots': None}]))
        report = self.Scan()
        self.assertEqual(sum(item['code'] == 'DUPLICATE_SUBASSET_IDENTITY' for item in report['diagnostics']), 1)
        Write(self._project / 'Assets/atlas.alasset', Document('atlas', 'Ailu::SpriteAtlas', _sprites=42))
        self.assertIn('INVALID_METADATA', {item['code'] for item in self.Scan()['diagnostics']})

    def test_ancestor_junction_rejected(self):
        import subprocess
        link = self._root / 'project-alias'
        subprocess.run(['cmd', '/c', 'mklink', '/J', str(link), str(self._project)], check=True, capture_output=True)
        try:
            with self.assertRaises(doctor.InputError):
                doctor.Scan(link / 'Fixture.ailuproject', self._engine)
        finally:
            link.rmdir()
        engine_parent = self._root / 'engine-parent'
        engine_parent.mkdir()
        (engine_parent / 'assets').mkdir()
        engine_link = self._root / 'engine-alias'
        subprocess.run(['cmd', '/c', 'mklink', '/J', str(engine_link), str(engine_parent)], check=True, capture_output=True)
        try:
            with self.assertRaises(doctor.InputError):
                doctor.Scan(self._project_file, engine_link / 'assets')
        finally:
            engine_link.rmdir()

    def test_diagnostics_graph_chain_types_owner_and_unused(self):
        Write(self._project / 'Assets/source.alasset', Document('source'))
        Write(self._project / 'Assets/shared.alasset', Document('shared', 'Ailu::SpriteAtlas', _sprites=[{'_guid': 'sub'}]))
        Write(self._project / 'Assets/unused.alasset', Document('unused'))
        graph = self._root / 'graph.json'
        def Node(guid, references):
            return {'guid': guid, 'references': references}
        def Edge(guid, kind='runtime_required', owner=''):
            return {'guid': guid, 'ownerGuid': owner, 'kind': kind, 'origin': 'Fixture.' + guid}
        Write(graph, {'version': 1, 'nodes': [Node('source', [Edge('sub', owner='shared'), Edge('missing', 'optional_runtime')]),
                                             Node('shared', [Edge('source', 'build_input')])]})
        dependency = self._root / 'dependency-report.json'
        Write(dependency, {'version': 1, 'success': False, 'diagnostics': [{'code': 'DYNAMIC_REFERENCE', 'severity': 'warning',
              'source': 'fixture.lua', 'assetGuid': 'source', 'referenceChain': ['source'], 'message': 'dynamic path'}]})
        scan = self.Scan(graph)
        report = doctor.Diagnose(scan, dependency)
        self.assertEqual(doctor.ReferenceChain(report, 'source', 'shared'), ['source', 'shared'])
        self.assertIsNone(doctor.ReferenceChain(report, 'source', 'unreachable'))
        self.assertEqual({edge['kind'] for edges in report['forward'].values() for edge in edges},
                         {'runtime_required', 'build_input', 'optional_runtime'})
        self.assertEqual(report['reverse']['shared'][0]['guid'], 'sub')
        rules = {item['rule_id'] for item in report['diagnostics']}
        self.assertTrue({'REFERENCE_CYCLE', 'MISSING_REFERENCE', 'BUILD_GRAPH.DYNAMIC_REFERENCE'} <= rules)
        self.assertTrue(all({'rule_id', 'severity', 'evidence', 'confidence'} <= item.keys() for item in report['diagnostics']))
        self.assertFalse(report['unused_candidates'][0]['safe_to_delete'])
        self.assertEqual(scan, self.Scan(graph))
        self.assertEqual(report, doctor.Diagnose(scan, dependency))

    def test_long_reference_chain_is_iterative(self):
        graph = self._root / 'deep.json'
        count = 1500
        nodes = [{'guid': str(index), 'references': [{'guid': str((index + 1) % count), 'ownerGuid': '',
                  'kind': 'runtime_required', 'origin': 'next'}]} for index in range(count)]
        Write(graph, {'version': 1, 'nodes': nodes})
        report = doctor.Diagnose(self.Scan(graph))
        self.assertEqual(len(doctor.ReferenceChain(report, '0', str(count - 1))), count)
        self.assertIn('REFERENCE_CYCLE', {item['rule_id'] for item in report['diagnostics']})


    def test_cloud_tags_are_storage_not_path_aliases(self):
        from types import SimpleNamespace
        cloud = SimpleNamespace(st_file_attributes=1024, st_reparse_tag=0x9000601a)
        junction = SimpleNamespace(st_file_attributes=1024, st_reparse_tag=0xa0000003)
        with patch.object(Path, 'lstat', return_value=cloud):
            self.assertFalse(doctor.IsLink(self._project))
        with patch.object(Path, 'lstat', return_value=junction):
            self.assertTrue(doctor.IsLink(self._project))

    def test_invalid_database_uri_header_and_dependency_metadata(self):
        asset = Document('document-guid')
        asset['_header']['_dependencies'] = None
        Write(self._project / 'Assets/one.alasset', asset)
        Write(self._project / 'Library/AssetDatabase.json', {'assets': [
            {'guid': 'database-guid', 'path': 'project://one.alasset', 'type': 'WrongType'},
            {'guid': 'bad', 'path': 'project://../escape.alasset', 'type': 'Material'}]})
        report = doctor.Diagnose(self.Scan())
        self.assertTrue({'INVALID_URI', 'HEADER_MISMATCH', 'INVALID_METADATA'} <= {item['rule_id'] for item in report['diagnostics']})


    def test_disk_bytes_hardlinks_cache_and_reports(self):
        Write(self._project / 'Assets/asset.alasset', Document('one'))
        payload = self._project / 'Assets/shared.bin'
        payload.write_bytes(b'12345678901')
        os.link(payload, self._project / 'Assets/alias.bin')
        cache = self._project / 'Library/Artifacts/aa'
        cache.mkdir(parents=True)
        (cache / 'unindexed.bin').write_bytes(b'cache')
        artifact, package = self._root / 'artifact', self._root / 'package'
        artifact.mkdir()
        package.mkdir()
        (artifact / 'derived.bin').write_bytes(b'abc')
        (package / 'payload.bin').write_bytes(b'1234567')
        before = HashTree(self._project), HashTree(self._engine), HashTree(artifact), HashTree(package)
        analyzed = doctor.Diagnose(self.Scan())
        report = doctor.DiskUsage(analyzed, artifact, package)
        repeated = doctor.DiskUsage(analyzed, artifact, package)
        self.assertEqual(report, repeated)
        totals = report['disk']['aggregates']['category']
        expected_source = sum(path.stat().st_size for path in (self._project / 'Assets').rglob('*') if path.is_file())
        self.assertEqual(totals['project_source']['logical_bytes'], expected_source)
        self.assertEqual(totals['project_source']['unique_bytes'], expected_source - 11)
        self.assertEqual(totals['artifact']['logical_bytes'], 3)
        self.assertEqual(totals['package']['logical_bytes'], 7)
        self.assertEqual(totals['cache']['logical_bytes'], 5)
        self.assertEqual(report['disk']['unique_bytes'], sum(value['unique_bytes'] for value in totals.values() if value))
        shared = [item for item in report['disk']['files'] if item['shared_hardlink']]
        self.assertEqual(len(shared), 2)
        self.assertTrue(all(item['exclusive_bytes'] is None for item in shared))
        self.assertIsNone(report['disk']['orphan_cache_candidates'])
        self.assertEqual(before, (HashTree(self._project), HashTree(self._engine), HashTree(artifact), HashTree(package)))
        first = doctor.WriteReports(report, self._root / 'output-one')
        second = doctor.WriteReports(report, self._root / 'output-two')
        self.assertEqual(first[0].read_bytes(), second[0].read_bytes())
        self.assertEqual(first[1].read_bytes(), second[1].read_bytes())
        self.assertIn('file:///', first[1].read_text(encoding='utf-8'))
        with self.assertRaises(doctor.InputError):
            doctor.WriteReports(report, self._project / 'Assets/reports')
        with self.assertRaises(doctor.InputError):
            doctor.WriteReports(report, self._root / 'output-one')

    def test_missing_disk_roots_and_unsafe_overlap_are_unavailable(self):
        report = doctor.DiskUsage(doctor.Diagnose(self.Scan()))
        self.assertIsNone(report['disk']['aggregates']['category']['package'])
        self.assertFalse(report['disk']['complete'])
        self.assertIsNone(report['disk']['unique_bytes'])
        self.assertIn('MISSING_DIRECTORY', {item['rule_id'] for item in report['diagnostics']})
        with self.assertRaises(doctor.InputError):
            doctor.DiskUsage(doctor.Diagnose(self.Scan()), self._project / 'Assets')


    def test_cli_all_commands_real_fixtures_and_project_switch(self):
        import subprocess
        script = Path(doctor.__file__).resolve()
        Write(self._project / 'Assets/鱼.alasset', Document('first-project'))
        (self._project / 'Library/Artifacts').mkdir()
        prefix = [sys.executable, '-B', str(script)]
        inputs = ['--project', str(self._project_file), '--engine-root', str(self._engine)]
        before = HashTree(self._project), HashTree(self._engine)
        results = {}
        for command in ('list', 'scan', 'graph', 'report'):
            args = prefix + [command] + inputs
            if command == 'report':
                args += ['--output', str(self._root / 'cli-reports')]
            result = subprocess.run(args, capture_output=True, text=True, encoding='utf-8')
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            results[command] = json.loads(result.stdout)
        self.assertEqual(results['list']['assets'][0]['guid'], 'first-project')
        second = self._root / 'second'
        Write(second / 'Other.ailuproject', {'_file_version': 1})
        Write(second / 'Library/AssetDatabase.json', {'assets': []})
        Write(second / 'Assets/other.alasset', Document('second-project'))
        switched = subprocess.run(prefix + ['list', '--project', str(second / 'Other.ailuproject'), '--engine-root', str(self._engine)],
                                  capture_output=True, text=True, encoding='utf-8')
        self.assertEqual(switched.returncode, 0, switched.stderr)
        self.assertEqual(json.loads(switched.stdout)['assets'][0]['guid'], 'second-project')
        self.assertEqual(before, (HashTree(self._project), HashTree(self._engine)))
        self.assertTrue(Path(results['report']['html']).is_file())
        missing = subprocess.run(prefix + ['scan', '--engine-root', str(self._engine)], capture_output=True)
        self.assertEqual(missing.returncode, 2)
        invalid = subprocess.run(prefix + ['scan', '--project', str(second / 'missing.ailuproject'), '--engine-root', str(self._engine)], capture_output=True)
        self.assertEqual(invalid.returncode, 2)
        Write(self._project / 'Assets/broken.alasset', {'_header': {}})
        failed = subprocess.run(prefix + ['scan'] + inputs, capture_output=True)
        self.assertEqual(failed.returncode, 1)

    def test_cli_cancellation_and_html_escaping(self):
        from contextlib import redirect_stderr
        from io import StringIO
        with patch.object(doctor, 'Scan', side_effect=KeyboardInterrupt), redirect_stderr(StringIO()) as captured:
            code = doctor.Main(['scan', '--project', str(self._project_file), '--engine-root', str(self._engine)])
        self.assertEqual(code, 130)
        self.assertEqual(json.loads(captured.getvalue())['kind'], 'cancelled')
        report = doctor.Diagnose(self.Scan())
        report['diagnostics'].append(doctor.Finding('<script>alert(1)</script>', 'error', {'source': '<img src=x onerror=1>'}))
        paths = doctor.WriteReports(report, self._root / 'escaped-html')
        page = paths[1].read_text(encoding='utf-8')
        self.assertNotIn('<script>', page)
        self.assertIn('&lt;script&gt;', page)


    def test_report_rejects_real_dangling_symlinks_and_existing_directory(self):
        report = doctor.Diagnose(self.Scan())
        before = HashTree(self._project), HashTree(self._engine)
        output = self._root / 'existing-output'
        output.mkdir()
        json_link, html_link = output / 'asset-doctor.json', output / 'asset-doctor.html'
        json_target, html_target = self._project / 'injected.json', self._engine / 'injected.html'
        try:
            os.symlink(json_target, json_link)
            os.symlink(html_target, html_link)
            self.assertFalse(json_link.exists())
            self.assertTrue(json_link.is_symlink())
            # Exercise exclusive OS creation independently of the directory/lstat preflight.
            with self.assertRaises(FileExistsError):
                doctor.CreateReportFile(json_link)
            with self.assertRaises(FileExistsError):
                doctor.CreateReportFile(html_link)
            with self.assertRaises(doctor.InputError):
                doctor.WriteReports(report, output)
            self.assertFalse(json_target.exists())
            self.assertFalse(html_target.exists())
        finally:
            for link in (json_link, html_link):
                if link.is_symlink():
                    link.unlink()
        self.assertEqual(before, (HashTree(self._project), HashTree(self._engine)))
        with self.assertRaises(doctor.InputError):
            doctor.WriteReports(report, output)

    def test_report_exclusive_create_rejects_link_inserted_after_mkdir(self):
        report = doctor.Diagnose(self.Scan())
        original = Path.mkdir
        before = HashTree(self._project), HashTree(self._engine)
        for name in ('asset-doctor.json', 'asset-doctor.html'):
            output = self._root / ('race-' + name)
            target = self._project / ('injected-' + name)
            link = output / name
            inserted = []
            def Insert(path, *args, **kwargs):
                original(path, *args, **kwargs)
                if path == output:
                    os.symlink(target, link)
                    inserted.append(str(link))
            try:
                with patch.object(Path, 'mkdir', Insert), self.assertRaises(doctor.InputError):
                    doctor.WriteReports(report, output)
                self.assertEqual(inserted, [str(link)])
                self.assertTrue(link.is_symlink())
                self.assertFalse(target.exists())
            finally:
                if link.is_symlink():
                    link.unlink()
        self.assertEqual(before, (HashTree(self._project), HashTree(self._engine)))


    def test_report_handle_transfer_failures_release_owned_resources(self):
        import ctypes
        from ctypes import wintypes
        import msvcrt
        captured = []
        def FailTransfer(handle, flags):
            captured.append(handle)
            raise OSError('fixture fd transfer failure')
        with patch.object(msvcrt, 'open_osfhandle', FailTransfer), self.assertRaises(OSError):
            doctor.CreateReportFile(self._root / 'handle-transfer-failed.json')
        self.assertEqual(len(captured), 1)
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        query = kernel.GetHandleInformation
        query.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
        query.restype = wintypes.BOOL
        flags = wintypes.DWORD()
        self.assertFalse(query(captured[0], ctypes.byref(flags)))
        self.assertEqual(ctypes.get_last_error(), 6)  # ERROR_INVALID_HANDLE: failed transfer handle was closed.
        descriptors = []
        original = msvcrt.open_osfhandle
        def CaptureDescriptor(handle, flags):
            descriptor = original(handle, flags)
            descriptors.append(descriptor)
            return descriptor
        with patch.object(msvcrt, 'open_osfhandle', CaptureDescriptor), patch.object(os, 'fdopen', side_effect=OSError('stream failure')):
            with self.assertRaises(OSError):
                doctor.CreateReportFile(self._root / 'stream-transfer-failed.json')
        with self.assertRaises(OSError):
            os.fstat(descriptors[0])


if __name__ == '__main__':
    unittest.main(verbosity=2)

