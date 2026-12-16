"""Write a repeatable metrics appendix and an SVG timeline from the captured evidence."""
import collections
import html
import json
import pathlib
import sys

directory = pathlib.Path(sys.argv[1])


def read(name):
    return json.loads((directory / (name + '.json')).read_text(encoding='utf-8-sig'))


def first_rows(name, count=30):
    decoder = json.JSONDecoder()
    result = []
    with (directory / (name + '.json')).open(encoding='utf-8-sig') as stream:
        buffer = stream.read(1024 * 1024).lstrip()[1:]
        position = 0
        while len(result) < count:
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
            result.append(row)
    return result


capture = read('capture')
repository = capture['repository'].replace('\\', '/').lower()


def short(value):
    text = value.replace('\\', '/')
    lower = text.lower()
    if lower.startswith(repository + '/'):
        return text[len(repository) + 1:]
    if '/msvc/' in lower:
        return 'MSVC/' + text[lower.index('/msvc/') + 6:]
    if '/windows kits/' in lower:
        return 'WindowsSDK/' + text[lower.index('/windows kits/') + 14:]
    build = capture['binary_directory'].replace('\\', '/')
    if lower.startswith(build.lower() + '/'):
        return 'build/' + text[len(build) + 1:]
    return text


def table(columns, rows):
    return '\n'.join(['| ' + ' | '.join(columns) + ' |', '| ' + ' | '.join(['---'] * len(columns)) + ' |'] +
                     ['| ' + ' | '.join(str(value).replace('|', '\\|').replace('\n', ' ') for value in row) + ' |' for row in rows])


summary = read('insights-summary')
template_rows = first_rows('templates')
(directory / 'templates-top30.json').write_text(json.dumps(template_rows, ensure_ascii=False, indent=2), encoding='utf-8')
lines = ['# 编译诊断数据附录', '', '由 Write-CompileSummary.py 生成，原始数据位于同一目录。时间单位：秒。', '',
         f"Rebuild 墙钟：**{capture['build_wall_seconds']:.3f} s**；退出码：{capture['build_exit_code']}。", '',
         '## 阶段统计', '', 'work 为累计 elapsed 工作区间；union 为时间轴上区间并集。嵌套/并行项不能相加为墙钟。', '',
         table(['阶段', '事件数', 'work s', 'union s'], [[kind, value['events'], f"{value['work_s']:.3f}", f"{value['union_s']:.3f}"]
                                                     for kind, value in summary['phases'].items()]), '',
         '## 工程与自有构建任务', '', '工程 interval 包括依赖等待；以下 task 按实际区间聚合，不包含父 MSBuild 等待任务。CL/MultiToolTask 为编译，SetModuleDependencies 为模块依赖处理。', '']
spans = read('msbuild-spans')
tasks = [row for row in spans if row['category'] == 'Task']
groups = collections.defaultdict(list)
for task in tasks:
    groups[task['file']].append(task)


def union_length(intervals):
    end = -1.0
    result = 0.0
    for start, stop in sorted(intervals):
        result += max(0, stop - max(start, end))
        end = max(end, stop)
    return result


project_rows = []
for file, project_tasks in sorted(groups.items()):
    own = [row for row in project_tasks if row['name'] != 'MSBuild']
    values = [union_length([(row['start_s'], row['end_s']) for row in project_tasks if row['name'] in names])
              for names in [('CL', 'MultiToolTask'), ('SetModuleDependencies',), ('Link', 'LIB'), ('CustomBuild', 'ParallelCustomBuild')]]
    if any(values):
        project_rows.append([short(file), *[f'{value:.3f}' for value in values],
                             f"{union_length([(row['start_s'], row['end_s']) for row in own]):.3f}"])
