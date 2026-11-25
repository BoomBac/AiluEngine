import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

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

    def test_existing_dangling_report_links_are_refused_without_external_write(self):
        for name in ('summary.json', 'report.html'):
            with self.subTest(name=name):
                file = self.Fixture('dangling-' + name, [dict(id='pass', status='PASS')])
                output = file.parent / name
                outside = self._root / ('outside-' + name)
                output.symlink_to(outside)
                try:
                    self.assertFalse(output.exists())
                    with self.assertRaises(FileExistsError):
                        report.Generate(file)
                    self.assertFalse(outside.exists())
                    self.assertTrue(output.is_symlink())
                    self.assertFalse((file.parent / ('report.html' if name == 'summary.json' else 'summary.json')).exists())
                finally:
                    output.unlink()

    def test_atomic_creation_refuses_racing_file_and_dangling_link(self):
        original_open = report.OpenExclusive
        for name in ('summary.json', 'report.html'):
            for kind in ('file', 'link'):
                with self.subTest(name=name, kind=kind):
                    file = self.Fixture('race-' + kind + '-' + name, [dict(id='pass', status='PASS')])
                    output = file.parent / name
                    outside = self._root / ('race-target-' + kind + '-' + name)

                    def RaceOpen(candidate):
                        if candidate == output:
                            if kind == 'link':
                                candidate.symlink_to(outside)
                            else:
                                with candidate.open('w', encoding='utf-8') as stream:
                                    stream.write('concurrent owner')
                        return original_open(candidate)

                    try:
                        with mock.patch.object(report, 'OpenExclusive', new=RaceOpen):
                            with self.assertRaises(FileExistsError):
                                report.Generate(file)
                        self.assertFalse(outside.exists())
                        if kind == 'file':
                            self.assertEqual(output.read_text(), 'concurrent owner')
                        else:
                            self.assertTrue(output.is_symlink())
                    finally:
                        if output.is_symlink():
                            output.unlink()

    def test_exclusive_handle_ownership_on_conversion_and_stream_failure(self):
        conversion_output = self._root / 'conversion-failure.json'
        if os.name == 'nt':
            with mock.patch('msvcrt.open_osfhandle', side_effect=OSError('injected conversion failure')):
                with self.assertRaisesRegex(OSError, 'injected conversion'):
                    report.OpenExclusive(conversion_output)
            # Windows opened the raw handle with no sharing: reopening proves the failed transfer released it.
            self.assertEqual(conversion_output.read_text(), '')
        stream_output = self._root / 'stream-failure.json'
        original_close = os.close
        with mock.patch.object(report.os, 'fdopen', side_effect=OSError('injected stream failure')):
            with mock.patch.object(report.os, 'close', wraps=original_close) as close:
                with self.assertRaisesRegex(OSError, 'injected stream'):
                    report.OpenExclusive(stream_output)
                close.assert_called_once()
        self.assertEqual(stream_output.read_text(), '')
        normal_output = self._root / 'normal-handle.json'
        with report.OpenExclusive(normal_output) as stream:
            stream.write('owned stream')
        self.assertEqual(normal_output.read_text(), 'owned stream')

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
