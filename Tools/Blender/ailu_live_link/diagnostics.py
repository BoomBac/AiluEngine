"""Bounded, best-effort Full Sync diagnostics. No Blender objects are retained by the collector."""
import functools
import json
import os
import sys
import tempfile
import time
import uuid
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path

_active = None


def _Log(message):
    try:
        print(message, flush=True)
    except Exception:
        pass


def _Text(value):
    try:
        return str(value)[:512]
    except Exception:
        return "<unavailable>"


def Current():
    return _active


def Record(name, elapsed, size=0, resource="", reason=""):
    if _active:
        try:
            _active.Record(name, elapsed, size, resource, reason)
        except Exception:
            pass


def Count(name, value=1):
    if _active:
        try:
            _active.counters[name] = _active.counters.get(name, 0) + value
        except Exception:
            pass


def Unique(name, value):
    if _active:
        try:
            values = _active._unique.setdefault(name, set())
            if len(values) < 65536:
                values.add(str(value))
            else:
                _active.counters[name + "_truncated"] = True
            _active.counters[name] = len(values)
        except Exception:
            pass


@contextmanager
def Measure(name, resource="", size=0, checkpoint=False):
    run = _active
    if run is None:
        yield
        return
    started = cpu_started = previous = None
    restore_current = False
    try:
        started = time.perf_counter()
        cpu_started = time.thread_time()
        previous = run.current
        run.current = {"phase": name, "resource": _Text(resource)}
        restore_current = True
        run.Write(force=checkpoint)
        if checkpoint:
            _Log(f"[BlenderLiveLink] Progress run_id={run.run_id} phase={name} resource={_Text(resource)!r}")
    except Exception:
        pass
    try:
        yield
    finally:
        try:
            if started is not None:
                run.Record(name, time.perf_counter() - started, size, resource)
            phase = run.phases.get(name)
            if phase is not None and cpu_started is not None:
                phase["thread_cpu_us"] = phase.get("thread_cpu_us", 0) + max(0, time.thread_time() - cpu_started) * 1e6
        except Exception:
            pass
        finally:
            try:
                if restore_current:
                    run.current = previous
                run.Write()
            except Exception:
                pass


def Timed(name):
    def decorate(function):
        @functools.wraps(function)
        def measured(*args, **kwargs):
            if _active is None:
                return function(*args, **kwargs)
            try:
                resource = getattr(args[0], "name_full", "") if args else ""
            except Exception:
                resource = ""
            with Measure(name, resource):
                return function(*args, **kwargs)
        return measured
    return decorate