lines += [table(['工程', '编译 task union', '模块依赖 task union', 'Link/LIB task union', 'CustomBuild task union', '全部自有 task union'], project_rows), '',
          '## 调度与关键门槛', '',
          '时间原点为 binlog BuildStarted；project span 包括依赖等待。下表展示 Engine/Editor 的实际必经 task，不能据此构造完整 TU ready-time DAG。', '',
          table(['工程', 'task', '开始', '结束', '持续'],
                [[pathlib.Path(row['file']).stem, row['name'], f"{row['start_s']:.3f}", f"{row['end_s']:.3f}", f"{row['seconds']:.3f}"]
                 for row in sorted(tasks, key=lambda row: row['start_s'])
                 if pathlib.Path(row['file']).stem in ('Engine', 'Editor') and row['name'] in ('CL', 'MultiToolTask', 'Link')]), '',
          '## 活跃编译器进程并行度', '',
          '同一 PID 的 FE/BE span 先取并集，再统计同时活动的 PID；不是 CPU 利用率，也不计算编译器进程内线程数。统计范围未覆盖启动/PDB等 pass 外时间。', '',
          f"全构建平均：{summary['average_active_passes_full_build']:.3f}；首个到末个 pass 范围平均：{summary['average_active_passes']:.3f}。", '',
          table(['同时活动进程', '持续秒'], [[count, f'{seconds:.3f}'] for count, seconds in summary['pass_process_concurrency_seconds'].items()]), '',
          '## 最长编译调用的实际收尾', '',
          '下面时间原点是 SDK 首个工具活动，不能与 binlog 原点直接相减。累计最慢 TU 不一定最后完成；尾部差值也不是反事实优化收益。', '']
for invocation in read('compiler-invocations')[:4]:
    lines += [f"### {short(invocation['directory'])} — {invocation['seconds']:.3f} s", '',
              table(['末尾 pass', '阶段', '开始', '结束', '持续'],
                    [[short(row['path']), row['kind'], f"{row['start_s']:.3f}", f"{row['end_s']:.3f}", f"{row['seconds']:.3f}"]
                     for row in invocation['last_passes'][:4]]), '']
lines += ['## Top 30 编译实例', '',
          '按 source + compiler invocation + PID 区分；同一 CPP 由不同目标编译时分列。时间为 FE + BE 累计 elapsed，含 PCH / scan 实例。', '',
          table(['#', '源码', '工作目录', 'FE', 'BE', '累计 work', 'FE/BE pass数'],
                [[index, short(row['path']), short(row['directory']), f"{row['fe_s']:.3f}", f"{row['be_s']:.3f}", f"{row['work_s']:.3f}",
                  f"{row['fe_passes']}/{row['be_passes']}"] for index, row in enumerate(read('compile-instances')[:30], 1)]), '',
          '## Top 30 Translation Units', '',
          '本表按唯一源码路径聚合，可能合并不同目标对同一 CPP 的编译；独立实例见上表。FE + BE 累计区间排序，scan FE 单列。', '',
          table(['#', 'TU', 'FE', 'BE', 'scan FE', '累计 work', 'WCTR', 'pass数'],
                [[index, short(row['path']), f"{row['fe_s']:.3f}", f"{row['be_s']:.3f}", f"{row['scan_fe_s']:.3f}",
                  f"{row['work_s']:.3f}", f"{row['wctr_s']:.3f}", row['passes']] for index, row in enumerate(read('translation-units')[:30], 1)]), '',
          '## Top 30 头文件', '', 'inclusive 含嵌套子文件和实例化等活动，exclusive 使用 SDK 活动树定义。解析事件数、FE pass 和唯一源码路径数分列；TUs 列为路径数。', '',
          table(['#', '头文件', 'inclusive', 'exclusive', 'WCTR', '事件数', 'FE passes', 'TUs'],
                [[index, short(row['path']), f"{row['inclusive_s']:.3f}", f"{row['exclusive_s']:.3f}", f"{row['wctr_s']:.3f}", row['events'], row['pass_count'], row['tu_count']]
                 for index, row in enumerate(read('headers')[:30], 1)]), '',
          '## Top 30 模板 specialization', '', '按名称跨 TU 聚合；名称缩略到 220 字符，完整名称和所有位置在 templates.json。嵌套项不可直接求和。', '',
          table(['#', '名称', 'inclusive', 'exclusive', '实例事件', 'TU数', '实际解析文件示例'],
                [[index, html.escape(row['name'][:220] + ('…' if len(row['name']) > 220 else '')).replace('`', '&#96;'),
                  f"{row['inclusive_s']:.3f}", f"{row['exclusive_s']:.3f}",
                  row['events'], row['tu_count'], '; '.join(short(path) for path in row['files'][:2])]
                 for index, row in enumerate(template_rows, 1)]), '',
          '## Top 30 头文件的实际包含链', '', '每项最多展示三条最常见链；全量链及各链事件次数见 include-chains.json。箭头表示本次首次解析的嵌套关系。', '']
