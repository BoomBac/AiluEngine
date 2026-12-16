"""Attach source declaration candidates to the measured Top30, without inventing ETW source lines.

Build Insights supplies specialization names and active file scopes, not exact instantiation
lines. Text matches below are navigation aids, not proof that a line caused an event.
"""
import json
import pathlib
import re
import sys


def Main(directory):
    def Read(name):
        return json.loads((directory / (name + '.json')).read_text(encoding='utf-8-sig'))

    repository = pathlib.Path(Read('capture')['repository'])
    include_directory = pathlib.Path(Read('environment')['compiler']).parents[3] / 'include'
    templates = Read('templates-top30')
    requests = set()
    for row in templates:
        requests.update(re.findall(r'Ailu::([\w:]+)', row['name']))
        primary = re.search(r'^(?:class |struct |const bool )?(?:std::)?(\w+)(?:<|\s+__cdecl)', row['name'])
        if primary:
            requests.add(primary.group(1))
        function = re.search(r'__cdecl std::(\w+)<', row['name'])
        if function:
            requests.add(function.group(1))
    leaves = {value.rsplit('::', 1)[-1] for value in requests}
    candidates = {value: [] for value in leaves}
    paths = sorted(set(path for root in (repository / 'Engine/Inc', repository / 'Editor/Inc', include_directory)
                       for path in root.rglob('*') if path.is_file() and
                       ((root == include_directory and path.parent == include_directory) or
                        (root != include_directory and path.suffix in ('.h', '.hpp', '.inl'))) and
                       '/generated/' not in path.as_posix()))
    declaration = re.compile(r'^\s*(?:class|struct|concept|enum(?:\s+class)?)\s+(?:AILU_API\s+)?(\w+)\b')
    variable = re.compile(r'^\s*(?:inline\s+)?(?:constexpr|const)\s+bool\s+(\w+)\b')
    function_pattern = re.compile(r'\b(_Idl_distance|_Variant_raw_visit_noexcept|_Is_from_primary)\b')
    for path in paths:
        for number, line in enumerate(path.read_text(encoding='utf-8-sig', errors='replace').splitlines(), 1):
            for match in list(declaration.finditer(line)) + list(variable.finditer(line)) + list(function_pattern.finditer(line)):
                symbol = match.group(1)
                if symbol in candidates:
                    site = dict(path=str(path), line=number, text=line.strip()[:240])
                    if site not in candidates[symbol]:
                        candidates[symbol].append(site)
    for sites in candidates.values():
        sites.sort(key=lambda site: (site['text'].endswith(';') and '{' not in site['text'] and '=' not in site['text'],
                                     site['path'], site['line']))
    results = []
    for index, row in enumerate(templates, 1):
        symbols = [value.rsplit('::', 1)[-1] for value in re.findall(r'Ailu::([\w:]+)', row['name'])]
        primary = re.search(r'^(?:class |struct |const bool )?(?:std::)?(\w+)(?:<|\s+__cdecl)', row['name'])
        function = re.search(r'__cdecl std::(\w+)<', row['name'])
        symbols += [match.group(1) for match in (primary, function) if match]
        sites = []
        for symbol in dict.fromkeys(symbols):
            for site in candidates.get(symbol, [])[:5]:
                if site not in sites:
                    sites.append(site)
        results.append(dict(rank=index, name=row['name'], inclusive_s=row['inclusive_s'], exclusive_s=row['exclusive_s'],
                            events=row['events'], tu_count=row['tu_count'], active_files=[value for value in row['files'] if value],
                            declaration_candidates=sites, exact_instantiation_line_available=False))
    (directory / 'template-source-locations.json').write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding='utf-8')
    lines = ['# Top30 模板源码导航', '',
             '时间与事件数来自本轮 SDK；声明位置来自文本扫描，属于导航候选。活动文件不是定义文件，空活动范围不能补造触发行号。', '',
             '| # | specialization（缩略） | inclusive / exclusive 秒 | 事件 / TU数 | 声明候选 | 实际活动文件示例 |',
             '| --- | --- | --- | --- | --- | --- |']
    for row in results:
        links = [f"[{pathlib.Path(site['path']).name}:{site['line']}]({pathlib.Path(site['path']).as_posix()}:{site['line']})"
                 for site in row['declaration_candidates'][:4]]
        name = row['name'][:180].replace('|', '&#124;').replace('<', '&lt;').replace('>', '&gt;')
        files = '; '.join(pathlib.Path(value).name for value in row['active_files'][:2]) or '事件无活动文件范围'
        lines.append(f"| {row['rank']} | {name} | {row['inclusive_s']:.3f} / {row['exclusive_s']:.3f} | "
                     f"{row['events']} / {row['tu_count']} | {'; '.join(links) or '未定位'} | {files} |")
    (directory / 'template-source-locations.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(f'Located declaration candidates for {sum(bool(row["declaration_candidates"]) for row in results)}/30 specializations')


if __name__ == '__main__':
    Main(pathlib.Path(sys.argv[1]))
