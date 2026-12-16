"""Analyze SDK activity TSV and MSBuild replay JSONL. Times are elapsed seconds, not CPU time."""
import argparse
import collections
import csv
import datetime
import json
import ntpath
import pathlib

csv.field_size_limit(64 * 1024 * 1024)


def normalize(path):
    return ntpath.normpath(path).replace('\\', '/').lower()


def union(intervals):
    merged = []
    for start, end in sorted(intervals):
        if merged and start <= merged[-1][1]:
            merged[-1][1] = max(end, merged[-1][1])
        else:
            merged.append([start, end])
    return merged


def length(intervals):
    return sum(end - start for start, end in union(intervals))


def save(directory, name, value):
    (directory / (name + '.json')).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')
    if isinstance(value, list) and value and isinstance(value[0], dict):
        with (directory / (name + '.csv')).open('w', newline='', encoding='utf-8-sig') as stream:
            writer = csv.DictWriter(stream, fieldnames=list(dict.fromkeys(key for row in value for key in row)))
            writer.writeheader()
            writer.writerows({key: json.dumps(item, ensure_ascii=False) if isinstance(item, (list, dict)) else item
                             for key, item in row.items()} for row in value)


def read_insights(directory):
    events = []
    counts = collections.Counter()
    with (directory / 'insights.tsv').open(encoding='utf-8') as stream:
        for row in csv.DictReader(stream, delimiter='\t'):
            counts[row['kind']] += 1
            if row['kind'] == 'template':
                continue
            for key in row.keys() - {'kind', 'path'}:
                row[key] = int(row[key])
            events.append(row)
    origin = min(row['start'] / row['frequency'] for row in events)
    for row in events:
        row['start_s'] = row['start'] / row['frequency'] - origin
        row['end_s'] = row['stop'] / row['frequency'] - origin
        row['seconds'] = (row['stop'] - row['start']) / row['frequency']
        row['exclusive_s'] = row['exclusive'] / row['frequency']
        row['wctr_s'] = row['responsibility'] / row['frequency']
    return events, counts