chains = read('include-chains')
for row in read('headers')[:30]:
    key = row['path'].replace('\\', '/').lower()
    lines += [f"### {short(row['path'])}", '']
    for chain in chains.get(key, [])[:3]:
        lines += [f"- {chain['occurrences']} 次：" + ' → '.join('`' + short(path) + '`' for path in chain['chain'])]
    lines += ['']
lines += ['## 公共头修改的潜在失效范围', '', 'CL.read/write.tlog 的传递闭包，含 PCH 创建输出到使用者的传播；未触碰文件，未实测增量重编译。累计基线工作不是可节省墙钟。', '',
          table(['头文件', '直接源', '传递源（含PCH TU）', '经PCH传播', '涉及的基线work s'],
                [[short(row['header']), row['direct_source_count'], row['affected_source_count'], row['through_pch'], f"{row['affected_baseline_work_s']:.3f}"]
                 for row in first_rows('header-invalidation')])]
(directory / 'hotspots.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')

timeline_names = ('CL', 'MultiToolTask', 'SetModuleDependencies', 'Link', 'LIB', 'CustomBuild', 'ParallelCustomBuild')
timeline = sorted([row for row in tasks if row['name'] in timeline_names and row['seconds'] > .1], key=lambda row: row['start_s'])
projects = list(dict.fromkeys(pathlib.Path(row['file']).stem for row in timeline))
maximum = max(row['end_s'] for row in timeline)
width = 1200
height = 90 + 38 * len(projects)
svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
       '<rect width="100%" height="100%" fill="#fff"/><g font-family="Segoe UI, sans-serif" font-size="12" fill="#222">',
       '<text x="15" y="22">MSBuild tasks — compile blue, module scan purple, link orange, custom green (elapsed seconds)</text>']
for step in range(11):
    x = 180 + step * 99
    svg += [f'<path d="M{x} 42 V{height - 20}" stroke="#ddd"/><text x="{x}" y="40">{maximum * step / 10:.0f}</text>']
for index, project in enumerate(projects):
    y = 60 + index * 38
    svg += [f'<text x="12" y="{y + 16}">{html.escape(project)}</text>']
for row in timeline:
    y = 60 + projects.index(pathlib.Path(row['file']).stem) * 38
    x = 180 + row['start_s'] / maximum * 990
    w = max(.5, row['seconds'] / maximum * 990)
    color = ('#3579ad' if row['name'] in ('CL', 'MultiToolTask') else '#8b5ca8' if row['name'] == 'SetModuleDependencies'
             else '#d28a2d' if row['name'] in ('Link', 'LIB') else '#388563')
    label = html.escape(f"{pathlib.Path(row['file']).stem} {row['name']} {row['seconds']:.3f}s @ {row['start_s']:.3f}s")
    svg += [f'<rect x="{x:.2f}" y="{y}" width="{w:.2f}" height="23" fill="{color}"><title>{label}</title></rect>']
svg += ['</g></svg>']
(directory / 'timeline.svg').write_text('\n'.join(svg), encoding='utf-8')
print('Wrote hotspots.md and timeline.svg')
