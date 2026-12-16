"""Read-only native Blender export, recording the exact packet stream for controlled Engine replays."""
import hashlib
import contextlib
import importlib.util
import json
import math
import os
import shutil
import sys
import time
from collections import Counter
from pathlib import Path

import bpy
from mathutils import Vector

if temporary_directory := os.environ.get("AILU_BLENDER_PERF_TEMP"):
    Path(temporary_directory).mkdir(parents=True, exist_ok=True)
    bpy.context.preferences.filepaths.temporary_directory = temporary_directory

root = Path(__file__).resolve().parents[1]
addon_root = (Path(bpy.utils.user_resource("SCRIPTS", path="addons"))
              if os.environ.get("AILU_BLENDER_PERF_INSTALLED") == "1" else root / "Tools/Blender")
sys.path.insert(0, str(addon_root))
if installed_addon := sys.modules.get("ailu_live_link"):
    installed_addon.unregister()
for module_name in list(sys.modules):
    if module_name == "ailu_live_link" or module_name.startswith("ailu_live_link."):
        del sys.modules[module_name]
from ailu_live_link import connection, coordinate, material_bake, object_sync, protocol
if reference_path := os.environ.get("AILU_BLENDER_PERF_BAKE_REFERENCE"):
    import ailu_live_link
    spec = importlib.util.spec_from_file_location("ailu_live_link.material_bake", reference_path)
    material_bake = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = material_bake
    spec.loader.exec_module(material_bake)
    ailu_live_link.material_bake = material_bake
if reference_path := os.environ.get("AILU_BLENDER_PERF_MATERIAL_REFERENCE"):
    import ailu_live_link
    spec = importlib.util.spec_from_file_location("ailu_live_link.material_sync", reference_path)
    reference = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = reference
    spec.loader.exec_module(reference)
    ailu_live_link.material_sync = reference
    object_sync.material_sync = reference

output = Path(sys.argv[sys.argv.index("--") + 1])
output.mkdir(parents=True, exist_ok=True)
timeout = float(os.environ.get("AILU_BLENDER_PERF_TIMEOUT", "7200"))
dependencies = {}
dependency_paths = {}
sync_runs = []
recording_mode = os.environ.get("AILU_BLENDER_PERF_RECORDING", "full")
if recording_mode not in {"full", "timing-only"}:
    raise ValueError("Unknown performance recording mode: " + recording_mode)
recording_enabled = recording_mode == "full"
recorder_timing = Counter()
sender_syncs = []
active_sync = None


@contextlib.contextmanager
def RecorderSpan(name):
    started = time.perf_counter()
    try:
        yield
    finally:
        recorder_timing[name + "_ms"] += (time.perf_counter() - started) * 1000
        recorder_timing[name + "_calls"] += 1


def preserve_payload(kind, payload, capture=True):
    if kind not in (protocol.MATERIAL_UPSERT, protocol.WORLD_UPSERT):
        return payload
    value = json.loads(payload)
    changed = False
    for key, source_name in value.items():
        if not key.endswith("_path") or not isinstance(source_name, str) or not source_name:
            continue
        source = Path(source_name)
        if not capture and source_name in dependency_paths:
            value[key] = dependency_paths[source_name]["preserved_path"]
            changed = True
            continue
        if not source.is_file():
            raise FileNotFoundError(f"Recorded dependency unavailable: {source}")
        # Copy before ExportSession/invalidate can release generated images. Live wire bytes remain unchanged.
        identity = (str(source.resolve()), source.stat().st_size, source.stat().st_mtime_ns)
        cached = dependencies.get(identity)
        if cached is None:
            with RecorderSpan("dependency_hash"):
                digest = hashlib.sha256(source.read_bytes()).hexdigest()
            target = output / "dependencies" / (digest + source.suffix)
            target.parent.mkdir(exist_ok=True)
            if not target.exists():
                with RecorderSpan("dependency_copy"):
                    shutil.copy2(source, target)
            cached = {"original_path": str(source), "preserved_path": str(target), "sha256": digest,
                      "bytes": source.stat().st_size}
            dependencies[identity] = cached
        dependency_paths[source_name] = cached
        value[key] = cached["preserved_path"]
        changed = True
    return json.dumps(value, separators=(",", ":")).encode("utf-8") if changed else payload


