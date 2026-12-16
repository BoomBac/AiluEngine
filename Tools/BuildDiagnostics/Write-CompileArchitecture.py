"""Supplement a verified capture with project references, PCH evidence and first-party impact.

No build, source mutation or hypothetical wall-clock saving is performed. XML references are
restricted to captured projects, but their conditions are not evaluated; use binlog for actual scheduling.
"""
import collections
import json
import ntpath
import pathlib
import sys


def Normalize(value):
    return ntpath.normpath(value).replace('\\', '/').lower()


def Table(columns, rows):
    return '\n'.join(['| ' + ' | '.join(columns) + ' |', '| ' + ' | '.join(['---'] * len(columns)) + ' |'] +
                     ['| ' + ' | '.join(str(value).replace('|', '\\|').replace('\n', ' ') for value in row) + ' |' for row in rows])


def Main(directory):
    def Read(name):
        return json.loads((directory / (name + '.json')).read_text(encoding='utf-8-sig'))

    capture = Read('capture')
    if any(capture.get(key) != 0 for key in ('start_exit_code', 'build_exit_code', 'stop_exit_code', 'analyze_exit_code')):
        raise RuntimeError('A successful capture is required.')
    repository = Normalize(capture['repository']) + '/'
    projects = Read('project-inventory')
    project_paths = {Normalize(row['project']): row for row in projects}
    source_projects = collections.defaultdict(set)
    graph = []
    for row in projects:
        project = row['project']
        name = ntpath.basename(project)
        for source in row['sources']:
            source_projects[Normalize(ntpath.join(ntpath.dirname(project), source))].add(name)
        references = []
        for reference in row['references']:
            path = Normalize(ntpath.join(ntpath.dirname(project), reference))
            if path in project_paths:
                references.append(project_paths[path]['project'])
        graph.append(dict(project=project, captured_references=references, debug_compile_settings=row['debug_compile_settings']))
    (directory / 'captured-project-graph.json').write_text(json.dumps(graph, ensure_ascii=False, indent=2), encoding='utf-8')

    def Short(path):
        return path.replace('\\', '/')[len(repository):] if Normalize(path).startswith(repository) else path.replace('\\', '/')

    def SourceProjects(sources):
        return ', '.join(sorted(set().union(*(source_projects[Normalize(source)] for source in sources))))

    def FirstParty(path):
        return Normalize(path).startswith(repository) and '/engine/ext/' not in Normalize(path)

    headers = [row for row in Read('headers') if FirstParty(row['path'])]
    impacts = Read('header-invalidation')
    instances = Read('compile-instances')
    pch_instances = [row for row in instances if ntpath.basename(row['path']).lower().startswith('cmake_pch.')]
    work_groups = {}
    for row in instances:
        item = work_groups.setdefault(Normalize(row['directory']), dict(directory=row['directory'], fe_s=0.0, be_s=0.0, instances=0))
        item['fe_s'] += row['fe_s']
        item['be_s'] += row['be_s']
        item['instances'] += 1
    work_rows = sorted(work_groups.values(), key=lambda row: -(row['fe_s'] + row['be_s']))
    (directory / 'project-compile-work.json').write_text(json.dumps(work_rows, ensure_ascii=False, indent=2), encoding='utf-8')
    commands = Read('commands')
    context_projects = {(row['node'], row['project']): row['file'] for row in Read('msbuild-spans') if row['category'] == 'Project'}
    pch_commands = [dict(node=row['node'], project_context_id=row['project'],
                         project_file=context_projects.get((row['node'], row['project']), ''), command=row['command']) for row in commands
                    if row.get('name') in ('CL', 'MultiToolTask') and any(flag in row['command'].lower() for flag in ('/yc', '/yu'))]
    (directory / 'pch-evidence.json').write_text(json.dumps(dict(instances=pch_instances, commands=pch_commands),
                                                          ensure_ascii=False, indent=2), encoding='utf-8')
    lines = ['# 编译架构证据补充', '', '由 Write-CompileArchitecture.py 从本轮产物生成。单位为秒。', '',
             '## 已采集工程的引用关系', '',
             '只列本轮实际出现过的工程；边来自 vcxproj，未求值条件，因此不是 TU ready-time 关键路径 DAG。方向为工程 → 依赖。', '',
             Table(['工程', '本轮范围内的依赖'], [[ntpath.basename(row['project']), ', '.join(ntpath.basename(path)
                    for path in row['captured_references'])] for row in graph]), '',
             '## 编译目录累计工作量', '',
             '按根 compiler invocation 的工作目录归组，含 C/C++ 与 PCH 创建；这是 FE/BE elapsed 累计，不是工程墙钟。', '',
             Table(['目录', '实例数', 'FE work', 'BE work'], [[row['directory'], row['instances'], f"{row['fe_s']:.3f}",
                    f"{row['be_s']:.3f}"] for row in work_rows]), '',
             '## 第一方 Top30 头文件与工程范围', '',
             'exclusive 为 SDK 定义；TU 数按源码路径去重。工程范围按 vcxproj 源列表交叉映射，可能包含条件源。', '',
             Table(['头文件', 'inclusive', 'exclusive', '解析事件', 'FE passes', 'TU数', '工程范围'],
                   [[Short(row['path']), f"{row['inclusive_s']:.3f}", f"{row['exclusive_s']:.3f}", row['events'],
                     row['pass_count'], row['tu_count'], SourceProjects(row['tus'])] for row in headers[:30]]), '',
             '## PCH 创建实例', '', 'PCH FE+BE 是创建的累计 elapsed；不能加到其消费者的墙钟。使用者证据见 pch-evidence.json 的 /Yu 命令。', '',
             '命令筛选覆盖 CL/MultiToolTask 的可见 /Yc、/Yu 参数，未展开响应文件；缺少命中不证明没有使用 PCH。', '',
             Table(['源码', '目录', 'FE', 'BE', 'work'], [[Short(row['path']), row['directory'], f"{row['fe_s']:.3f}",
                    f"{row['be_s']:.3f}", f"{row['work_s']:.3f}"] for row in pch_instances]), '',
             '## 公共头失效预测 Top30', '',
             'CL tlog 的反向依赖闭包，含 PCH 输出传播；多源 tracking block 可能高估。未触碰头或测量增量构建。', '',
             Table(['头文件', '直接源', '传递源', '经PCH', '工程范围'],
                   [[Short(row['header']), row['direct_source_count'], row['affected_source_count'], row['through_pch'],
                     SourceProjects(row['affected_sources'])] for row in impacts[:30]])]
    (directory / 'architecture-evidence.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print('Wrote captured-project-graph.json, pch-evidence.json and architecture-evidence.md')


if __name__ == '__main__':
    Main(pathlib.Path(sys.argv[1]))
