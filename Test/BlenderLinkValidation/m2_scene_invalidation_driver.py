"""Bounded source mutations on the existing owned peer; no additional process/controller or source save."""
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import time
import uuid

import bpy
from ailu_live_link import camera_sync, diagnostics, identity, light_sync, material_bake, material_sync, mesh_sync, object_sync, protocol, world_sync


def Write(path, value):
    temporary = path.with_suffix(path.suffix + ".writing")
    temporary.write_text(json.dumps(value, indent=2), encoding="utf-8")
    temporary.replace(path)


def Run(link, output, wire):
    output = Path(output)
    stage = output.parent
    reference = json.loads((stage / "material_reference.json").read_text(encoding="utf-8"))
    if not reference["synthetic"]:
        raise ValueError("M2 mutations require the disposable synthetic materials fixture")
    wire.flush()
    shutil.copy2(output / "packets.bin", output / "packets_baseline.bin")
    report = {"schema_version": 1, "run_id": str(uuid.uuid4()), "status": "INCOMPLETE", "steps": [], "checks": [],
              "limits": ["Source fixture only; original .blend is never saved.", "CPU observer ack is not GPU completion.",
                         "Same-pointer derived-data and save/reopen contracts require separate C++/native fixtures."]}
    session = identity.get_session_guid(bpy.context.scene)
    ordinary = bpy.data.objects["OrdinaryMulti"]
    red = bpy.data.materials["MarkerRed"]
    red_shader = next(node for node in red.node_tree.nodes if node.type == "BSDF_PRINCIPLED")
    texture_material = bpy.data.materials["MarkerTexture"]
    texture_node = next(node for node in texture_material.node_tree.nodes if node.type == "TEX_IMAGE")
    original_color = tuple(red_shader.inputs["Base Color"].default_value)
    original_image = texture_node.image
    original_name, original_parent = ordinary.name, ordinary.parent
    original_world = ordinary.matrix_world.copy()
    original_location = ordinary.location.copy()
    original_vertex = ordinary.data.vertices[0].co.copy()
    original_visible = ordinary.visible_camera
    world = bpy.context.scene.world
    background = next((node for node in world.node_tree.nodes if node.type == "BACKGROUND"), None) if world and world.use_nodes else None
    original_world_color = tuple(background.inputs["Color"].default_value) if background else tuple(world.color) if world else None
    old_mode = os.environ.get("AILU_BLENDER_DIAGNOSTICS_MODE")
    created_objects, created_data = [], []
    replacement = shared = parent = light = camera = None
    index = 0

    def Drain():
        deadline = time.monotonic() + 45
        while link.queued_bytes or link._wire_packet:
            if time.monotonic() >= deadline:
                raise TimeoutError("M2 send queue did not drain")
            link.poll()
            time.sleep(.001)
        if not link.connected or link.last_error:
            raise ConnectionError(link.last_error or "M2 peer disconnected")
        wire.flush()

    def Wait(name, token=None, timeout=90):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                value = json.loads((stage / name).read_text(encoding="utf-8"))
                if token is not None and (value.get("token") != token or value.get("run_id") != report["run_id"]):
                    raise ValueError("Observer ack token/run mismatch")
                if value.get("status") != "PASS":
                    raise RuntimeError("Observer rejected M2 step: " + json.dumps(value))
                return value
            except (FileNotFoundError, PermissionError):
                pass
            if (stage / "m2_scene_invalidation.json").exists():
                try:
                    failure = json.loads((stage / "m2_scene_invalidation.json").read_text())
                    if failure.get("status") == "FAIL":
                        raise RuntimeError("Observer failed: " + json.dumps(failure))
                except PermissionError:
                    pass
            link.poll()
            if link.last_error:
                raise ConnectionError(link.last_error)
            time.sleep(.01)
        raise TimeoutError("M2 observer timeout: " + name)

    def Entity(obj, arrays=False):
        position = obj.matrix_world.translation
        fields = [{"path": ["name"], "value": obj.name_full},
                  {"path": ["visible"], "value": bool(obj.visible_get() and (obj.type != "MESH" or obj.visible_camera))},
                  {"path": ["world_transform", "position"], "value": [float(position.x), float(position.z), float(-position.y)]}]
        result = {"guid": identity.get_guid(obj), "fields": fields}
        if obj.type == "MESH":
            graph = bpy.context.evaluated_depsgraph_get()
            evaluated = obj.evaluated_get(graph)
            mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
            try:
                mesh.calc_loop_triangles()
                fields += [{"path": ["mesh_data", "vertex_count"], "value": len(mesh.loops)},
                           {"path": ["mesh_data", "triangle_count"], "value": len(mesh.loop_triangles)}]
                for slot, material in enumerate(mesh.materials):
                    if material:
                        fields.append({"path": ["mesh_data", "material_slots", slot, "source_guid"], "value": identity.get_guid(material.original)})
                if arrays:
                    vertices = [[float(mesh.vertices[loop.vertex_index].co.x), float(mesh.vertices[loop.vertex_index].co.z),
                                 float(-mesh.vertices[loop.vertex_index].co.y)] for loop in mesh.loops]
                    fields.append({"path": ["mesh_data", "vertices"], "value": vertices})
                    result["mesh_arrays"] = True
            finally:
                evaluated.to_mesh_clear()
        return result

    def BaseExpected(arrays=False):
        return {"entities": [Entity(ordinary, arrays), Entity(shared, arrays)], "shared_mesh": [identity.get_guid(ordinary), identity.get_guid(shared)]}

    def MaterialFiles(material, image):
        path = Path(material_sync._image_path(image))
        relative = "Assets/BlenderLiveLink/" + session + "/Textures/" + identity.get_guid(material) + "_albedo.alasset" + path.suffix
        texture_asset = "project://BlenderLiveLink/" + session + "/Textures/" + identity.get_guid(material) + "_albedo.alasset"
        return {"files": [{"relative": relative, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}],
                "assets": [{"path": texture_asset, "consumer": "project://BlenderLiveLink/" + session + "/Materials/" + identity.get_guid(material) + ".alasset", "changed": True}]}

    def WorldFiles():
        revision, paths = world_sync._bake(bpy.context.scene, world_sync.world_signature(bpy.context.scene))
        return {"files": [{"relative": "Assets/BlenderLiveLink/" + session + "/Textures/World_" + role + ".alasset.exr",
                           "sha256": hashlib.sha256(Path(path).read_bytes()).hexdigest()} for role, path in zip(("Lighting", "Background"), paths)],
                "assets": [{"path": "project://BlenderLiveLink/" + session + "/Textures/World_Lighting.alasset", "changed": True}],
                "world_revision": revision}

    def EmitObjects(geometry=False):
        for obj in (ordinary, shared):
            object_sync.sync_object(bpy.context, obj, link, set(), geometry, False, False)

    def Publish(token, mutate, emit, expected, mode="document", tlas=False, packing=False):
        nonlocal index
        item = {"index": index, "token": token, "status": "INCOMPLETE"}
        report["steps"].append(item)
        mutate()
        bpy.context.view_layer.update()
        wanted = expected()
        rules = {"scene_edit_revision": {"min": 0 if mode == "noop" else 1, "max": 0 if mode == "noop" else None},
                 "tlas_rebuild_count": {"min": 1 if tlas else 0, "max": None if tlas else 0},
                 "software_geometry_rebuild_count": {"min": 1 if packing else 0, "max": None if packing else 0}}
        command = {"schema_version": 1, "run_id": report["run_id"], "index": index, "token": token,
                   "expected": wanted, "counter_rules": rules, "document_changed": mode != "noop"}
        Write(stage / "m2_step_prepare.json", command)
        Write(stage / ("m2_step_command_" + str(index) + ".json"), command)
        Wait("m2_step_ready_" + str(index) + ".json", token)
        started = time.perf_counter()
        os.environ["AILU_BLENDER_DIAGNOSTICS_MODE"] = "incremental"
        try:
            with diagnostics.Export(session, bpy.data.filepath):
                batch = link.begin_diagnostic_batch("m2_" + token)
                try:
                    emit()
                finally:
                    elapsed_ms = (time.perf_counter() - started) * 1000
                    link.end_diagnostic_batch(batch, elapsed_ms, {"m2_emit": elapsed_ms})
                Drain()
            item["trigger_to_drain_us"] = (time.perf_counter() - started) * 1e6
            Write(stage / ("m2_step_applied_" + str(index) + ".json"), {"run_id": report["run_id"], "token": token})
            item["ack"] = Wait("m2_step_ack_" + str(index) + ".json", token)
            item["status"] = "PASS"
            index += 1
        except Exception as error:
            item.update(status="FAIL", error=f"{type(error).__name__}: {error}")
            raise
        finally:
            Write(stage / "m2_scene_invalidation_sender.json", report)

    try:
        Wait("m2_initial_snapshot_ready.json")
        parent = bpy.data.objects.new("M2Parent", None)
        parent.location = (.5, .25, 0)
        shared = ordinary.copy()
        shared.name = "M2SharedMesh"
        shared.data = ordinary.data
        shared.location.x += 1.5
        light_data = bpy.data.lights.new("M2LightData", "POINT")
        light = bpy.data.objects.new("M2Light", light_data)
        light.location = (0, 0, 5)
        camera_data = bpy.data.cameras.new("M2CameraData")
        camera = bpy.data.objects.new("M2Camera", camera_data)
        camera.location = (0, -8, 8)
        for obj in (parent, shared, light, camera):
            obj[identity.OBJECT_GUID_KEY] = str(uuid.uuid5(uuid.NAMESPACE_URL, "ailu-m2:" + session + ":" + obj.name))
            bpy.context.scene.collection.objects.link(obj)
            created_objects.append(obj)
        created_data += [light_data, camera_data]
        replacement = original_image.copy()
        replacement.name = "M2ReplacementImage"
        replacement.pixels.foreach_set([.1, .75, .25, 1.0] * (replacement.size[0] * replacement.size[1]))
        replacement.pack()
        bpy.context.view_layer.update()
        for obj in (parent, light, camera):
            object_sync.sync_object(bpy.context, obj, link)
        object_sync.sync_object(bpy.context, shared, link, set(), True, False, False)
        saved_payload = mesh_sync.encode_mesh(ordinary, bpy.context.evaluated_depsgraph_get())
        link.send(protocol.MESH_UPSERT, saved_payload)
        Drain()
        setup_expected = BaseExpected(True)
        setup_expected["entities"] += [Entity(light), Entity(camera), Entity(parent)]
        # Ten changed/restored families plus unchanged metadata and a genuine old geometry revision.
        step_count = 22
        Write(stage / "m2_setup_sent.json", {"schema_version": 1, "run_id": report["run_id"], "step_count": step_count, "expected": setup_expected})
        Wait("m2_observer_ready.json")

        def FactorExpected():
            value = BaseExpected()
            for entity in value["entities"]:
                entity["fields"].append({"path": ["mesh_data", "material_slots", 0, "base_color"], "value": list(red_shader.inputs["Base Color"].default_value)})
            return value
        def SetFactor(value):
            red_shader.inputs["Base Color"].default_value = value
            material_bake.invalidate_material(red, ordinary)
        for suffix, color in (("changed", (.25, 0, 0, 1)), ("restored", original_color)):
            Publish("material_factor_" + suffix, lambda color=color: SetFactor(color), lambda: material_sync.export_material(red, link), FactorExpected)

        def SetTexture(value):
            texture_node.image = value
            material_sync.invalidate_image_cache()
        for suffix, image in (("changed", replacement), ("restored", original_image)):
            Publish("texture_" + suffix, lambda image=image: SetTexture(image), lambda: material_sync.export_material(texture_material, link),
                    lambda: dict(BaseExpected(), **MaterialFiles(texture_material, texture_node.image)))

        original_energy = light.data.energy
        def LightExpected():
            value = BaseExpected()
            item = Entity(light)
            item["components"] = [{"type": "Ailu.ECS.LightComponent", "properties": {"_light._intensity": float(light.data.energy)}}]
            value["entities"].append(item)
            return value
        for suffix, energy in (("changed", original_energy + 7.0), ("restored", original_energy)):
            Publish("light_" + suffix, lambda energy=energy: setattr(light.data, "energy", energy), lambda: light_sync.export_light(light, link), LightExpected)
        original_far = camera.data.clip_end
        def CameraExpected():
            value = BaseExpected()
            item = Entity(camera)
            item["components"] = [{"type": "Ailu.ECS.CCamera", "properties": {"_camera._far_clip": float(camera.data.clip_end)}}]
            value["entities"].append(item)
            return value
        for suffix, far in (("changed", 321.0), ("restored", original_far)):
            Publish("camera_" + suffix, lambda far=far: setattr(camera.data, "clip_end", far), lambda: camera_sync.export_camera(camera, bpy.context.scene, link), CameraExpected)
        for suffix, name in (("changed", original_name + "_M2"), ("restored", original_name)):
            Publish("rename_" + suffix, lambda name=name: setattr(ordinary, "name", name), lambda: EmitObjects(False), BaseExpected)
        if world is None:
            raise ValueError("Controlled world fixture unexpectedly has no source World")
        def SetWorld(value):
            if background:
                background.inputs["Color"].default_value = value
            else:
                world.color = value[:3]
        for suffix, color in (("changed", (.12, .17, .23, 1)), ("restored", original_world_color)):
            Publish("world_" + suffix, lambda color=color: SetWorld(color), lambda: world_sync.export_world(bpy.context, link),
                    lambda: dict(BaseExpected(), **WorldFiles()))
        shared_location = shared.location.copy()
        def SetTransform(changed):
            ordinary.location = original_location + type(original_location)((.125 if changed else 0, 0, 0))
            shared.location = shared_location + type(shared_location)((0, .125 if changed else 0, 0))
        for suffix, changed in (("changed", True), ("restored", False)):
            Publish("transform_shared_" + suffix, lambda changed=changed: SetTransform(changed), lambda: EmitObjects(False), BaseExpected, tlas=True)
        def SetGeometry(changed):
            ordinary.data.vertices[0].co = original_vertex + type(original_vertex)((.0625 if changed else 0, 0, 0))
            ordinary.data.update()
        for suffix, changed in (("changed", True), ("restored", False)):
            Publish("geometry_shared_" + suffix, lambda changed=changed: SetGeometry(changed), lambda: EmitObjects(True), lambda: BaseExpected(True), tlas=True, packing=True)
        for suffix, visible in (("changed", False), ("restored", original_visible)):
            Publish("visibility_" + suffix, lambda visible=visible: setattr(ordinary, "visible_camera", visible), lambda: EmitObjects(False), BaseExpected, tlas=True, packing=True)
        def SetParent(value):
            ordinary.parent = value
            ordinary.matrix_world = original_world
        def ParentExpected():
            value = BaseExpected()
            if ordinary.parent:
                value["entities"][0]["fields"].append({"path": ["parent_guid"], "value": identity.get_guid(ordinary.parent)})
            else:
                value["entities"][0]["parent_name"] = "__BlenderLiveLink_" + session[:8]
            return value
        for suffix, value in (("changed", parent), ("restored", original_parent)):
            Publish("reparent_" + suffix, lambda value=value: SetParent(value), lambda: EmitObjects(False), ParentExpected)
        Publish("metadata_noop", lambda: None, lambda: EmitObjects(False), BaseExpected, mode="noop")
        stale = bytearray(saved_payload)
        struct.pack_into("<Q", stale, 36, 0)
        Publish("mesh_stale_revision", lambda: None, lambda: link.send(protocol.MESH_UPSERT, bytes(stale)), lambda: BaseExpected(True), mode="noop")
        if index != step_count:
            raise AssertionError("M2 step plan count mismatch")
        report["status"] = "PASS"
    except Exception as error:
        report.update(status="FAIL", error=f"{type(error).__name__}: {error}")
        Write(stage / "m2_scene_invalidation_sender_failed.json", report)
        raise
    finally:
        ordinary.name = original_name
        ordinary.parent = original_parent
        ordinary.matrix_world = original_world
        ordinary.visible_camera = original_visible
        ordinary.data.vertices[0].co = original_vertex
        ordinary.data.update()
        red_shader.inputs["Base Color"].default_value = original_color
        texture_node.image = original_image
        if world and original_world_color is not None:
            if background:
                background.inputs["Color"].default_value = original_world_color
            else:
                world.color = original_world_color[:3]
        bpy.context.view_layer.update()
        # Restore the owned Engine peer as well; failure cleanup is explicit and cannot imply inspected GPU restoration.
        try:
            if link.connected:
                material_sync.invalidate_image_cache()
                material_sync.export_material(red, link)
                material_sync.export_material(texture_material, link)
                object_sync.sync_object(bpy.context, ordinary, link, set(), True, False, False)
                world_sync.export_world(bpy.context, link)
                for obj in reversed(created_objects):
                    link.send_json(protocol.OBJECT_DELETE, {"guid": identity.get_guid(obj)})
                Drain()
                report["engine_restoration"] = "SENT_NOT_INDEPENDENTLY_INSPECTED_AFTER_CLEANUP"
            else:
                report["engine_restoration"] = "UNAVAILABLE_DISCONNECTED"
        except Exception as cleanup_error:
            report.update(status="FAIL", cleanup_error=str(cleanup_error))
        for obj in reversed(created_objects):
            bpy.data.objects.remove(obj, do_unlink=True)
        for data in created_data:
            if isinstance(data, bpy.types.Light):
                bpy.data.lights.remove(data)
            else:
                bpy.data.cameras.remove(data)
        if replacement is not None:
            bpy.data.images.remove(replacement)
        report["source_restored"] = (ordinary.name == original_name and ordinary.parent == original_parent and ordinary.visible_camera == original_visible
            and ordinary.data.vertices[0].co == original_vertex and tuple(red_shader.inputs["Base Color"].default_value) == original_color
            and texture_node.image == original_image and ordinary.matrix_world == original_world
            and (world is None or (tuple(background.inputs["Color"].default_value) if background else tuple(world.color)) == original_world_color))
        if not report["source_restored"]:
            report["status"] = "FAIL"
        if old_mode is None:
            os.environ.pop("AILU_BLENDER_DIAGNOSTICS_MODE", None)
        else:
            os.environ["AILU_BLENDER_DIAGNOSTICS_MODE"] = old_mode
        Write(stage / "m2_scene_invalidation_sender.json", report)
    return report
