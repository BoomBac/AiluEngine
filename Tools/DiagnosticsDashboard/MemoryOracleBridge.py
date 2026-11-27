"""隔离 import 名称空间，仅调用既有 MemoryDiagnostics 离线 oracle，stdout 为原结果。"""
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools/MemoryDiagnostics"))
from analysis.run_loader import LoadRunBundle
from analysis.reconcile import ReconcileRun

if __name__ == "__main__":
    bundle = LoadRunBundle(sys.argv[1])
    print(json.dumps(ReconcileRun(bundle, domain="engine"), ensure_ascii=False, allow_nan=False))
