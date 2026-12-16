"""Compare two verified captures. Changes are observations, not isolated optimization speedups."""
import argparse
import collections
import csv
import html
import json
import ntpath
import pathlib


def Read(directory, name):
    return json.loads((directory / (name + '.json')).read_text(encoding='utf-8-sig'))


def Normalize(value):
    return ntpath.normpath(value).replace('\\', '/').lower()


def UnionLength(intervals):
    end = float('-inf')
    seconds = 0.0
    for start, stop in sorted(intervals):
        seconds += max(0.0, stop - max(start, end))
        end = max(end, stop)
    return seconds


def FirstRows(path, count=30):
    decoder = json.JSONDecoder()
    rows = []
    with path.open(encoding='utf-8-sig') as stream:
        buffer = stream.read(1024 * 1024).lstrip()[1:]
        position = 0
        while len(rows) < count:
            while position < len(buffer) and buffer[position] in ' \t\r\n,':
                position += 1
            if position < len(buffer) and buffer[position] == ']':
                break
            try:
                row, position = decoder.raw_decode(buffer, position)
            except json.JSONDecodeError:
                more = stream.read(1024 * 1024)
                if not more:
                    raise
                buffer = buffer[position:] + more
                position = 0
                continue
            rows.append(row)
    return rows


def Change(name, before, after):
    return dict(name=name, before=before, after=after, delta=after - before,
                percent=(after / before - 1) * 100 if before else None)


def CompareRows(before, after, key, metric):
    old = {Normalize(row[key]): row for row in before}
    new = {Normalize(row[key]): row for row in after}
    rows = []
    for name in sorted(old.keys() | new.keys()):
        a = old.get(name, {})
        b = new.get(name, {})
        rows.append(dict(Change(b.get(key, a.get(key)), a.get(metric, 0), b.get(metric, 0)),
                         before_sources=a.get('tu_count'), after_sources=b.get('tu_count'),
                         before_passes=a.get('pass_count'), after_passes=b.get('pass_count'),
                         before_present=bool(a), after_present=bool(b)))
    return sorted(rows, key=lambda row: row['delta'])


