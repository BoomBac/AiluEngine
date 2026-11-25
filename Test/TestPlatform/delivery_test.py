import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('runner', Path(__file__).resolve().parents[2] / 'Tools/TestPlatform/platform.py')
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class DeliveryTests(unittest.TestCase):
    def setUp(self):
        self._root = Path(tempfile.mkdtemp(prefix='s1-fragments-'))
        self._worktree = Path(__file__).resolve().parents[2]
        self._manifest = runner.LoadManifest(runner.kDefaultManifest, self._worktree)

    def test_quick_full_profiles_and_unknown_profile(self):
        profiles = self._worktree / 'Tools/TestPlatform/profiles.json'
        quick, resource = runner.ApplyProfile(self._manifest['cases'], profiles, 'quick')
        self.assertEqual((len(quick), resource), (4, 'Cpu'))
        full, resource = runner.ApplyProfile(self._manifest['cases'], profiles, 'full')
        self.assertEqual((len(full), resource), (12, 'Desktop'))
        self.assertTrue(any(entry['verification'] == 'UNVERIFIED' for entry in full))
        with self.assertRaises(ValueError):
            runner.ApplyProfile(full, profiles, 'missing')

    def test_s2_s4_s7_fragments_without_task_dependency(self):
        fragments = []
        for namespace in ('s2', 's4', 's7'):
            entry = dict(self._manifest['cases'][0], id=namespace + '.simulated')
            file = self._root / (namespace + '.json')
            runner.WriteJson(file, dict(schema_version=1, namespace=namespace, cases=[entry]))
            fragments.append(file)
        merged = runner.MergeFragments(self._manifest, fragments, self._worktree)
        self.assertEqual(len(merged['cases']), 15)
        with self.assertRaises(ValueError):
            runner.MergeFragments(self._manifest, fragments + [fragments[0]])
        fragment = json.loads(fragments[0].read_text())
        fragment['cases'][0]['id'] = 's4.not-owned'
        runner.WriteJson(fragments[0], fragment)
        with self.assertRaises(ValueError):
            runner.MergeFragments(self._manifest, fragments)

    def test_ci_draft_is_valid_yaml_json_subset_and_only_unit_commands(self):
        file = self._worktree / 'Tools/TestPlatform/ci-workflow.yaml'
        workflow = json.loads(file.read_text(encoding='utf-8-sig'))
        job = workflow['jobs']['unit']
        self.assertIn('Windows', job['runs-on'])
        self.assertIn('ailu-test-artifacts', job['runs-on'])
        script = job['steps'][1]['run']
        self.assertIn('unittest discover', script)
        self.assertIn('F:/AiluEngine/TestArtifacts', script)
        self.assertNotIn('cmake', script)
        self.assertNotIn('pip', script)
        self.assertNotIn('Editor.exe', script)


if __name__ == '__main__':
    unittest.main()