def analyze_insights(directory):
    events, event_counts = read_insights(directory)
    by_id = {row['id']: row for row in events}
    files = [row for row in events if row['kind'] == 'file']
    passes = [row for row in events if row['kind'] in ('fe', 'be')]
    with (directory / 'insights-commands.tsv').open(encoding='utf-8') as stream:
        invocation_commands = {int(row['invocation']): row['command'] for row in csv.DictReader(stream, delimiter='\t')}
    for row in events:
        command_id = row['id'] if row['kind'] in ('cl', 'link') else row['invocation']
        command = invocation_commands.get(command_id, '').lower()
        row['mode'] = 'scan' if '/scandependencies' in command else 'compile'
    tu = {}
    for row in passes:
        key = normalize(row['path'])
        item = tu.setdefault(key, dict(path=row['path'], fe_s=0.0, be_s=0.0, scan_fe_s=0.0, work_s=0.0, wctr_s=0.0, passes=0, intervals=[]))
        item[row['kind'] + '_s'] += row['seconds']
        item['work_s'] += row['seconds']
        item['wctr_s'] += row['wctr_s']
        item['passes'] += 1
        if row['mode'] == 'scan' and row['kind'] == 'fe':
            item['scan_fe_s'] += row['seconds']
        item['intervals'].append([row['start_s'], row['end_s']])
    tus = sorted(tu.values(), key=lambda row: -row['work_s'])
    save(directory, 'translation-units', tus)
    # One source may be compiled by several targets/commands. Keep those actions distinct.
    instance_map = {}
    for row in passes:
        key = (normalize(row['path']), row['invocation'], row['pid'])
        invocation = by_id.get(row['invocation'], {})
        seen = set()
        while invocation.get('invocation') and invocation['id'] not in seen:
            seen.add(invocation['id'])
            invocation = by_id.get(invocation['invocation'], invocation)
        item = instance_map.setdefault(key, dict(path=row['path'], invocation=row['invocation'], pid=row['pid'],
                                                root_invocation=invocation.get('id', 0), directory=invocation.get('path', ''),
                                                mode=row['mode'], fe_s=0.0, be_s=0.0, work_s=0.0, fe_passes=0, be_passes=0, intervals=[]))
        item[row['kind'] + '_s'] += row['seconds']
        item[row['kind'] + '_passes'] += 1
        item['work_s'] += row['seconds']
        item['intervals'].append([row['start_s'], row['end_s']])
    save(directory, 'compile-instances', sorted(instance_map.values(), key=lambda row: -row['work_s']))
    header_map = {}
    edge_map = {}
    chain_map = collections.defaultdict(collections.Counter)
    for row in files:
        key = normalize(row['path'])
        item = header_map.setdefault(key, dict(path=row['path'], inclusive_s=0.0, exclusive_s=0.0, wctr_s=0.0, events=0, passes=set(), tus=set()))
        item['inclusive_s'] += row['seconds']
        item['exclusive_s'] += row['exclusive_s']
        item['wctr_s'] += row['wctr_s']
        item['events'] += 1
        item['passes'].add(row['fe'])
        source = by_id.get(row['fe'], {}).get('path', '')
        item['tus'].add(source)
        ancestor = by_id.get(row['file'])
        parent = ancestor['path'] if ancestor else source
        if normalize(parent) != key:
            edge = edge_map.setdefault((normalize(parent), key), dict(parent=parent, child=row['path'], events=0, inclusive_s=0.0, tus=set()))
            edge['events'] += 1
            edge['inclusive_s'] += row['seconds']
            edge['tus'].add(source)
        chain = [row['path']]
        seen = {row['id']}
        while ancestor and ancestor['id'] not in seen:
            seen.add(ancestor['id'])
            chain.append(ancestor['path'])
            ancestor = by_id.get(ancestor['file'])
        if not chain or normalize(chain[-1]) != normalize(source):
            chain.append(source)
        chain_map[key][tuple(reversed(chain))] += 1
    headers = []
    for item in header_map.values():
        item['pass_count'] = len(item.pop('passes'))
        item['tu_count'] = len(item['tus'])
        item['tus'] = sorted(item['tus'])
        headers.append(item)
    headers.sort(key=lambda row: -row['inclusive_s'])
    # Source-file events are retained separately; the header ranking excludes TUs.
    header_ranking = [row for row in headers if not row['path'].lower().endswith(('.cpp', '.c', '.cxx', '.cc'))]
    save(directory, 'headers', header_ranking)
    save(directory, 'files-all', headers)
    edges = []
    for edge in edge_map.values():
        edge['tu_count'] = len(edge['tus'])
        edge['tus'] = sorted(edge['tus'])
        edges.append(edge)
    edges.sort(key=lambda row: -row['inclusive_s'])
    save(directory, 'include-edges', edges)
    chains = {key: [{'chain': list(chain), 'occurrences': count} for chain, count in counts.most_common()]
              for key, counts in chain_map.items()}
    save(directory, 'include-chains', chains)
    symbols = {}
    with (directory / 'insights-symbols.tsv').open(encoding='utf-8') as stream:
        for row in csv.DictReader(stream, delimiter='\t'):
            symbols[int(row['key'])] = row['name']
    template_map = {}
    # Template streams can contain millions of events. Aggregate directly instead of retaining all rows.
    with (directory / 'insights.tsv').open(encoding='utf-8') as stream:
        for row in csv.DictReader(stream, delimiter='\t'):
            if row['kind'] != 'template':
                continue
            key = int(row['key'])
            name = symbols.get(key, str(key))
            item = template_map.get(name)
            if item is None:
                item = template_map[name] = dict(name=name, inclusive_s=0.0, exclusive_s=0.0, wctr_s=0.0, events=0, tus=set(), files=set())
            frequency = int(row['frequency'])
            item['inclusive_s'] += (int(row['stop']) - int(row['start'])) / frequency
            item['exclusive_s'] += int(row['exclusive']) / frequency
            item['wctr_s'] += int(row['responsibility']) / frequency
            item['events'] += 1
            item['tus'].add(by_id.get(int(row['fe']), {}).get('path', ''))
            item['files'].add(by_id.get(int(row['file']), {}).get('path', ''))
    templates = []
    for item in template_map.values():
        item['tu_count'] = len(item['tus'])
        item['tus'] = sorted(item['tus'])
        item['files'] = sorted(item['files'])
        templates.append(item)
    templates.sort(key=lambda row: -row['inclusive_s'])
    save(directory, 'templates', templates)
    # Union spans per process before counting concurrency: nested passes must not double count one process.
    by_pid = collections.defaultdict(list)
    for row in passes:
        by_pid[row['pid']].append([row['start_s'], row['end_s']])
    changes = collections.Counter()
    for spans in by_pid.values():
        for start, end in union(spans):
            changes[start] += 1
            changes[end] -= 1
    histogram = collections.Counter()
    active = 0
    previous = min(changes)
    for timestamp, delta in sorted(changes.items()):
        histogram[active] += timestamp - previous
        previous = timestamp
        active += delta
    assert active == 0
    phases = {kind: dict(events=sum(row['kind'] == kind for row in events),
                         work_s=sum(row['seconds'] for row in events if row['kind'] == kind),
                         wctr_s=sum(row['wctr_s'] for row in events if row['kind'] == kind),
                         union_s=length([(row['start_s'], row['end_s']) for row in events if row['kind'] == kind]))
              for kind in ('fe', 'be', 'cl', 'link')}
    summary = dict(event_count=sum(event_counts.values()), event_types=dict(event_counts),
                   unique_source_paths=len(tus), compilation_instances=len(instance_map),
                   phases=phases, pass_process_concurrency_seconds=dict(sorted(histogram.items())),
                   average_active_passes=sum(count * seconds for count, seconds in histogram.items()) / sum(histogram.values()),
                   trace_tool_span_s=max(row['end_s'] for row in events),
                   missing_fe=sum(row['fe'] not in by_id for row in files),
                   missing_file_parents=sum(bool(row['file']) and row['file'] not in by_id for row in files))
    capture = json.loads((directory / 'capture.json').read_text(encoding='utf-8-sig'))
    summary['average_active_passes_full_build'] = sum(count * seconds for count, seconds in histogram.items()) / capture['build_wall_seconds']
    invocations = []
    pass_groups = collections.defaultdict(list)
    for row in passes:
        invocation = by_id.get(row['invocation'])
        seen = set()
        while invocation and invocation['invocation'] and invocation['id'] not in seen:
            seen.add(invocation['id'])
            invocation = by_id.get(invocation['invocation'], invocation)
        if invocation:
            pass_groups[invocation['id']].append(row)
    for row in events:
        if row['kind'] != 'cl' or row['invocation']:
            continue
        children = pass_groups[row['id']]
        invocations.append(dict(id=row['id'], directory=row['path'], start_s=row['start_s'], end_s=row['end_s'], seconds=row['seconds'],
                                mode=row['mode'], command=invocation_commands.get(row['id'], ''), passes=len(children),
                                fe_work_s=sum(child['seconds'] for child in children if child['kind'] == 'fe'),
                                be_work_s=sum(child['seconds'] for child in children if child['kind'] == 'be'),
                                last_passes=[{key: child[key] for key in ('path', 'kind', 'start_s', 'end_s', 'seconds')}
                                             for child in sorted(children, key=lambda child: -child['end_s'])[:12]]))
    save(directory, 'compiler-invocations', sorted(invocations, key=lambda row: -row['seconds']))
    summary['pass_modes'] = {mode: {kind: sum(row['seconds'] for row in passes if row['mode'] == mode and row['kind'] == kind)
                                    for kind in ('fe', 'be')} for mode in ('scan', 'compile')}
    summary['invocation_modes'] = {mode: dict(count=sum(row['kind'] == 'cl' and row['mode'] == mode for row in events),
                                             work_s=sum(row['seconds'] for row in events if row['kind'] == 'cl' and row['mode'] == mode),
                                             union_s=length([(row['start_s'], row['end_s']) for row in events
                                                             if row['kind'] == 'cl' and row['mode'] == mode]))
                                   for mode in ('scan', 'compile')}
    save(directory, 'insights-summary', summary)
    return summary