def ProjectWork(directory):
    groups = collections.defaultdict(list)
    for row in Read(directory, 'msbuild-spans'):
        if row['category'] == 'Task' and row['name'] != 'MSBuild':
            groups[ntpath.basename(row['file'])].append(row)
    return [dict(path=name, work_s=UnionLength([(r['start_s'], r['end_s']) for r in rows])) for name, rows in groups.items()]


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=pathlib.Path)
    parser.add_argument('after', type=pathlib.Path)
    args = parser.parse_args()
    before, after = args.before.resolve(), args.after.resolve()
    if before == after or not after.is_relative_to(pathlib.Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('Use distinct captures and an After directory under F:/AiluEngine/TestArtifacts.')
    for directory in (before, after):
        if Read(directory, 'verification')['status'] != 'passed':
            parser.error('Both captures must pass verification.')
    old, new = Read(before, 'insights-summary'), Read(after, 'insights-summary')
    old_capture, new_capture = Read(before, 'capture'), Read(after, 'capture')
    metrics = [Change('Rebuild wall s', old_capture['build_wall_seconds'], new_capture['build_wall_seconds'])]
    for kind in ('fe', 'be', 'link'):
        for metric in ('work_s', 'union_s', 'wctr_s'):
            metrics.append(Change(kind + ' ' + metric, old['phases'][kind][metric], new['phases'][kind][metric]))
    metrics += [Change('unique source paths', len(Read(before, 'translation-units')), len(Read(after, 'translation-units'))),
                Change('FE passes', old['phases']['fe']['events'], new['phases']['fe']['events']),
                Change('template events', old['event_types'].get('template', 0), new['event_types'].get('template', 0)),
                Change('average active compiler processes / full build', old['average_active_passes_full_build'],
                       new['average_active_passes_full_build'])]
    headers = CompareRows(Read(before, 'headers'), Read(after, 'headers'), 'path', 'inclusive_s')
    sources = CompareRows(Read(before, 'translation-units'), Read(after, 'translation-units'), 'path', 'work_s')
    projects = CompareRows(ProjectWork(before), ProjectWork(after), 'path', 'work_s')
    template_names = {r['name'] for directory in (before, after) for r in FirstRows(directory / 'templates.json')}
    template_rows = []
    csv.field_size_limit(64 * 1024 * 1024)
    for directory in (before, after):
        rows = {}
        with (directory / 'templates.csv').open(encoding='utf-8-sig', newline='') as stream:
            for row in csv.DictReader(stream):
                if row['name'] in template_names:
                    rows[row['name']] = float(row['inclusive_s'])
        template_rows.append(rows)
    templates = sorted([Change(name, template_rows[0].get(name, 0), template_rows[1].get(name, 0))
                        for name in sorted(template_names)], key=lambda row: row['delta'])
    old_inputs = Read(before, 'source-before-hashes')['inputs']
    new_inputs = Read(after, 'source-before-hashes')['inputs']
    source_changes = dict(added=sorted(new_inputs.keys() - old_inputs.keys()), removed=sorted(old_inputs.keys() - new_inputs.keys()),
                          changed=sorted(name for name in old_inputs.keys() & new_inputs.keys() if old_inputs[name] != new_inputs[name]))
    environment = []
    for key in ('compiler_version', 'msbuild_version', 'cmake_version', 'logical_processors'):
        a, b = Read(before, 'environment').get(key), Read(after, 'environment').get(key)
        environment.append(dict(key=key, before=a, after=b, equal=a == b))
    old_inventory = {ntpath.basename(r['project']): r for r in Read(before, 'project-inventory')}
    new_inventory = {ntpath.basename(r['project']): r for r in Read(after, 'project-inventory')}
    settings = [dict(project=name, before=old_inventory.get(name, {}).get('debug_compile_settings'),
                     after=new_inventory.get(name, {}).get('debug_compile_settings')) for name in sorted(old_inventory.keys() | new_inventory.keys())
                if old_inventory.get(name, {}).get('debug_compile_settings') != new_inventory.get(name, {}).get('debug_compile_settings')]
    result = dict(before=str(before), after=str(after), metrics=metrics, environment=environment, compile_settings_changes=settings,
                  source_changes=source_changes, headers=headers, sources=sources, projects=projects, templates=templates)
    (after / 'comparison.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
    repository = Normalize(new_capture['repository']) + '/'

    def Short(value):
        normalized = Normalize(value)
        return normalized[len(repository):] if normalized.startswith(repository) else value

    def Table(rows):
        lines = ['| 项目 | Before | After | delta | 变化 % |', '| --- | ---: | ---: | ---: | ---: |']
        for row in rows:
            label = html.escape(Short(row['name'])[:220]).replace('|', '\\|')
            percent = f"{row['percent']:.2f}" if row['percent'] is not None else '—'
            lines.append(f"| {label} | {row['before']:.3f} | {row['after']:.3f} | {row['delta']:+.3f} | {percent} |")
        return '\n'.join(lines)

    lines = ['# 编译采集前后观测对比', '', f'Before: `{before}`；After: `{after}`。', '',
             'delta = After - Before。两轮单次插桩采集，非隔离 A/B；累计、嵌套和并行时间不能相加推导墙钟收益。', '',
             '缺失项按该轮未捕获计 0，不代表源码被删除。TU 表为源码路径汇总，独立目标实例见 After compile-instances。', '',
             '## 总体', '', Table(metrics), '', '## 工程自有 task union', '', Table(projects), '',
             '## 头文件累计解析降幅前 30', '', Table(headers[:30]), '',
             '## 头文件累计解析增量前 15', '', Table([r for r in reversed(headers) if r['delta'] > 0][:15]), '',
             '## 源码路径累计编译变化前 30', '', Table(sources[:30]), '',
             '## 两轮 Top30 模板并集的变化', '', '完整符号在 comparison.json；父子模板不相加。', '', Table(templates), '',
             '## 源码身份与配置', '', f"输入新增 {len(source_changes['added'])}、移除 {len(source_changes['removed'])}、内容变化 {len(source_changes['changed'])}。", '',
             '环境字段和各工程 Debug 编译定义差异见 comparison.json；保持同 preset 不代表用户优化后的全部宏定义完全相同。', '']
    (after / 'comparison.md').write_text('\n'.join(lines), encoding='utf-8')
    print('Wrote comparison.json and comparison.md')


if __name__ == '__main__':
    Main()