def write_export(path, value):
    temporary = path.with_suffix(".writing")
    temporary.write_text(json.dumps(value, indent=2), encoding="utf-8")
    temporary.replace(path)
counts = Counter()
geometry = Counter()
geometry_bytes = {}
geometry_payload_bytes = 0
source_collections = (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes)
source_counts = tuple(map(len, source_collections))
source_names = [set(item.name for item in collection) for collection in source_collections]
scene = bpy.context.scene
source_layer = bpy.context.view_layer
camera = scene.camera


def SourceRestoration():
    # The existing bounded atlas LRU intentionally owns detached meshes between syncs.
    # Attribute only its explicit scratch ownership; all other additions/removals remain failures.
    atlas_meshes = set(mesh.name for mesh in material_bake._meshes.values())
    delta = [{"added": sorted(set(item.name for item in collection) - names),
              "removed": sorted(names - set(item.name for item in collection))}
             for collection, names in zip(source_collections, source_names)]
    restored = (bpy.context.scene == scene and bpy.context.view_layer == source_layer and len(atlas_meshes) <= 4
                and all(not item["removed"] and (set(item["added"]) <= atlas_meshes if index == 1 else not item["added"])
                        for index, item in enumerate(delta)))
    return {"source_restored": restored, "owned_atlas_meshes": sorted(atlas_meshes), "source_datablock_delta": delta}


if camera:
    position = coordinate.blender_to_ailu_position(camera.matrix_world.translation)
    direction = coordinate.blender_to_ailu_direction(camera.matrix_world.to_3x3() @ Vector((0, 0, -1)))
    camera_frame = camera.data.view_frame(scene=scene)
    vertical_fov = 2.0 * math.atan(max(abs(vertex.y / vertex.z) for vertex in camera_frame))
    (output / "camera.json").write_text(json.dumps({"position": list(position),
        "pitch_degrees": math.degrees(math.asin(-direction.y)),
        "yaw_degrees": math.degrees(math.atan2(direction.x, direction.z)),
        "fov_degrees": math.degrees(vertical_fov), "aa_mode": 0, "snap": True}), encoding="utf-8")

class RecordingLink(connection.LinkConnection):
    def send(self, kind, payload=b""):
        global active_sync, geometry_payload_bytes
        if recording_enabled:
            with RecorderSpan("preserve_payload"):
                preserve_payload(kind, payload)
        sequence = self._sequence
        accepted = super().send(kind, payload)
        if not accepted:
            return accepted
        if kind == protocol.FULL_SYNC_BEGIN:
            if active_sync is not None:
                raise RuntimeError("Crossed Begin in sender timing evidence")
            begin = dict(json.loads(payload), sequence=sequence)
            sync_runs.append(begin)
            active_sync = {"begin": begin, "message_types": {}}
            sender_syncs.append(active_sync)
        if active_sync is not None:
            item = active_sync["message_types"].setdefault(str(kind), {"count": 0, "bytes": 0})
            item["count"] += 1
            item["bytes"] += len(payload)
        if kind == protocol.FULL_SYNC_END:
            if active_sync is None:
                raise RuntimeError("End without Begin in sender timing evidence")
            active_sync["end_sequence"] = sequence
            active_sync = None
        counts[kind] += 1
        if kind in (protocol.MESH_UPSERT, protocol.MESH_PROTOTYPE_UPSERT, protocol.MESH_STATIC_BATCH_UPSERT):
            geometry_payload_bytes += len(payload) - 44
            if recording_enabled:
                with RecorderSpan("geometry_hash"):
                    geometry_hash = hashlib.sha256(payload[44:]).hexdigest()
                geometry[geometry_hash] += 1
                geometry_bytes[geometry_hash] = len(payload) - 44
        return accepted

    def _record_diagnostic_send(self, data, started, elapsed_ms):
        super()._record_diagnostic_send(data, started, elapsed_ms)
        if not recording_enabled:
            return
        with RecorderSpan("record_callback"):
            self.RecordPacket(data)

    def RecordPacket(self, data):
        _, _, kind, _, sequence = protocol.HEADER.unpack_from(data)
        with RecorderSpan("replay_rewrite"):
            payload = preserve_payload(kind, data[protocol.HEADER.size:], capture=False)
        with RecorderSpan("wire_write"):
            wire.write(data)
            replay_wire.write(protocol.packet(kind, sequence, payload))
        # Preserve completed callback records across an owned producer termination, not only after FullSyncEnd.
        # This flushes Python buffering to the OS; it is not an fsync or a claim about the in-flight socket callback.
        with RecorderSpan("wire_flush"):
            wire.flush()
            replay_wire.flush()


