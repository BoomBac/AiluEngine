import ctypes
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

spec = importlib.util.spec_from_file_location('platform_runner', Path(__file__).resolve().parents[2] / 'Tools/TestPlatform/platform.py')
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)


class RunnerTests(unittest.TestCase):
    def setUp(self):
        self._root = Path(tempfile.mkdtemp(prefix='s1-runner-'))
        self.assertTrue(self._root.resolve().is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()))
        runner.kCancelled.clear()

    def Case(self, case_id, script, **changes):
        return dict(id=case_id, category='CPU', resource='Cpu', verification='VERIFIED', command=[sys.executable, '-B', '-c', script],
                    cwd='${output}', timeout_seconds=5, required_paths=[], required_targets=[], environment={},
                    oracle=dict(source='Test/TestPlatform/runner_test.py', kind='exit_code', description='Fixed test process behavior'), **changes)

    def Run(self, entry):
        return runner.RunCase(entry, {}, self._root / entry['id'])

    def test_success_failure_abnormal_and_missing_capability(self):
        os.environ['AILU_TEST_INHERITED'] = 'must-not-reach-child'
        try:
            success = self.Run(self.Case('success', "import os; print('native output'); assert 'AILU_TEST_INHERITED' not in os.environ"))
        finally:
            del os.environ['AILU_TEST_INHERITED']
        self.assertEqual(success['status'], 'PASS')
        failure = self.Run(self.Case('failure', 'raise SystemExit(7)'))
        self.assertEqual((failure['status'], failure['exit_code']), ('FAIL', 7))
        abnormal = self.Run(self.Case('abnormal', 'import os; os._exit(23)'))
        self.assertEqual((abnormal['status'], abnormal['exit_code']), ('FAIL', 23))
        entry = self.Case('missing', "raise Exception('must not execute')")
        entry['required_paths'] = [str(self._root / 'missing-sdk.dll')]
        self.assertEqual(self.Run(entry)['status'], 'SKIP')
        self.assertTrue((self._root / 'success/stdout.log').read_text().startswith('native output'))

    def test_timeout_kills_grandchild_and_preserves_timeout(self):
        marker = self._root / 'descendant-was-left-alive'
        child_script = f'import time; from pathlib import Path; time.sleep(2); Path({str(marker)!r}).write_text("alive")'
        entry = self.Case('timeout', f'import subprocess,sys,time; subprocess.Popen([sys.executable,"-c",{child_script!r}]); time.sleep(10)')
        entry['timeout_seconds'] = 0.3
        self.assertEqual(self.Run(entry)['status'], 'TIMEOUT')
        time.sleep(2.2)
        self.assertFalse(marker.exists())

    def test_success_also_cleans_abandoned_descendants(self):
        marker = self._root / 'abandoned'
        child_script = f'import time; from pathlib import Path; time.sleep(1); Path({str(marker)!r}).write_text("alive")'
        entry = self.Case('abandon', f'import subprocess,sys; subprocess.Popen([sys.executable,"-c",{child_script!r}])')
        self.assertEqual(self.Run(entry)['status'], 'PASS')
        time.sleep(1.2)
        self.assertFalse(marker.exists())

    def test_cancel_resource_and_unverified_never_skip_failure(self):
        runner.kCancelled.set()
        self.assertEqual(self.Run(self.Case('cancel', 'import time; time.sleep(10)'))['status'], 'CANCELLED')
        runner.kCancelled.clear()
        entry = self.Case('unverified', "raise Exception('must not execute')")
        entry['verification'] = 'UNVERIFIED'
        self.assertEqual(self.Run(entry)['status'], 'UNVERIFIED')
        entry = self.Case('gpu', "raise Exception('must not execute')")
        entry['resource'] = 'Gpu'
        self.assertEqual(self.Run(entry)['status'], 'WAITING_FOR_RESOURCE')

    def test_parallel_output_and_unique_runs(self):
        cases = [self.Case('a', "print('a')"), self.Case('b', "print('b')")]
        for run_id in ['one', 'two']:
            report = runner.RunSuite(cases, {}, self._root / run_id, jobs=2)
            self.assertEqual(report['status'], 'PASS')
            self.assertEqual((self._root / run_id / 'a/stdout.log').read_text().strip(), 'a')
            self.assertEqual((self._root / run_id / 'b/stdout.log').read_text().strip(), 'b')
        with self.assertRaises(FileExistsError):
            runner.RunSuite(cases, {}, self._root / 'one')

    def test_cli_dry_run_records_machine_and_does_not_execute(self):
        output = self._root / 'cli-dry'
        process = subprocess.run([sys.executable, '-B', str(Path(runner.__file__)), 'run', '--dry-run', '--output', str(output),
                                  '--tag', 'core-smoke'], capture_output=True, text=True)
        self.assertEqual(process.returncode, 0, process.stderr)
        report = json.loads((output / 'results.json').read_text())
        self.assertEqual(report['status'], 'NOT_RUN')
        self.assertTrue(report['machine']['hostname'])
        self.assertFalse((output / 'cpu.rhidevicecapssmoke').exists())

    def test_manifest_and_selection(self):
        manifest = runner.LoadManifest(runner.kDefaultManifest, Path(__file__).resolve().parents[2])
        self.assertEqual(len(manifest['cases']), 12)
        self.assertEqual({entry['category'] for entry in manifest['cases']}, runner.kCategories)
        for entry in manifest['cases']:
            for value in entry['command'] + [entry['cwd']] + entry['required_paths']:
                runner.Expand(value, {key: str(self._root) for key in runner.kVariables})
        bad_file = self._root / 'bad.json'
        for bad in [dict(manifest, schema_version=2), dict(manifest, cases=[manifest['cases'][0]] * 2),
                    dict(manifest, cases=[dict(manifest['cases'][0], command=['${unknown}'])]),
                    dict(manifest, cases=[dict(manifest['cases'][0], environment={'SECRET': 'bad'})])]:
            runner.WriteJson(bad_file, bad)
            with self.assertRaises(ValueError):
                runner.LoadManifest(bad_file)
        self.assertEqual(len(runner.SelectCases(manifest, [], ['CPU'])), 8)
        with self.assertRaises(ValueError):
            runner.SelectCases(manifest, ['unknown'], [])
        with self.assertRaises(ValueError):
            runner.Expand('${unknown}', {})


if __name__ == '__main__':
    unittest.main()
