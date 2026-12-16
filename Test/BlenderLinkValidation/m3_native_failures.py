"""Bounded negative wire cases on the Performance Runner's owned Editor; no Blender or Editor controller.

Run is called inside the parent's execution lock after its original replay socket is closed. Every Begin
gets a fresh diagnostic run ID; original packets/source files are read only. The only child is one RPC observer.
"""
import argparse
import copy
import ctypes
import json
import os
from pathlib import Path
import shutil
import socket
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Test"))
sys.path.insert(0, str(Path(__file__).parent))
import BlenderLinkPerformance as performance
import runner as lifecycle


class Unsupported(RuntimeError):
    pass


def ReadJson(path):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (FileNotFoundError, PermissionError, json.JSONDecodeError):
        return None


def Write(path, value):
    temporary = path.with_name(path.name + ".writing")
    temporary.write_text(json.dumps(value, indent=2), encoding="utf-8")
    deadline = time.monotonic() + 5
    while True:
        try:
            temporary.replace(path)
            return
        except PermissionError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(.01)


class LockedFile:
    """Allow readers/backup copies, deny replacement/writers; release only this owned test handle."""
    def __init__(self, path):
        self.path, self.handle = Path(path), None

    def __enter__(self):
        if os.name != "nt":
            raise Unsupported("Native fault fixture requires Win32 file sharing semantics")
        self.kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        self.kernel.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
                                           ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
        self.kernel.CreateFileW.restype = ctypes.c_void_p
        self.kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        self.kernel.CloseHandle.restype = ctypes.c_int
        self.handle = self.kernel.CreateFileW(str(self.path), 0x80000000, 1, None, 3, 0x80, None)
        if self.handle == ctypes.c_void_p(-1).value:
            self.handle = None
            raise ctypes.WinError(ctypes.get_last_error())
        return self

    def __exit__(self, *_):
        if self.handle is not None:
            if not self.kernel.CloseHandle(self.handle):
                raise ctypes.WinError(ctypes.get_last_error())
            self.handle = None


def LastSnapshot(filename):
    current, complete, prepared_bytes = None, None, 0
    for _, kind, sequence, payload in performance.packet_records(filename):
        if kind == 10:
            if current is not None:
                raise ValueError("Crossed baseline Begin")
            current = []
            prepared_bytes = 0
        if current is not None:
            current.append((kind, payload))
            prepared_bytes += len(payload)
            if prepared_bytes > 64 * 1024 * 1024 or len(current) > 2048:
                raise Unsupported("Negative fixture baseline exceeds bounded wire budget")
        if kind == 11:
            if current is None:
                raise ValueError("Baseline End without Begin")
            complete, current = current, None
    if current is not None or not complete:
        raise ValueError("Negative fixture requires a complete baseline snapshot")
    return complete