def TimingEvidence():
    return {"recording_mode": recording_mode, "sender_pid": os.getpid(), "sender_syncs": list(sender_syncs),
        "recorder_timing": dict(recorder_timing),
        "recorder_timing_note": "Inclusive nested spans; never sum or subtract from raw wall to infer production time.",
        "recording_note": ("packets.bin contains completed socket-submitted packets; packets_replay.bin rewrites preserved texture paths"
                           if recording_enabled else "Timing only: no packet files, replay, dependency copies or content/geometry hashes."),
        "unique_geometry": len(geometry) if recording_enabled else None,
        "mesh_packets": sum(counts[kind] for kind in (protocol.MESH_UPSERT, protocol.MESH_PROTOTYPE_UPSERT, protocol.MESH_STATIC_BATCH_UPSERT)),
        "unique_geometry_bytes": sum(geometry_bytes.values()) if recording_enabled else None,
        "geometry_payload_bytes": geometry_payload_bytes,
        "geometry_multiplicities": sorted(geometry.values(), reverse=True) if recording_enabled else None}

with ((output / "packets.bin").open("wb") if recording_enabled else contextlib.nullcontext()) as wire, \
     ((output / "packets_replay.bin").open("wb") if recording_enabled else contextlib.nullcontext()) as replay_wire:
    link = RecordingLink()
    operator_mode = os.environ.get("AILU_BLENDER_PERF_OPERATOR") == "1"
    registered = False
    original_connection = connection.connection
    def FullSync():
        if operator_mode:
            operator = bpy.ops.ailu_live_link.preview_sync if os.environ.get("AILU_BLENDER_PERF_TRANSFER_MODE") == "preview" else bpy.ops.ailu_live_link.full_sync
            result = operator()
            if result != {"FINISHED"}:
                raise RuntimeError("Registered Full Sync operator did not finish: " + repr(result))
        else:
            object_sync.full_sync(bpy.context, link)
    try:
        if operator_mode:
            import ailu_live_link
            ailu_live_link.register()
            registered = True
            connection.connection = link
            scene.ailu_live_link_host = "127.0.0.1"
            scene.ailu_live_link_port = int(os.environ.get("AILU_BLENDER_LIVE_LINK_PORT", "17779"))
            scene.ailu_live_link_auto_reconnect = False
            if bpy.ops.ailu_live_link.connect() != {"FINISHED"}:
                raise RuntimeError("Registered Connect operator did not finish")
        else:
            link.connect("127.0.0.1", int(os.environ.get("AILU_BLENDER_LIVE_LINK_PORT", "17779")), False)
        deadline = time.monotonic() + 30
        while not link.connected and time.monotonic() < deadline:
            link.poll()
            time.sleep(0.005)
        if not link.connected:
            raise RuntimeError(link.last_error)
        if os.environ.get("AILU_BLENDER_PERF_GATE_FIRST_SYNC") == "1":
            write_export(output / "ready_to_sync.json", {"status": "ready", "connected": True})
            deadline = time.monotonic() + timeout
            while not (output / "start_sync").exists():
                if time.monotonic() >= deadline:
                    raise TimeoutError("Coordinator did not trigger first sync")
                link.poll()
                time.sleep(.005)
        start = time.perf_counter()
        cpu_start = time.process_time()
        FullSync()
        generation_ms = (time.perf_counter() - start) * 1000
        generation_cpu_ms = (time.process_time() - cpu_start) * 1000
        deadline = time.monotonic() + timeout
        while (link.queued_bytes or link._wire_packet) and time.monotonic() < deadline:
            link.poll()
            time.sleep(0.001)
        if link.queued_bytes or link._wire_packet or link.last_error:
            raise RuntimeError("Transport incomplete: " + link.last_error)
        if recording_enabled:
            wire.flush()
            replay_wire.flush()
        restoration = SourceRestoration()
        restored = restoration["source_restored"]
        result = {"generation_ms": generation_ms, "export_and_drain_ms": (time.perf_counter() - start) * 1000,
            "generation_cpu_ms": generation_cpu_ms, "average_cpu_cores": generation_cpu_ms / generation_ms,
            "logical_cpu_count": os.cpu_count(),
            "source_datablock_counts": source_counts,
            **restoration,
            "counts": dict(counts), "unique_geometry": len(geometry), "mesh_packets": sum(geometry.values()),
            "unique_geometry_bytes": sum(geometry_bytes.values()),
            "geometry_payload_bytes": sum(geometry_bytes[key] * count for key, count in geometry.items()),
            "geometry_multiplicities": sorted(geometry.values(), reverse=True), "source_restored": restored,
            "static_merge": dict(object_sync._last_static_merge_summary),
            "schema_version": 1, "sync_runs": sync_runs, "status": "sender_drained",
            "mode": os.environ.get("AILU_BLENDER_DIAGNOSTICS_MODE", "cold"),
            "entrypoint": "registered_addon_operator" if operator_mode else "object_sync.full_sync",
            "transfer_mode": os.environ.get("AILU_BLENDER_PERF_TRANSFER_MODE", "full"),
            "recording_note": "packets.bin contains completed socket-submitted packets; packets_replay.bin only rewrites texture paths to preserved bytes",
            "dependencies": list(dependencies.values()),
            "addon_source": object_sync.__file__, "bake_source": material_bake.__file__,
            "bake_sha256": hashlib.sha256(Path(material_bake.__file__).read_bytes()).hexdigest(),
            "blender_version": bpy.app.version_string}
        result.update(TimingEvidence())
        installed_path = Path(bpy.utils.user_resource("SCRIPTS", path="addons")) / "ailu_live_link"
        result["installed_addon"] = {"path": str(installed_path), "available": installed_path.is_dir(),
            "sha256": {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in installed_path.glob("*.py")}}
        result["addon_modules_sha256"] = {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                                          for path in Path(object_sync.__file__).parent.glob("*.py")}
        if counts[protocol.FULL_SYNC_END] != 1 or not restored:
            result["source_datablock_counts_after"] = tuple(map(len, source_collections))
            result["source_datablock_delta"] = [{"added": sorted(set(item.name for item in collection) - names),
                "removed": sorted(names - set(item.name for item in collection))}
                for collection, names in zip(source_collections, source_names)]
            write_export(output / "export_failure.json", result)
            raise RuntimeError("Missing End or source state mismatch")
        def CaptureReference(index, result):
            if os.environ.get("AILU_BLENDER_PERF_SOURCE_REFERENCE") != "1":
                return
            spec = importlib.util.spec_from_file_location("blender_m4_source_reference", root / "Test/BlenderLinkValidation/m4_shed_reference.py")
            reference = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(reference)
            result["independent_source_reference"] = reference.Capture(output / f"source_reference_{index}.json", source_path=bpy.data.filepath)
        # Producer timing above is frozen before independent validation; the coordinator boundary also includes this separately reported overhead.
        CaptureReference(0, result)
        write_export(output / "dependencies.json", {"schema_version": 1, "recording_mode": recording_mode,
            "paths_rewritten_for_replay": recording_enabled, "dependencies": list(dependencies.values())})
        write_export(output / "export.json", result)
        print("PERFORMANCE_EXPORT_PASS", json.dumps(result), flush=True)
        for sync_index in range(1, int(os.environ.get("AILU_BLENDER_PERF_SYNCS", "1"))):
            deadline = time.monotonic() + timeout
            while not (output / f"next_full_sync_{sync_index}").exists():
                if time.monotonic() >= deadline:
                    raise TimeoutError("Coordinator did not release next same-session Full Sync")
                link.poll()
                time.sleep(.05)
            os.environ["AILU_BLENDER_DIAGNOSTICS_MODE"] = "warm"
            counts.clear()
            geometry.clear()
            geometry_bytes.clear()
            geometry_payload_bytes = 0
            recorder_timing.clear()
            sender_syncs.clear()
            start, cpu_start = time.perf_counter(), time.process_time()
            FullSync()
            generation_ms = (time.perf_counter() - start) * 1000
            generation_cpu_ms = (time.process_time() - cpu_start) * 1000
            deadline = time.monotonic() + timeout
            while link.queued_bytes or link._wire_packet:
                if time.monotonic() >= deadline:
                    raise TimeoutError("Warm Full Sync transport did not drain")
                link.poll()
                time.sleep(.001)
            if link.last_error or counts[protocol.FULL_SYNC_END] != 1:
                raise RuntimeError("Warm Full Sync missing End or disconnected: " + link.last_error)
            if recording_enabled:
                wire.flush()
                replay_wire.flush()
            result = dict(result, generation_ms=generation_ms, generation_cpu_ms=generation_cpu_ms,
                average_cpu_cores=generation_cpu_ms / generation_ms if generation_ms else None,
                export_and_drain_ms=(time.perf_counter() - start) * 1000, sync_runs=[sync_runs[-1]], mode="warm",
                counts=dict(counts), unique_geometry=len(geometry), mesh_packets=sum(geometry.values()),
                unique_geometry_bytes=sum(geometry_bytes.values()),
                geometry_payload_bytes=sum(geometry_bytes[key] * count for key, count in geometry.items()),
                geometry_multiplicities=sorted(geometry.values(), reverse=True),
                **SourceRestoration())
            result.update(TimingEvidence())
            if not result["source_restored"]:
                raise RuntimeError("Warm Full Sync source state mismatch")
            CaptureReference(sync_index, result)
            write_export(output / f"export_{sync_index}.json", result)
            print("PERFORMANCE_WARM_EXPORT_PASS", json.dumps(result), flush=True)
        if os.environ.get("AILU_BLENDER_PERF_SHED_INCREMENTAL") == "1":
            if os.environ.get("AILU_BLENDER_PERF_INCREMENTAL_GATE") == "1":
                deadline = time.monotonic() + timeout
                while not (output / "start_shed_incremental").exists():
                    if (output / "release").exists() or time.monotonic() >= deadline:
                        raise TimeoutError("Coordinator did not release source incremental validation after CPU checkpoints")
                    link.poll()
                    if link.last_error or not link.connected:
                        raise ConnectionError(link.last_error or "Peer disconnected before source incremental validation")
                    time.sleep(.05)
            spec = importlib.util.spec_from_file_location("blender_m4_shed_incremental", root / "Test/BlenderLinkValidation/m4_shed_incremental.py")
            driver = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(driver)
            result["shed_incremental"] = driver.Run(link, output, wire)
            result.update(SourceRestoration())
            write_export(output / "shed_incremental_export.json", result)
        if os.environ.get("AILU_BLENDER_VALIDATION_MATERIALS") == "1":
            try:
                driver_name = ("m2_scene_invalidation_driver.py" if os.environ.get("AILU_BLENDER_VALIDATION_INVALIDATION") == "1"
                               else "material_incremental_driver.py")
                driver_path = root / "Test/BlenderLinkValidation" / driver_name
                spec = importlib.util.spec_from_file_location("material_incremental_validation", driver_path)
                driver = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(driver)
                result["incremental_validation"] = driver.Run(link, output, wire)
                (output / "export.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
            except Exception as error:
                (output.parent / "material_mutation_failed.json").write_text(json.dumps({"error":str(error)}), encoding="utf-8")
                raise
        # Keep the peer alive until Editor has applied End and the coordinator has captured the result.
        deadline = time.monotonic() + float(os.environ.get("AILU_BLENDER_PERF_HOLD_TIMEOUT", "7200"))
        while not (output / "release").exists() and time.monotonic() < deadline:
            link.poll()
            time.sleep(0.05)
    finally:
        write_export(output / "dependencies.json", {"schema_version": 1, "recording_mode": recording_mode,
            "paths_rewritten_for_replay": recording_enabled, "dependencies": list(dependencies.values())})
        material_bake.invalidate()
        link.disconnect()
        if registered:
            ailu_live_link.unregister()
            connection.connection = original_connection
