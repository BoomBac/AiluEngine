"""Group allocator warnings and correlate optional material lifetime diagnostic addresses."""
import collections
import json
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
text = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
blocks = {}
destroyed = set()
for name, owner, index, address in re.findall(r'MaterialLifetime block name=(.*?) object=(\S+) pass=(\d+) data=(\S+)', text):
    blocks[hex(int(address, 16))] = {'material': name, 'owner': owner.lower(), 'pass': int(index)}
for owner in re.findall(r'MaterialLifetime destroy name=.*? object=(\S+)', text):
    destroyed.add(owner.lower())
leaks = []
for size, address, file, line in re.findall(r'Leak (\d+) bytes at (0x[0-9a-fA-F]+), (.*?):(\d+) \(', text):
    entry = {'bytes': int(size), 'address': address, 'file': file, 'line': int(line)}
    key = hex(int(address, 16))
    if key in blocks:
        entry.update(blocks[key])
        entry['material_destroyed'] = entry['owner'] in destroyed
    leaks.append(entry)
counts = collections.Counter((Path(item['file']).name, item['line'], item['bytes']) for item in leaks)
report = {'count': len(leaks), 'bytes': sum(item['bytes'] for item in leaks),
          'groups': [{'file': key[0], 'line': key[1], 'bytes_each': key[2], 'count': count} for key, count in sorted(counts.items())],
          'leaks': leaks}
(root / 'lifetime_analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps({key: value for key, value in report.items() if key != 'leaks'}, indent=2))
for leak in leaks:
    if 'material' in leak:
        print(json.dumps(leak))