def Run(project, output, port, baseline_packets, owned_editor_pid, *, engine_log, diagnostics, timeout=60, env=None):
    project, output = Path(project).resolve(), Path(output).resolve()
    if project.is_file():
        project = project.parent
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Negative artifacts must be inside F:/AiluEngine/TestArtifacts")
    if lifecycle.RUN_LOCK is None:
        raise RuntimeError("Caller must hold the existing Blender Link Validation execution lock")
    if output.exists() and any(output.iterdir()):
        raise FileExistsError("Refusing to replace prior negative evidence: " + str(output))
    output.mkdir(parents=True, exist_ok=True)
    timeout = min(float(timeout), 60.)
    if timeout <= 0:
        raise ValueError("Step timeout must be positive")
    diagnostics, engine_log = Path(diagnostics), Path(engine_log)
    report = {"schema_version": 1, "status": "INCOMPLETE", "run_id": str(uuid.uuid4()), "steps": [], "checks": [],
              "editor_pid": int(owned_editor_pid), "observer_pid": None, "observer_exited": False,
              "baseline_packets": str(baseline_packets), "baseline_sha256": lifecycle.sha256(Path(baseline_packets)),
              "limits": ["Expected negative Apply failures are isolated from baseline performance run IDs.",
                         "Requires Editor launch with AILU_BLENDER_ASSET_BATCH=force; default single policy is not a group rollback test.",
                         "Read-only CPU inspections and file hashes; no GPU completion/visual claim.",
                         "Environment component-enabled and Plugin private world revision are not exposed; no direct assertion on those fields.",
                         "Publication-prefix/incomplete injection and process-kill recovery remain separate Asset fixtures.",
                         "FullSync restoration can create new durable mesh GUIDs; exact geometry and material bindings remain required."]}
    summary_path = output / "m3_native_failures.json"
    peer = observer = log = wire = None
    sequence, command_index = 0, 0
    baseline = baseline_disk = config = snapshot = None
    restored = True
    step_deadline = None

    def FlushReport():
        Write(summary_path, report)

    def Wait(predicate, label, seconds=None):
        deadline = time.monotonic() + (timeout if seconds is None else min(seconds, timeout))
        if step_deadline is not None:
            deadline = min(deadline, step_deadline)
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            if observer is not None and observer.poll() is not None:
                # The observer may publish its ack and exit between the first read and poll.
                value = predicate()
                if value:
                    return value
                raise RuntimeError("RPC observer exited while waiting for " + label)
            time.sleep(.025)
        raise TimeoutError(label)

    def Observe(op, **arguments):
        nonlocal command_index
        command_index += 1
        token = f"{command_index:03d}_{op}"
        command = {"token": token, "run_id": report["run_id"], "op": op, **arguments}
        Write(output / ("command_" + token + ".json"), command)
        Write(output / "observer_command.json", command)
        ack = Wait(lambda: ReadJson(output / ("observer_ack_" + token + ".json")), "RPC " + token)
        if ack.get("token") != token or ack.get("run_id") != report["run_id"] or ack.get("status") != "PASS":
            raise RuntimeError("Observer rejected " + token + ": " + json.dumps(ack))
        return ack["actual"]

    def Send(kind, value):
        nonlocal sequence
        if step_deadline is not None:
            remaining = step_deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("Negative step deadline before wire send")
            peer.settimeout(remaining)
        sequence += 1
        payload = value if isinstance(value, bytes) else json.dumps(value, separators=(",", ":")).encode()
        packet = performance.HEADER.pack(0x4B4C4C41, 1, kind, len(payload), sequence) + payload
        peer.sendall(packet)
        wire.write(packet)
        wire.flush()
        return sequence

    def ClosePeer():
        nonlocal peer
        if peer is not None:
            peer.close()
            peer = None

    def Connect():
        nonlocal peer
        deadline = time.monotonic() + min(timeout, 10)
        if step_deadline is not None:
            deadline = min(deadline, step_deadline)
        while time.monotonic() < deadline:
            try:
                peer = socket.create_connection(("127.0.0.1", int(port)), timeout=min(timeout, 5))
                peer.settimeout(timeout)
                Send(1, {"client": "BlenderLinkM3Negative", "features": performance.FEATURES})
                header = performance.HEADER.unpack(performance.receive_exact(peer, performance.HEADER.size))
                reply = json.loads(performance.receive_exact(peer, header[3]))
                if header[:3] == (0x4B4C4C41, 1, 2) and reply.get("accepted"):
                    return
            except (ConnectionError, OSError):
                pass
            ClosePeer()
            time.sleep(.025)
        raise TimeoutError("Existing Editor did not accept the negative peer")

    def Begin(label):
        value = copy.deepcopy(json.loads(snapshot[0][1]))
        value.update(run_id=str(uuid.uuid4()), mode="m3_negative_" + label)
        Send(10, value)
        return value["run_id"]

    def Receipt(run_id, predicate):
        path = diagnostics / run_id / "engine_summary.json"
        def Current():
            value = ReadJson(path)
            return value if value and value.get("run_id") == run_id and value.get("matched_run_id") and predicate(value) else None
        value = Wait(Current, "Engine-applied receipt " + run_id)
        Write(output / ("receipt_" + run_id + ".json"), value)
        return value

    def Disk():
        scope = project / "Assets/BlenderLiveLink" / config["session_guid"]
        library = project / "Library"
        files = [library / "AssetDatabase.json", *library.glob("AssetDatabase.json.*"), *scope.rglob("*")]
        result, total = {}, 0
        for filename in sorted(path for path in files if path.is_file()):
            if step_deadline is not None and time.monotonic() >= step_deadline:
                raise TimeoutError("Negative step disk hashing deadline")
            total += filename.stat().st_size
            if len(result) >= 1024 or total > 512 * 1024 * 1024:
                raise Unsupported("Negative fixture disk hashing exceeds bounded project budget")
            result[filename.relative_to(project).as_posix()] = {"bytes": filename.stat().st_size, "sha256": lifecycle.sha256(filename)}
        return result

    def Check(name, passed, **evidence):
        report["checks"].append({"check": name, "passed": bool(passed), **evidence})
        if not passed:
            raise AssertionError(name)

    def Step(name, action):
        nonlocal step_deadline
        item = {"name": name, "status": "INCOMPLETE"}
        report["steps"].append(item)
        started = time.perf_counter()
        previous_deadline, step_deadline = step_deadline, time.monotonic() + timeout
        try:
            item["actual"] = action()
            item["status"] = "PASS"
        except Exception as error:
            item.update(status="INCONCLUSIVE" if isinstance(error, Unsupported) else "FAIL", error=f"{type(error).__name__}: {error}")
            raise
        finally:
            step_deadline = previous_deadline
            item["wall_us"] = (time.perf_counter() - started) * 1e6
            FlushReport()

    def Restore():
        nonlocal restored
        if peer is None:
            Connect()
        run_id = Begin("restore")
        for kind, payload in snapshot[1:]:
            Send(kind, payload)
        receipt = Receipt(run_id, lambda value: value.get("status") == "completed" and value.get("boundaries", {}).get("end_applied") is True)
        actual = Observe("snapshot")
        Write(output / ("restored_" + run_id + ".json"), actual)
        Check("restored_cpu_signature_" + run_id, actual["signature"] == baseline["signature"],
              expected_sha256=baseline["signature_sha256"], actual_sha256=actual["signature_sha256"],
              baseline_mesh_guids=baseline["mesh_guids"], restored_mesh_guids=actual["mesh_guids"])
        disk = Disk()
        selected = {name: value for name, value in baseline_disk.items() if "/Materials/" in name or "/Textures/" in name}
        Check("restored_existing_material_texture_bytes_" + run_id, all(disk.get(name) == value for name, value in selected.items()))
        restored = True
        return {"run_id": run_id, "receipt": receipt, "snapshot": "restored_" + run_id + ".json", "disk": disk}

    def FailureReceipt(run_id, kind, failed_sequence, end_sequence):
        receipt = Receipt(run_id, lambda value: value.get("status") == "failed" and value.get("boundaries", {}).get("begin_applied") is True
                          and value.get("boundaries", {}).get("end_applied") is False and value.get("apply_failure_observed") is True
                          and value.get("current_sequence") == end_sequence)
        counters = receipt.get("counters", {})
        if counters.get("live_link.source_safe_single_calls", 0) or counters.get("live_link.texture_batch_policy_small_group_single", 0):
            raise Unsupported("Expected full-batch negative ran through source-safe single policy/fallback")
        Check("forced_full_batch_policy_" + run_id, counters.get("live_link.texture_batch_policy_forced", 0) >= 1
              and counters.get("live_link.texture_batches", 0) >= 1, counters=counters)
        Check("real_texture_batch_failure_" + run_id, receipt.get("counters", {}).get("live_link.texture_batch_failed", 0) >= 1,
              counters=receipt.get("counters"))
        text = f"Apply failed: type={kind}, sequence={failed_sequence}"
        def LogReceipt():
            with engine_log.open("rb") as incoming:
                incoming.seek(max(0, engine_log.stat().st_size - 256 * 1024))
                return text in incoming.read().decode("utf-8", errors="replace")
        Wait(LogReceipt, "Exact failed command log receipt", seconds=5)
        return {"run_id": run_id, "failed_kind": kind, "failed_sequence": failed_sequence, "blocked_end_sequence": end_sequence,
                "engine_log_receipt": text, "receipt": receipt}

    try:
        report["requested_asset_batch_mode"] = (os.environ if env is None else env).get("AILU_BLENDER_ASSET_BATCH", "auto")
        if report["requested_asset_batch_mode"] != "force":
            raise Unsupported("Launch the negative-only Editor cohort with AILU_BLENDER_ASSET_BATCH=force")
        session = ReadJson(project / ".ailu/editor_session.json")
        if not session or session.get("pid") != int(owned_editor_pid):
            raise RuntimeError("Negative fixture Editor PID ownership mismatch")
        snapshot = LastSnapshot(Path(baseline_packets))
        begin = json.loads(snapshot[0][1])
        objects = {value["guid"]: value for kind, payload in snapshot if kind == 12 for value in [json.loads(payload)]}
        materials = [json.loads(payload) for kind, payload in snapshot if kind == 21]
        worlds = [json.loads(payload) for kind, payload in snapshot if kind == 26 and json.loads(payload).get("enabled") is True]
        if len(objects) < 2 or not materials or not worlds:
            raise Unsupported("Cases require two baseline objects, a material, and an enabled two-texture World")
        inputs = [(key, Path(value)) for material in materials for key, value in material.items()
                  if key in ("base_color_path", "normal_path", "emission_path", "roughness_path", "metallic_path") and value and Path(value).is_file()]
        if not inputs:
            raise Unsupported("Baseline has no available texture input")
        world = worlds[-1]
        if not all(Path(world[key]).is_file() for key in ("lighting_path", "background_path")):
            raise Unsupported("Baseline World source dependencies are missing")
        if lifecycle.sha256(Path(world["lighting_path"])) == lifecycle.sha256(Path(world["background_path"])):
            raise Unsupported("World rollback case requires two distinct real source contents")
        if sum(Path(world[key]).stat().st_size for key in ("lighting_path", "background_path")) > 63 * 1024 * 1024:
            raise Unsupported("World rollback case requires one default-cap batch; oversized fallback is a separate Asset fixture")
        config = {"session_guid": begin["session_guid"], "targets": list(objects.values()), "asset_paths": sorted({
            "project://BlenderLiveLink/" + begin["session_guid"] + "/Materials/" + material["material_guid"] + ".alasset" for material in materials})}
        config["asset_paths"] += ["project://BlenderLiveLink/" + begin["session_guid"] + "/Textures/World_" + role + ".alasset"
                                  for role in ("Lighting", "Background")]
        world_document = project / "Assets/BlenderLiveLink" / config["session_guid"] / "Textures/World_Background.alasset"
        if not world_document.is_file():
            raise Unsupported("Baseline durable World background document is unavailable")
        report["config"] = config
        source_paths = {item[1].resolve() for item in inputs} | {Path(world[key]).resolve() for key in ("lighting_path", "background_path")}
        if sum(path.stat().st_size for path in source_paths) > 256 * 1024 * 1024:
            raise Unsupported("Negative fixture source input hashing exceeds 256 MiB")
        report["source_inputs"] = {str(path): lifecycle.sha256(path) for path in sorted(source_paths)}
        wire = (output / "negative_packets.bin").open("wb")
        log = (output / "observer.log").open("wb")
        observer = lifecycle.start_hidden(["node", str(Path(__file__).with_suffix(".mjs")), str(project), str(output), str(owned_editor_pid)],
                                          ROOT, log, dict(os.environ if env is None else env))
        report["observer_pid"] = observer.pid
        Wait(lambda: ReadJson(output / "observer_ready.json"), "RPC observer ready")
        baseline = Observe("initialize", config=config)
        Write(output / "baseline_cpu.json", baseline)
        baseline_disk = Disk()
        Write(output / "baseline_disk.json", baseline_disk)
        Connect()
        first, victim = list(objects.values())[:2]
        actual_targets = {item["source_guid"]: item["entity_guid"] for item in baseline["targets"] if "source_guid" in item}

        def DisconnectCase():
            nonlocal restored
            restored = False
            run_id = Begin("disconnect")
            changed = dict(first, name="M3_aborted_" + report["run_id"][:8])
            seq = Send(12, changed)
            applied = Observe("wait_name", name=changed["name"], entity_guid=actual_targets[first["guid"]])
            ClosePeer()
            receipt = Receipt(run_id, lambda value: value.get("status") == "incomplete" and value.get("reason") == "client_disconnected"
                              and value.get("boundaries", {}).get("begin_applied") is True and value.get("boundaries", {}).get("end_applied") is False)
            state = Observe("snapshot")
            Check("disconnect_does_not_prune_omitted_entity", any(item["entity_guid"] == actual_targets[victim["guid"]]
                  and item["name"] == victim["name"] for item in state["queried_entities"]))
            Connect()
            illegal = dict(victim, name="M3_illegal_delta_" + report["run_id"][:8])
            rejected_sequence = Send(12, illegal)
            marker_run = Begin("fifo_marker")
            marker = dict(first, guid=str(uuid.uuid4()), name="M3_fifo_" + report["run_id"][:8], object_type="EMPTY", parent_guid="", material_guids=[])
            marker_sequence = Send(12, marker)
            marker_ack = Observe("wait_name", name=marker["name"])
            state = Observe("snapshot")
            Check("delta_without_begin_rejected_before_fifo_marker", any(item["entity_guid"] == actual_targets[victim["guid"]]
                  and item["name"] == victim["name"] for item in state["queried_entities"]))
            return {"run_id": run_id, "applied_sequence": seq, "actual_applied": applied, "disconnect_receipt": receipt,
                    "rejected_delta_sequence": rejected_sequence, "fifo_marker_run": marker_run, "fifo_marker_sequence": marker_sequence,
                    "fifo_marker_receipt": marker_ack, "actual_after_reconnect": state}

        Step("disconnect_no_end_no_prune_and_reject_delta", DisconnectCase)
        Step("restore_after_disconnect", Restore)

        def MaterialFailure():
            nonlocal restored
            restored = False
            material = copy.deepcopy(materials[0])
            material["material_guid"], material["name"] = str(uuid.uuid4()), "M3_rejected_material"
            inputs_dir = output / "inputs"
            inputs_dir.mkdir(exist_ok=True)
            for field in ("base_color_path", "normal_path", "emission_path", "roughness_path", "metallic_path"):
                material[field] = ""
            source = inputs[0][1]
            for suffix, field in (("a", "base_color_path"), ("b", "emission_path")):
                target = inputs_dir / ("material_" + suffix + source.suffix)
                shutil.copyfile(source, target)
                Check("owned_material_input_copy_" + suffix, lifecycle.sha256(source) == lifecycle.sha256(target))
                material[field] = str(target)
            before = Disk()
            run_id = Begin("material_failure")
            with LockedFile(project / "Library/AssetDatabase.json"):
                failed_sequence = Send(21, material)
                end_sequence = Send(11, {})
                receipt = FailureReceipt(run_id, 21, failed_sequence, end_sequence)
            after = Disk()
            Write(output / "material_failure_disk.json", {"before": before, "after": after})
            Check("material_failure_restores_disk_and_index", before == after)
            absence = Observe("asset_absent", asset_path="project://BlenderLiveLink/" + config["session_guid"]
                              + "/Materials/" + material["material_guid"] + ".alasset")
            actual = Observe("snapshot")
            Check("material_failure_no_binding_or_prune", actual["signature"] == baseline["signature"])
            return {**receipt, "absence": absence, "actual": actual, "payload": material}

        Step("material_two_texture_index_failure", MaterialFailure)
        Step("restore_after_material_failure", Restore)

        def WorldFailure():
            nonlocal restored
            restored = False
            payload = copy.deepcopy(world)
            payload["revision"] = str(uuid.uuid4())
            payload["lighting_path"], payload["background_path"] = payload["background_path"], payload["lighting_path"]
            before = Disk()
            before_cpu = Observe("snapshot")
            run_id = Begin("world_failure")
            with LockedFile(world_document):
                failed_sequence = Send(26, payload)
                end_sequence = Send(11, {})
                receipt = FailureReceipt(run_id, 26, failed_sequence, end_sequence)
            if receipt["receipt"].get("counters", {}).get("live_link.texture_batch_limit_fallbacks", 0):
                raise Unsupported("World fault ran as single-item fallback; all-or-none file-stage case was not exercised")
            after = Disk()
            Write(output / "world_failure_disk.json", {"before": before, "after": after})
            Check("world_failure_restores_documents_sources_and_index", before == after)
            actual = Observe("snapshot")
            Check("world_failure_no_environment_or_prune", actual["signature"] == baseline["signature"])
            revisions_before = {item["path"]: item["published_revision"] for item in before_cpu["assets"]}
            deltas = {item["path"]: item["published_revision"] - revisions_before[item["path"]] for item in actual["assets"]}
            prefix = receipt["receipt"].get("counters", {}).get("live_link.texture_batch_committed", 0)
            Check("world_file_stage_failure_publishes_no_asset", prefix == 0 and all(delta == 0 for delta in deltas.values()),
                  deltas=deltas, actual_committed_prefix=prefix)
            return {**receipt, "actual": actual, "payload": payload,
                    "unavailable": ["Environment component-enabled", "Plugin private _world_revision"]}

        Step("world_second_document_failure", WorldFailure)
        Step("restore_after_world_failure", Restore)
        report["status"] = "PASS"
    except Exception as error:
        report.update(status="INCONCLUSIVE" if isinstance(error, Unsupported) else "FAIL", error=f"{type(error).__name__}: {error}")
    finally:
        if not restored and baseline is not None:
            try:
                Step("finally_restore_baseline", Restore)
            except Exception as error:
                report.update(status="FAIL", restoration_error=f"{type(error).__name__}: {error}")
        report["baseline_restored"] = restored and baseline is not None
        try:
            ClosePeer()
        except Exception as error:
            report.update(status="FAIL", cleanup_error=f"{type(error).__name__}: {error}")
        try:
            if observer is not None:
                try:
                    if observer.poll() is not None:
                        raise RuntimeError("RPC observer exited before its exit command")
                    Observe("exit")
                    report["observer_returncode"] = observer.wait(timeout=min(timeout, 5))
                    if report["observer_returncode"] != 0:
                        raise RuntimeError("RPC observer exit returned " + str(report["observer_returncode"]))
                finally:
                    lifecycle.stop_owned(observer)
        except Exception as error:
            report.update(status="FAIL", observer_cleanup_error=f"{type(error).__name__}: {error}")
        report["observer_exited"] = observer is None or observer.poll() is not None
        if wire is not None:
            wire.close()
        if log is not None:
            log.close()
        try:
            report["baseline_packets_unchanged"] = report["baseline_sha256"] == lifecycle.sha256(Path(baseline_packets))
            report["source_inputs_unchanged"] = all(lifecycle.sha256(Path(path)) == expected for path, expected in report.get("source_inputs", {}).items())
        except Exception as error:
            report.update(status="FAIL", baseline_packets_unchanged=False, source_inputs_unchanged=False,
                          provenance_error=f"{type(error).__name__}: {error}")
        if not report["baseline_packets_unchanged"] or not report["source_inputs_unchanged"]:
            report["status"] = "FAIL"
        FlushReport()
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("port", type=int)
    parser.add_argument("baseline_packets", type=Path)
    parser.add_argument("owned_editor_pid", type=int)
    parser.add_argument("--engine-log", type=Path, required=True)
    parser.add_argument("--diagnostics", type=Path, required=True)
    parser.add_argument("--timeout", type=float, default=60)
    arguments = vars(parser.parse_args())
    lifecycle.acquire_run_lock(arguments["output"])
    try:
        result = Run(**arguments)
    finally:
        lifecycle.release_run_lock()
    print(json.dumps({"status": result["status"], "checks": len(result["checks"]), "baseline_restored": result["baseline_restored"]}))
    raise SystemExit(0 if result["status"] == "PASS" else 1)