class SyncRun:
    def __init__(self, source_session_guid, source="", mode=None):
        self.run_id = str(uuid.uuid4())
        self.source_session_guid = source_session_guid
        self.mode = mode or os.environ.get("AILU_BLENDER_DIAGNOSTICS_MODE", "cold")
        self.source = str(source)
        self.started = time.perf_counter()
        self.start_utc = datetime.now(timezone.utc).isoformat()
        self.phases = {}
        self.counters = {}
        self._unique = {}
        self.slow_items = []
        self.current = {}
        self.status = "generating"
        self.error = ""
        self.transport = {}
        self.generation_done = False
        self.transport_done = False
        self.last_write = 0.0
        self.generation_end = None
        self.transport_end = None
        self._warned = False
        root = os.environ.get("AILU_BLENDER_DIAGNOSTICS_DIR")
        if root is None:
            root = str(Path(os.environ.get("LOCALAPPDATA", tempfile.gettempdir())) / "AiluEngine/Diagnostics/BlenderLiveLink")
        self.directory = Path(root) / self.run_id
        self.enabled = os.environ.get("AILU_BLENDER_DIAGNOSTICS", "1") != "0"

    def Record(self, name, elapsed, size=0, resource="", reason=""):
        try:
            self._Record(name, elapsed, size, resource, reason)
        except Exception:
            pass

    def _Record(self, name, elapsed, size=0, resource="", reason=""):
        duration = max(0.0, elapsed) * 1e6
        phase = self.phases.setdefault(name, {"count": 0, "total_us": 0.0, "max_us": 0.0, "bytes": 0, "semantics": "inclusive"})
        phase["count"] += 1
        phase["total_us"] += duration
        phase["max_us"] = max(phase["max_us"], duration)
        phase["bytes"] += int(size)
        if resource:
            self.slow_items.append({"kind": name, "resource": str(resource)[:512], "duration_us": duration,
                                    "bytes": int(size), "reason": reason})
            self.slow_items.sort(key=lambda value: value["duration_us"], reverse=True)
            del self.slow_items[10:]

    def Write(self, force=False):
        if not self.enabled:
            return
        now = time.perf_counter()
        if not force and now - self.last_write < 5:
            return
        self.last_write = now
        try:
            self.directory.mkdir(parents=True, exist_ok=True)
            report = {"schema_version": 1, "run_id": self.run_id, "source_session_guid": self.source_session_guid,
                      "mode": self.mode, "host_pid": os.getpid(), "source": self.source, "start_utc": self.start_utc,
                      "status": self.status, "error": self.error, "elapsed_us": max(0, now - self.started) * 1e6,
                      "current": self.current, "phases": self.phases, "counters": self.counters, "transport": self.transport,
                      "generation_complete": self.generation_done, "sender_drained": self.transport_done,
                      "versions": {"python": sys.version, "blender": getattr(getattr(sys.modules.get("bpy"), "app", None), "version_string", None)},
                      "config": {"default_bake_resolution": 2048, "bake_device": os.environ.get("AILU_BLENDER_BAKE_DEVICE", "CPU"),
                                 "png_process": os.environ.get("AILU_BLENDER_BAKE_PNG_PROCESS", "AUTO")},
                      "generation_wall_us": None if self.generation_end is None else (self.generation_end - self.started) * 1e6,
                      "generation_to_drain_us": None if self.transport_end is None or self.generation_end is None
                      else max(0, self.transport_end - self.generation_end) * 1e6,
                      "limitations": ["Phases are inclusive and may overlap; do not sum them or accumulated packet queue waits.",
                                      "sender_drained proves local socket submission, not Engine apply or GPU completion.",
                                      "No heartbeat is possible inside a blocking Blender operator; current marks its last safe boundary.",
                                      "Worker encode CPU and duration are unavailable; PNG submit/drain are owner wall time.",
                                      "Unique resource ID sets are capped at 65536 each; *_truncated marks lower-bound counts."],
                      "end_utc": datetime.now(timezone.utc).isoformat() if self.status in {"sender_drained", "failed", "incomplete"} else None}
            self._Atomic("blender_partial.json", report)
            self._Atomic("slow_items.json", {"schema_version": 1, "run_id": self.run_id, "items": self.slow_items})
            if self.generation_done or self.status in {"failed", "incomplete"}:
                self._Atomic("blender_summary.json", report)
        except Exception as error:
            if not self._warned:
                self._warned = True
                _Log(f"[BlenderLiveLink] Diagnostic report unavailable: {error}")

    def _Atomic(self, name, value):
        path = self.directory / name
        temporary = path.with_suffix(path.suffix + ".writing")
        temporary.write_text(json.dumps(value, indent=2), encoding="utf-8")
        os.replace(temporary, path)

    def TransportComplete(self, values, failed=False):
        self.transport = dict(values)
        self.transport_end = time.perf_counter()
        self.transport_done = not failed
        if failed:
            self.status = "failed"
            self.error = self.error or "Transport disconnected or incomplete snapshot"
        elif self.generation_done:
            self.status = "sender_drained"
        self.Write(force=True)


@contextmanager
def Export(source_session_guid, source=""):
    global _active
    previous = _active
    try:
        run = SyncRun(source_session_guid, source)
    except Exception as error:
        _Log(f"[BlenderLiveLink] Diagnostic initialization unavailable: {_Text(error)}")
        _active = None
        try:
            yield None
        finally:
            _active = previous
        return
    _active = run if run.enabled else None
    try:
        run.Write(force=True)
        if run.enabled:
            _Log(f"[BlenderLiveLink] Diagnostics run_id={run.run_id} report={run.directory}")
    except Exception:
        pass
    try:
        yield run
    except BaseException as error:
        try:
            run.status = "failed"
            run.error = _Text(error)
        except Exception:
            pass
        raise
    finally:
        try:
            run.generation_end = time.perf_counter()
            run.generation_done = True
            if run.status != "failed":
                run.status = "sender_drained" if run.transport_done else "awaiting_drain"
            run.current = {}
            run.Write(force=True)
        except Exception:
            pass
        finally:
            _active = previous
