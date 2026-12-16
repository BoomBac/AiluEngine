"""Blender-free deterministic tests for report lifecycle, partial sends, waits and failure cleanup."""
import argparse
import importlib
import json
import os
from pathlib import Path
import sys
import time
import types
from unittest import mock


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    os.environ["AILU_BLENDER_DIAGNOSTICS_DIR"] = str(output)
    os.environ["AILU_BLENDER_DIAGNOSTICS"] = "1"
    os.environ["PYTHONDONTWRITEBYTECODE"] = "1"
    sys.dont_write_bytecode = True
    root = Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link"
    package = types.ModuleType("ailu_live_link")
    package.__path__ = [str(root)]
    sys.modules["ailu_live_link"] = package
    diagnostics = importlib.import_module("ailu_live_link.diagnostics")
    connection = importlib.import_module("ailu_live_link.connection")

    class Socket:
        def __init__(self):
            self.calls = 0

        def send(self, data):
            self.calls += 1
            if self.calls == 1:
                return min(3, len(data))
            if self.calls == 2:
                raise BlockingIOError()
            return len(data)

        def close(self):
            pass

    def Client():
        client = connection.LinkConnection()
        client._running = True
        client.status = "Connected"
        client._active_socket = Socket()
        client.poll = lambda: None
        return client

    with diagnostics.Export("source-guid", "fixture.blend") as normal:
        client = Client()
        batch = client.begin_diagnostic_batch("full_sync")
        assert client.send(90, b"fixture-payload")
        with diagnostics.Measure("nested_parent"):
            with diagnostics.Measure("nested_child", "fixture"):
                time.sleep(0.002)
        client._flush()
        assert client._wire_offset == 3
        client.end_diagnostic_batch(batch, 1.0, {"fixture": 1.0})
        time.sleep(0.02)
        client._flush()
        assert not client._diagnostic_batches and not client._diagnostic_packets
        for index in range(100):
            normal.Record("topk", index / 1000, resource=str(index))
        assert len(normal.slow_items) == 10
    report = json.loads((normal.directory / "blender_summary.json").read_text())
    assert report["status"] == "sender_drained"
    assert report["transport"]["socket_would_block_count"] == 1
    assert report["transport"]["packet_inflight_us"] >= 20000
    assert report["transport"]["final_drain_us"] >= 20000
    assert report["transport"]["queue_bytes_highwater"] == len(b"fixture-payload") + 20
    assert report["phases"]["nested_parent"]["total_us"] >= report["phases"]["nested_child"]["total_us"] >= 0

    with diagnostics.Export("source-guid") as waited:
        client = Client()
        batch = client.begin_diagnostic_batch("capacity")
        client._queued_bytes = 256 * 1024 * 1024
        def release():
            time.sleep(0.003)
            client._queued_bytes = 0
        client.poll = release
        assert client._wait_for_send_capacity(1)
        client.end_diagnostic_batch(batch, 1.0, {})
    report = json.loads((waited.directory / "blender_summary.json").read_text())
    assert report["transport"]["capacity_wait_count"] == 1
    assert report["transport"]["capacity_wait_us"] >= 3000
    assert report["transport"]["capacity_wait_max_us"] > 0

    with diagnostics.Export("source-guid") as disconnected:
        client = Client()
        client.begin_diagnostic_batch("disconnect")
        client.send(90, b"pending")
        client.disconnect()
    assert json.loads((disconnected.directory / "blender_summary.json").read_text())["status"] == "failed"
    assert not client._diagnostic_batches and not client._diagnostic_packets

    try:
        with diagnostics.Export("source-guid") as failed:
            with diagnostics.Measure("injected_failure", "bad-resource", checkpoint=True):
                partial = json.loads((failed.directory / "blender_partial.json").read_text())
                assert partial["current"]["resource"] == "bad-resource"
                raise RuntimeError("injected failure")
    except RuntimeError:
        pass
    report = json.loads((failed.directory / "blender_summary.json").read_text())
    assert report["status"] == "failed" and report["error"] == "injected failure"
    assert diagnostics.Current() is None

    # A collector failure before inserting a phase must not produce a KeyError in Measure's finally.
    with diagnostics.Export("source-guid") as collector_failed:
        previous_current = collector_failed.current
        with mock.patch.object(collector_failed, "_Record", side_effect=RuntimeError("injected collector failure")):
            with diagnostics.Measure("missing_phase"):
                body_ran = True
        assert body_ran and "missing_phase" not in collector_failed.phases
        assert collector_failed.current == previous_current
    original_error = ValueError("production body error remains original")
    try:
        with diagnostics.Export("source-guid") as record_failed:
            with mock.patch.object(record_failed, "Record", side_effect=RuntimeError("injected Record failure")):
                with diagnostics.Measure("record_failure"):
                    diagnostics.Record("direct_record_failure", 0.001)
                    raise original_error
    except ValueError as caught:
        assert caught is original_error
    else:
        raise AssertionError("Production body exception was swallowed")
    assert diagnostics.Current() is None
    report = json.loads((record_failed.directory / "blender_summary.json").read_text())
    assert report["status"] == "failed" and report["error"] == str(original_error)

    # A file in place of the destination directory deterministically denies report creation without ACL changes.
    blocked_destination = output / "report_destination_is_file"
    blocked_destination.write_text("intentional diagnostic output failure", encoding="utf-8")
    with mock.patch.dict(os.environ, {"AILU_BLENDER_DIAGNOSTICS_DIR": str(blocked_destination)}):
        with diagnostics.Export("source-guid") as unwritable:
            with diagnostics.Measure("unwritable_destination", checkpoint=True):
                output_failure_body_ran = True
        assert output_failure_body_ran and unwritable._warned
    assert diagnostics.Current() is None

    # Closed stdout, setup failure and final report failure cannot block work or replace its exception.
    with mock.patch("builtins.print", side_effect=BrokenPipeError("injected closed stdout")):
        with diagnostics.Export("source-guid"):
            with diagnostics.Measure("broken_pipe", checkpoint=True):
                broken_pipe_body_ran = True
    assert broken_pipe_body_ran and diagnostics.Current() is None
    with diagnostics.Export("outer-source") as outer:
        with mock.patch.object(diagnostics, "SyncRun", side_effect=OSError("injected setup failure")):
            with mock.patch("builtins.print", side_effect=BrokenPipeError("injected setup print failure")):
                with diagnostics.Export("inner-source") as unavailable:
                    assert unavailable is None and diagnostics.Current() is None
                assert diagnostics.Current() is outer
                try:
                    with diagnostics.Export("inner-source"):
                        raise original_error
                except ValueError as caught:
                    assert caught is original_error
                else:
                    raise AssertionError("Setup fallback swallowed body exception")
                assert diagnostics.Current() is outer
    with mock.patch.object(diagnostics.SyncRun, "Write", side_effect=OSError("injected report failure")):
        try:
            with diagnostics.Export("source-guid"):
                with diagnostics.Measure("failed_write", checkpoint=True):
                    raise original_error
        except ValueError as caught:
            assert caught is original_error
        else:
            raise AssertionError("Diagnostic write failure replaced or swallowed body exception")
    assert diagnostics.Current() is None
    (output / "smoke_summary.json").write_text(json.dumps({"status": "PASS", "cases": [
        "normal_partial_send", "capacity_wait", "disconnect", "exception_partial", "bounded_topk", "inclusive_timing",
        "collector_failure_missing_phase", "record_failure_preserves_body_exception", "unwritable_report_destination",
        "broken_pipe_print", "setup_failure_yields_none_restores_owner", "write_failure_preserves_body_exception"]}, indent=2))
    print("DIAGNOSTICS_SMOKE PASS")


if __name__ == "__main__":
    Main()