def analyze_binlog(directory):
    starts = {}
    unmatched_finishes = []
    spans = []
    commands = []
    events = [json.loads(line) for line in (directory / 'binlog.jsonl').read_text(encoding='utf-8').splitlines()]
    origin = min(datetime.datetime.fromisoformat(row['timestamp']) for row in events)
    for row in events:
        timestamp = (datetime.datetime.fromisoformat(row['timestamp']) - origin).total_seconds()
        event = row['event']
        if event == 'TaskCommandLineEventArgs':
            commands.append(row)
        category = next((kind for kind in ('Project', 'Target', 'Task', 'Build') if event.startswith(kind)), None)
        if category is None:
            continue
        key = (category, row['node'], row['project'], row['target'] if category in ('Target', 'Task') else -1,
               row['task'] if category == 'Task' else -1)
        if event == category + 'StartedEventArgs':
            starts[key] = dict(row, start_s=timestamp)
        elif event == category + 'FinishedEventArgs':
            start = starts.pop(key, None)
            if start is None:
                unmatched_finishes.append(dict(event=event, key=list(key), timestamp=row['timestamp']))
            if start:
                spans.append(dict(category=category, name=start.get('name', ''), file=start.get('file', ''),
                                  node=row['node'], project=row['project'], start_s=start['start_s'], end_s=timestamp,
                                  seconds=timestamp - start['start_s'], success=row.get('success'),
                                  parent_node=start.get('parent_node'), parent_project=start.get('parent_project')))
    projects = [row for row in spans if row['category'] == 'Project']
    tasks = [row for row in spans if row['category'] == 'Task']
    for project in projects:
        own_tasks = [task for task in tasks if (task['node'], task['project']) == (project['node'], project['project'])]
        project['own_task_union_s'] = length([(task['start_s'], task['end_s']) for task in own_tasks if task['name'] != 'MSBuild'])
        project['compile_task_union_s'] = length([(task['start_s'], task['end_s']) for task in own_tasks
                                                  if task['name'] in ('CL', 'MultiToolTask')])
        project['module_scan_task_union_s'] = length([(task['start_s'], task['end_s']) for task in own_tasks
                                                      if task['name'] == 'SetModuleDependencies'])
        project['link_task_union_s'] = length([(task['start_s'], task['end_s']) for task in own_tasks if task['name'] in ('Link', 'LIB')])
    save(directory, 'msbuild-spans', spans)
    save(directory, 'projects', sorted(projects, key=lambda row: -row['seconds']))
    save(directory, 'commands', commands)
    save(directory, 'binlog-summary', dict(nodes=sorted({row['node'] for row in events}),
                                          project_files=sorted({row['file'] for row in projects}),
                                          unmatched_starts=[list(key) for key in starts],
                                          unmatched_finishes=unmatched_finishes,
                                          build_success=[row.get('success') for row in events if row['event'] == 'BuildFinishedEventArgs'],
                                          failed_projects=[row['file'] for row in projects if not row['success']],
                                          errors=[row for row in events if row['event'] == 'BuildErrorEventArgs']))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=pathlib.Path)
    options = parser.parse_args()
    print(json.dumps(analyze_insights(options.directory), indent=2))
    analyze_binlog(options.directory)
