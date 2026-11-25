"""Offline run and snapshot loader for M5 comparison, reconciliation, and trend analysis."""

import json
from pathlib import Path

kMiB = 1024 ** 2


def ReadJson(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def ReadOptionalJson(path):
    p = Path(path)
    if not p.is_file():
        return None
    return ReadJson(p)


def ReadOptionalJsonl(path, max_rows=None):
    p = Path(path)
    if not p.is_file():
        return None
    rows = []
    with p.open(encoding="utf-8-sig") as file:
        for line in file:
            line = line.strip()
            if not line:
                continue
            rows.append(json.loads(line))
            if max_rows is not None and len(rows) >= max_rows:
                break
    return rows


def ParseRunRef(ref):
    """Parse '<run_dir>' or '<run_dir>:<snapshot_id>' safely with Windows drive letters."""
    text = str(ref)
    direct = Path(text)
    if direct.exists():
        return direct.resolve(), None
    colon_idx = text.rfind(":")
    # Ignore drive-letter colons such as 'C:\\...' (index <= 1).
    if colon_idx > 1:
        prefix = text[:colon_idx]
        snap_id = text[colon_idx + 1:]
        if snap_id and "\\" not in snap_id and "/" not in snap_id:
            return Path(prefix).resolve(), snap_id
    return direct.resolve(), None


def _ResolveSnapshotPaths(run_dir, snapshot_id=None):
    if snapshot_id:
        snap_dir = run_dir / "snapshots" / snapshot_id
        if (snap_dir / "memory.json").is_file():
            return snap_dir, snap_dir / "memory.json"
    return run_dir, run_dir / "memory.json"


def LoadRunBundle(ref):
    """Load manifest, snapshot, and auxiliary artifacts for an offline run reference."""
    if isinstance(ref, dict) and "snapshot" in ref and "manifest" in ref:
        return ref
    run_dir, snapshot_id = ParseRunRef(ref)
    if not run_dir.is_dir():
        raise FileNotFoundError(f"Run directory not found: {run_dir}")
    snap_root, memory_path = _ResolveSnapshotPaths(run_dir, snapshot_id)
    if not memory_path.is_file():
        raise FileNotFoundError(f"Snapshot memory.json not found in {snap_root}")
    snapshot = ReadJson(memory_path)
    if snapshot_id and snapshot.get("snapshot_id") != snapshot_id:
        raise ValueError(f"Snapshot {snapshot_id!r} not found in {run_dir} (found {snapshot.get('snapshot_id')!r})")
    manifest_path = snap_root / "manifest.json"
    if not manifest_path.is_file():
        manifest_path = run_dir / "manifest.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Manifest manifest.json not found in {run_dir}")
    manifest = ReadJson(manifest_path)

    evidence_by_id = {item["id"]: item for item in manifest.get("evidence", [])}
    raw_dir = snap_root if (snap_root / "raw").is_dir() else run_dir
    engine_stats = ReadOptionalJson(raw_dir / "raw/engine_stats.json")
    engine_inventory = ReadOptionalJson(raw_dir / "raw/engine_inventory.json")
    process_samples = ReadOptionalJson(raw_dir / "raw/process.json")
    capture_meta = ReadOptionalJson(raw_dir / "raw/capture.json")
    source_manifest = ReadOptionalJson(raw_dir / "raw/import-manifest.json")

    return {
        "run_dir": run_dir,
        "snapshot_dir": snap_root,
        "snapshot_id": snapshot.get("snapshot_id", "s001"),
        "run_id": snapshot.get("run_id") or manifest.get("run_id"),
        "manifest": manifest,
        "snapshot": snapshot,
        "evidence_by_id": evidence_by_id,
        "heap_accounting": ReadOptionalJson(snap_root / "heap_accounting.json"),
        "heap_coverage": ReadOptionalJson(snap_root / "coverage.json"),
        "heap_top": ReadOptionalJson(snap_root / "heap_top.json"),
        "vad_coverage": ReadOptionalJson(snap_root / "vad_coverage.json"),
        "vad_origins": ReadOptionalJson(snap_root / "vad_origins.json"),
        "vad_regions": ReadOptionalJson(snap_root / "vad_regions.json"),
        "engine_stats": engine_stats,
        "engine_inventory": engine_inventory,
        "process_samples": process_samples,
        "capture_meta": capture_meta,
        "source_manifest": source_manifest,
    }


def _SortKey(bundle):
    snap = bundle["snapshot"]
    coll = snap.get("collection", {})
    start = coll.get("start_utc")
    if isinstance(start, str):
        return (0, start, str(bundle["snapshot_dir"]))
    m_start = bundle["manifest"].get("start_utc")
    if isinstance(m_start, str):
        return (1, m_start, str(bundle["snapshot_dir"]))
    return (2, str(bundle["snapshot_dir"]), bundle["snapshot_id"])


def LoadSeriesBundles(run_refs):
    """Load an ordered sequence of run bundles from explicit refs, snapshots/ dir, or child run dirs."""
    bundles = []
    for ref in run_refs:
        run_dir, snap_id = ParseRunRef(ref)
        if snap_id or (run_dir / "memory.json").is_file():
            snaps_dir = run_dir / "snapshots"
            if snap_id is None and snaps_dir.is_dir():
                sub_snaps = sorted(p for p in snaps_dir.iterdir() if p.is_dir() and (p / "memory.json").is_file())
                if sub_snaps:
                    for sub in sub_snaps:
                        bundles.append(LoadRunBundle(f"{run_dir}:{sub.name}"))
                    continue
            bundles.append(LoadRunBundle(ref))
            continue
        snaps_dir = run_dir / "snapshots"
        if snaps_dir.is_dir():
            sub_snaps = sorted(p for p in snaps_dir.iterdir() if p.is_dir() and (p / "memory.json").is_file())
            for sub in sub_snaps:
                bundles.append(LoadRunBundle(f"{run_dir}:{sub.name}"))
            continue
        if run_dir.is_dir():
            children = [p for p in run_dir.iterdir() if p.is_dir() and (p / "memory.json").is_file()]
            if children:
                loaded = [LoadRunBundle(child) for child in children]
                loaded.sort(key=_SortKey)
                bundles.extend(loaded)
                continue
        raise FileNotFoundError(f"No memory.json snapshots found at {ref}")
    return bundles
