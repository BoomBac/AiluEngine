"""Capture command output/exit to fresh evidence without relying on inherited console streams."""
import argparse
import json
from pathlib import Path
import subprocess
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', required=True, type=Path)
parser.add_argument('command', nargs=argparse.REMAINDER)
options = parser.parse_args()
command = options.command[1:] if options.command[:1] == ['--'] else options.command
output = options.output.resolve()
root = Path('F:/AiluEngine/TestArtifacts').resolve()
if not command or not output.is_relative_to(root) or output == root:
    raise SystemExit('Use explicit command and fresh directory under TestArtifacts')
output.mkdir(parents=True, exist_ok=False)
started = time.monotonic()
with (output / 'stdout.log').open('wb') as stdout, (output / 'stderr.log').open('wb') as stderr:
    result = subprocess.run(command, stdout=stdout, stderr=stderr, check=False)
record = dict(command=command, exit_code=result.returncode, duration_seconds=time.monotonic() - started)
(output / 'capture.json').write_text(json.dumps(record, indent=2) + '\n', encoding='utf-8')
print(json.dumps(record))
raise SystemExit(result.returncode)
