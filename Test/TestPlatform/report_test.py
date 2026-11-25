import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('report', Path(__file__).resolve().parents[2] / 'Tools/TestPlatform/report.py')
report = importlib.util.module_from_spec(spec)
spec.loader.exec_module(report)


class ReportTests(unittest.TestCase):
    def setUp(self):
        self._root = Path(tempfile.mkdtemp(prefix='s1-report-'))
        self.assertTrue(self._root.resolve().is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()))

    def Fixture(self, name, cases):
        directory = self._root / name
        directory.mkdir()
        file = directory / 'results.json'
        file.write_text(json.dumps(dict(schema_version=1, run_id=name, status='FAIL', cases=cases)), encoding='utf-8')
        return file

    def test_counts_escape_missing_relative_links_and_offline(self):
        cases = [dict(id='pass', status='PASS', duration_seconds=0.25, exit_code=0),
                 dict(id='fail', status='FAIL', duration_seconds=0.4, reason='<script>alert("bad")</script> & x'),
                 dict(id='skip', status='SKIP'), dict(id='timeout', status='TIMEOUT')]
        file = self.Fixture('mixed', cases)
        (file.parent / 'pass').mkdir()
        (file.parent / 'pass/stdout.log').write_text('ok')
        result = report.Generate(file)
        self.assertEqual(result['counts'], dict(PASS=1, FAIL=1, SKIP=1, TIMEOUT=1))
        page = Path(result['html']).read_text(encoding='utf-8')
        self.assertNotIn('<script>', page)
        self.assertIn('&lt;script&gt;', page)
        self.assertIn('href="pass/stdout.log"', page)
        self.assertIn('stderr.log: unavailable', page)
        self.assertNotIn('https://', page)
        self.assertNotIn('file://', page)
        with self.assertRaises(FileExistsError):
            report.Generate(file)

    def test_comparison_keeps_missing_and_skip_unpassed(self):
        before = self.Fixture('before', [dict(id='same', status='PASS', duration_seconds=1), dict(id='gone', status='PASS')])
        after = self.Fixture('after', [dict(id='same', status='SKIP'), dict(id='added', status='NOT_RUN')])
        result = report.Compare(before, after)
        by_id = {entry['id']: entry for entry in result['cases']}
        self.assertEqual(by_id['gone']['after'], 'NOT_RUN')
        self.assertIsNone(by_id['same']['duration_delta'])
        self.assertFalse(any(entry['both_passed'] for entry in result['cases']))
        report.Generate(after, before)

    def test_path_escape_and_duplicate_schema_refused(self):
        file = self.Fixture('unsafe', [dict(id='../outside', status='FAIL', expected_artifacts=['../../outside'])])
        self.assertEqual(report.Summarize(file)['cases'][0]['evidence'], [])
        file.write_text('{"schema_version":2,"cases":[]}')
        with self.assertRaises(ValueError):
            report.ReadRun(file)


if __name__ == '__main__':
    unittest.main()
