"""CPU contract checks: same-stamp bytes, graph properties, output corruption and PNG ready barriers."""
import argparse
import importlib
import json
import os
from pathlib import Path
import sys
from types import ModuleType, SimpleNamespace


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    source_root = Path(__file__).resolve().parents[2] / 'Tools/Blender/ailu_live_link'
    package = ModuleType('ailu_live_link')
    package.__path__ = [str(source_root)]
    sys.modules['ailu_live_link'] = package
    sys.modules['bpy'] = SimpleNamespace()
    proof = importlib.import_module('ailu_live_link.bake_cache_proof')
    encoder = importlib.import_module('ailu_live_link.png_encoder')
    checks = []
    def Check(name, condition):
        checks.append({'name': name, 'pass': bool(condition)})
        if not condition:
            raise AssertionError(name)

    source = args.output / 'source.bin'
    source.write_bytes(b'first-source')
    stamp = source.stat()
    first = proof.File(source)
    source.write_bytes(b'other-source')
    os.utime(source, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
    Check('same_size_mtime_source_rewrite_detected', source.stat().st_size == stamp.st_size and
          source.stat().st_mtime_ns == stamp.st_mtime_ns and first != proof.File(source))
    payload = {'material_guid': 'fixture', 'base_color_path': str(source)}
    before = proof.Outputs(payload)
    source.write_bytes(b'third-source')
    os.utime(source, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
    Check('same_size_mtime_output_rewrite_detected', before != proof.Outputs(payload))
    source.unlink()
    try:
        proof.Outputs(payload)
        Check('missing_output_rejects', False)
    except FileNotFoundError:
        Check('missing_output_rejects', True)

    prop = SimpleNamespace(identifier='operation', type='ENUM', is_readonly=False)
    node = SimpleNamespace(bl_idname='ShaderNodeMath', type='MATH', name='Math', operation='ADD',
                           bl_rna=SimpleNamespace(properties=[prop]), inputs=[], outputs=[SimpleNamespace(identifier='Value', default_value=0.5)])
    tree = SimpleNamespace(as_pointer=lambda: 1, nodes=[node], links=[])
    graph = proof.Digest(proof.Tree(tree, {}, None))
    node.operation = 'MULTIPLY'
    Check('node_operation_changes_proof', graph != proof.Digest(proof.Tree(tree, {}, None)))
    graph = proof.Digest(proof.Tree(tree, {}, None))
    node.outputs[0].default_value += 1e-9
    Check('output_default_changes_without_rounding', graph != proof.Digest(proof.Tree(tree, {}, None)))
    node.bl_idname = 'UnknownNode'
    try:
        proof.Tree(tree, {}, None)
        Check('unknown_node_is_unproven', False)
    except ValueError:
        Check('unknown_node_is_unproven', True)

    worker = encoder.PngEncoder.__new__(encoder.PngEncoder)
    worker._paths = {str(source)}
    worker._process = SimpleNamespace(poll=lambda: 7)
    worker._log_path = str(args.output / 'absent-worker.log')
    source.write_bytes(b'partial-png')
    try:
        worker.WaitPaths(payload)
        Check('file_without_ready_not_reusable', False)
    except RuntimeError:
        Check('file_without_ready_not_reusable', True)
    Path(str(source) + '.done').write_text('ready', encoding='ascii')
    worker.WaitPaths(payload)
    Check('ready_barrier_allows_completed_file', True)
    report = {'status': 'PASS', 'checks': checks, 'scope': 'Pure CPU contracts; Blender bake/native invalidation separate.'}
    (args.output / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': 'PASS', 'checks': len(checks)}))


if __name__ == '__main__':
    Main()
