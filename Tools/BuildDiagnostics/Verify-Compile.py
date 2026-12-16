"""Cross-check official analyzer totals and stream-validate the vcperf JSON without loading its event array."""
import collections
import json
import ntpath
import pathlib
import re
import sys

directory = pathlib.Path(sys.argv[1])


def read(name):
    return json.loads((directory / (name + '.json')).read_text(encoding='utf-8-sig'))


def norm(path):
    return ntpath.normpath(path).replace('\\', '/').lower()


def trace_counts(path):
    decoder = json.JSONDecoder()
    counts = collections.Counter()
    total = 0
    with path.open(encoding='utf-8') as stream:
        buffer = stream.read(1024 * 1024)
        marker = re.search(r'"traceEvents"\s*:\s*\[', buffer)
        assert marker, 'Missing traceEvents array'
        buffer = buffer[marker.end():]
        position = 0
        while True:
            while position < len(buffer) and buffer[position] in ' \t\r\n,':
                position += 1
            if position < len(buffer) and buffer[position] == ']':
                assert (buffer[position + 1:] + stream.read()).strip() == '}'
                break
            try:
                event, end = decoder.raw_decode(buffer, position)
            except json.JSONDecodeError:
                more = stream.read(1024 * 1024)
                if not more:
                    raise
                buffer = buffer[position:] + more
                position = 0
                continue
            assert isinstance(event, dict) and 'ph' in event
            counts[event.get('name', '<unnamed>')] += 1
            total += 1
            position = end
    return dict(events=total, event_names=dict(counts))


capture = read('capture')
assert capture['start_exit_code'] == capture['build_exit_code'] == capture['stop_exit_code'] == capture['analyze_exit_code'] == 0
stop_log = (directory / 'vcperf-stop.log').read_text(encoding='utf-8-sig')
dropped = re.findall(r'Dropped [^:]+:\s*(\d+)', stop_log)
assert len(dropped) == 4 and all(int(value) == 0 for value in dropped)
binlog = read('binlog-summary')
assert not binlog['errors'] and not binlog['unmatched_starts']
assert not binlog['unmatched_finishes'] and not binlog['failed_projects'] and binlog['build_success'] == [True]
files = {norm(row['path']): row for row in read('files-all')}
official = (directory / 'official-TopHeaders.txt').read_text(encoding='utf-8-sig')
matches = re.findall(r'Aggregated Parsing Duration:\s*(\d+) ms.*?Inclusion Count:\s*(\d+)\s+Path:\s*([^\r\n]+)', official, re.S)
assert len(matches) == 30
maximum_error = 0.0
for milliseconds, count, path in matches:
    row = files[norm(path)]
    error = abs(row['inclusive_s'] - int(milliseconds) / 1000)
    maximum_error = max(maximum_error, error)
    assert error < .0011 and row['pass_count'] == int(count), path
summary = read('insights-summary')
assert summary['missing_fe'] == summary['missing_file_parents'] == 0
tus = read('translation-units')
for phase in ('fe', 'be'):
    assert abs(sum(row[phase + '_s'] for row in tus) - summary['phases'][phase]['work_s']) < 1e-5
instances = read('compile-instances')
for phase in ('fe', 'be'):
    assert abs(sum(row[phase + '_s'] for row in instances) - summary['phases'][phase]['work_s']) < 1e-5
    assert sum(row[phase + '_passes'] for row in instances) == summary['phases'][phase]['events']
tracked = read('tracked-dependencies')
assert {norm(row['path']) for row in tus} == {norm(path) for path in tracked}, 'CL tracking coverage does not match captured TUs'
result = dict(status='passed', official_top_headers_compared=30, maximum_header_duration_error_s=maximum_error,
              dropped_counters=[int(value) for value in dropped], binlog_errors=0, unmatched_starts=0,
              missing_file_parents=0, tracked_translation_units=len(tracked), timetrace=trace_counts(directory / 'timetrace.json'))
result['compilation_instances'] = len(instances)
(directory / 'verification.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
print(json.dumps({key: value for key, value in result.items() if key != 'timetrace'}, ensure_ascii=False))
print('Validated timetrace events:', result['timetrace']['events'])
