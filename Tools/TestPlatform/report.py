"""Offline reports and factual run comparison; never changes an underlying oracle."""
import argparse
from collections import Counter
import html
import json
from pathlib import Path
import sys
from urllib.parse import quote

kStatuses = {'PASS', 'FAIL', 'SKIP', 'TIMEOUT', 'BLOCKED', 'CANCELLED', 'UNVERIFIED', 'WAITING_FOR_RESOURCE', 'NOT_RUN'}


def ReadRun(file):
    file = Path(file).resolve()
    report = json.loads(file.read_text(encoding='utf-8-sig'))
    if report.get('schema_version') != 1 or not isinstance(report.get('cases'), list):
        raise ValueError('Unsupported result schema')
    ids = set()
    for entry in report['cases']:
        if not isinstance(entry.get('id'), str) or entry['id'] in ids or entry.get('status') not in kStatuses:
            raise ValueError('Invalid/duplicate result case')
        ids.add(entry['id'])
    return file, report


def EvidenceLinks(run_file, entry):
    links = []
    directory = run_file.parent / entry['id']
    if not directory.resolve().is_relative_to(run_file.parent):
        return links
    for name in ['result.json', 'stdout.log', 'stderr.log', *entry.get('expected_artifacts', [])]:
        file = directory / name
        if not file.resolve().is_relative_to(directory.resolve()):
            links.append(dict(name=name, available=False, relative=None))
            continue
        available = file.is_file() or file.is_dir()
        links.append(dict(name=name, available=available,
                          relative=quote(file.relative_to(run_file.parent).as_posix(), safe='/') if available else None))
    return links


def Summarize(run_file):
    file, report = ReadRun(run_file)
    counts = dict(Counter(entry['status'] for entry in report['cases']))
    cases = [dict(entry, evidence=EvidenceLinks(file, entry)) for entry in report['cases']]
    return dict(schema_version=1, run_id=report.get('run_id'), status=report.get('status'), counts=counts,
                baseline_sha=report.get('baseline_sha'), source_sha=report.get('source_sha'), machine=report.get('machine'),
                created_utc=report.get('created_utc'), cases=cases)


def Compare(before_file, after_file):
    _, before = ReadRun(before_file)
    _, after = ReadRun(after_file)
    before_cases = {entry['id']: entry for entry in before['cases']}
    after_cases = {entry['id']: entry for entry in after['cases']}
    cases = []
    for case_id in sorted(before_cases.keys() | after_cases.keys()):
        old = before_cases.get(case_id)
        new = after_cases.get(case_id)
        old_status = old['status'] if old else 'NOT_RUN'
        new_status = new['status'] if new else 'NOT_RUN'
        duration_before = old.get('duration_seconds') if old else None
        duration_after = new.get('duration_seconds') if new else None
        delta = duration_after - duration_before if isinstance(duration_before, (int, float)) and isinstance(duration_after, (int, float)) else None
        cases.append(dict(id=case_id, before=old_status, after=new_status, changed=old_status != new_status,
                          duration_before=duration_before, duration_after=duration_after, duration_delta=delta,
                          both_passed=old_status == new_status == 'PASS'))
    return dict(schema_version=1, before=before.get('run_id'), after=after.get('run_id'), cases=cases,
                source_matches=before.get('source_sha') == after.get('source_sha') if before.get('source_sha') and after.get('source_sha') else None,
                interpretation='Status and wall-duration observations only; no performance, golden-image or significance verdict')


def Generate(run_file, comparison=None):
    run_file = Path(run_file).resolve()
    summary = Summarize(run_file)
    if comparison:
        summary['comparison'] = Compare(comparison, run_file)
    destination = run_file.parent
    summary_file = destination / 'summary.json'
    html_file = destination / 'report.html'
    if summary_file.exists() or html_file.exists():
        raise FileExistsError('Report already exists; preserve previous evidence')
    esc = lambda value: html.escape('unavailable' if value is None else str(value), quote=True)
    rows = []
    for entry in summary['cases']:
        links = []
        for evidence in entry['evidence']:
            label = esc(evidence['name'])
            links.append(f'<a href="{esc(evidence["relative"])}">{label}</a>' if evidence['available'] else f'{label}: unavailable')
        rows.append('<tr>' + ''.join(f'<td>{value}</td>' for value in [esc(entry['id']), esc(entry['status']), esc(entry.get('exit_code')),
                    esc(entry.get('duration_seconds')), esc(entry.get('reason')), '<br>'.join(links)]) + '</tr>')
    compare_html = ''
    if comparison:
        compare_rows = ''.join('<tr>' + ''.join(f'<td>{esc(entry[key])}</td>' for key in
            ('id', 'before', 'after', 'duration_before', 'duration_after', 'duration_delta')) + '</tr>' for entry in summary['comparison']['cases'])
        compare_html = '<h2>Comparison</h2><p>Status and duration only; no performance or golden-image verdict.</p><table><tr>' + \
                       '<th>Case</th><th>Before</th><th>After</th><th>Seconds before</th><th>Seconds after</th><th>Delta</th></tr>' + compare_rows + '</table>'
    page = '<!doctype html><html lang="en"><meta charset="utf-8"><title>Test Platform report</title><style>' + \
           'body{font:14px system-ui;margin:32px;color:#18212b}table{border-collapse:collapse;width:100%}' + \
           'td,th{border:1px solid #bcc5cf;padding:8px;text-align:left}' + \
           'th{background:#e8edf2}td{vertical-align:top}pre{white-space:pre-wrap;overflow-wrap:anywhere}a{color:#065f9e}</style>' + \
           f'<h1>Test Platform: {esc(summary["run_id"])}</h1><p>Status: {esc(summary["status"])}</p>' + \
           f'<p>Baseline SHA: {esc(summary["baseline_sha"])}<br>Source SHA: {esc(summary["source_sha"])}</p>' + \
           '<h2>Counts</h2><pre>' + esc(json.dumps(summary['counts'], indent=2)) + '</pre><h2>Machine</h2><pre>' + \
           esc(json.dumps(summary['machine'], indent=2)) + '</pre><table><tr><th>Case</th><th>Status</th><th>Native exit</th>' + \
           '<th>Seconds</th><th>Diagnosis</th><th>Evidence</th></tr>' + ''.join(rows) + '</table>' + compare_html + \
           '<p>Native oracles remain authoritative. Missing evidence and unexecuted cases never establish acceptance.</p></html>'
    summary_file.write_text(json.dumps(summary, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    html_file.write_text(page, encoding='utf-8')
    return dict(summary=str(summary_file), html=str(html_file), counts=summary['counts'])


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path, help='results.json produced by the runner')
    parser.add_argument('--compare', type=Path)
    options = parser.parse_args(argv)
    print(json.dumps(Generate(options.run, options.compare)))
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(Main())
    except (OSError, ValueError, KeyError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(2)
