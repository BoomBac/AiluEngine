from __future__ import annotations

import json
import platform
import sys

import bpy

response_prefix = "MCP_BLENDER:"


def roundValues(values: object, digits: int = 6) -> list[float]:
    return [round(float(value), digits) for value in values]


def activeScene() -> object:
    scene = getattr(bpy.context, "scene", None)
    if scene is None and len(bpy.data.scenes) > 0:
        scene = bpy.data.scenes[0]
    if scene is None:
        raise RuntimeError("No active Blender scene")
    return scene


def clampList(values: list[object], limit: int = 100) -> list[object]:
    return values[:limit]


def sceneInfo() -> dict[str, object]:
    scene = activeScene()
    objects = list(scene.objects)
    objects_by_type: dict[str, int] = {}
    for obj in objects:
        objects_by_type[obj.type] = objects_by_type.get(obj.type, 0) + 1
    active_camera = scene.camera.name if scene.camera is not None else None
    world_name = scene.world.name if scene.world is not None else None
    return {
        "blender_version": str(bpy.app.version_string),
        "python_version": platform.python_version(),
        "scene_name": scene.name,
        "frame_start": int(scene.frame_start),
        "frame_end": int(scene.frame_end),
        "frame_current": int(scene.frame_current),
        "object_count": len(objects),
        "objects_by_type": dict(sorted(objects_by_type.items())),
        "mesh_count": sum(1 for obj in objects if obj.type == "MESH"),
        "material_count": len(bpy.data.materials),
        "collection_count": len(bpy.data.collections),
        "camera_count": sum(1 for obj in objects if obj.type == "CAMERA"),
        "light_count": sum(1 for obj in objects if obj.type == "LIGHT"),
        "active_camera": active_camera,
        "world": world_name,
        "scene_count": len(bpy.data.scenes),
    }


def listObjects(arguments: dict[str, object]) -> dict[str, object]:
    scene = activeScene()
    object_type = arguments.get("object_type")
    collection_name = arguments.get("collection")
    name_contains = arguments.get("name_contains")
    offset = int(arguments.get("offset", 0))
    limit = min(max(int(arguments.get("limit", 50)), 1), 100)
    if offset < 0:
        raise ValueError("offset must be non-negative")
    if object_type is not None:
        object_type = str(object_type).upper()
    if name_contains is not None:
        name_contains = str(name_contains)
    candidates = list(scene.objects)
    if collection_name is not None:
        collection = bpy.data.collections.get(str(collection_name))
        if collection is None:
            raise LookupError(f"Collection not found: {collection_name}")
        candidates = [obj for obj in candidates if collection in obj.users_collection]
    if object_type:
        candidates = [obj for obj in candidates if obj.type.upper() == object_type]
    if name_contains:
        lowered = name_contains.lower()
        candidates = [obj for obj in candidates if lowered in obj.name.lower()]
    candidates.sort(key=lambda obj: obj.name.lower())
    total = len(candidates)
    page = candidates[offset : offset + limit]
    objects = [
        {
            "name": obj.name,
            "type": obj.type,
            "parent": obj.parent.name if obj.parent is not None else None,
            "collections": sorted(collection.name for collection in obj.users_collection),
            "hide_viewport": bool(obj.hide_viewport),
            "hide_render": bool(obj.hide_render),
        }
        for obj in page
    ]
    return {"total": total, "offset": offset, "limit": limit, "objects": objects}


def materialNames(obj: object) -> list[str]:
    names: list[str] = []
    if hasattr(obj, "material_slots"):
        for slot in obj.material_slots:
            if slot.material is not None:
                names.append(slot.material.name)
    return clampList(names, 100)


def meshInfo(obj: object) -> dict[str, object] | None:
    if obj.type != "MESH" or obj.data is None:
        return None
    mesh = obj.data
    return {
        "name": mesh.name,
        "vertices": len(mesh.vertices),
        "edges": len(mesh.edges),
        "polygons": len(mesh.polygons),
        "uv_layers": clampList(sorted(layer.name for layer in mesh.uv_layers), 100),
        "color_attributes": clampList(sorted(attribute.name for attribute in mesh.color_attributes), 100),
    }


def cameraInfo(obj: object) -> dict[str, object] | None:
    if obj.type != "CAMERA" or obj.data is None:
        return None
    data = obj.data
    return {
        "camera_type": str(getattr(data, "type", "UNKNOWN")),
        "lens_mm": round(float(data.lens), 4),
        "sensor_width_mm": round(float(data.sensor_width), 4),
        "clip_start": round(float(data.clip_start), 6),
        "clip_end": round(float(data.clip_end), 4),
    }


def lightInfo(obj: object) -> dict[str, object] | None:
    if obj.type != "LIGHT" or obj.data is None:
        return None
    data = obj.data
    return {
        "light_type": str(getattr(data, "type", "UNKNOWN")),
        "energy": round(float(getattr(data, "energy", 0.0)), 6),
        "color": roundValues(getattr(data, "color", [1.0, 1.0, 1.0]), 6),
    }


def inspectObject(arguments: dict[str, object]) -> dict[str, object]:
    scene = activeScene()
    name = arguments.get("name")
    if not isinstance(name, str) or not name:
        raise ValueError("name must be a non-empty string")
    obj = scene.objects.get(name)
    if obj is None:
        raise LookupError(f"Object not found: {name}")
    dimensions = None
    try:
        dimensions = roundValues(obj.dimensions, 6)
    except Exception:
        dimensions = None
    modifiers = [
        {
            "name": modifier.name,
            "type": modifier.type,
            "show_viewport": bool(modifier.show_viewport),
            "show_render": bool(modifier.show_render),
        }
        for modifier in clampList(list(obj.modifiers), 100)
    ]
    constraints = [
        {
            "name": constraint.name,
            "type": constraint.type,
            "mute": bool(getattr(constraint, "mute", False)),
        }
        for constraint in clampList(list(obj.constraints), 100)
    ]
    result: dict[str, object] = {
        "name": obj.name,
        "type": obj.type,
        "parent": obj.parent.name if obj.parent is not None else None,
        "children": clampList(sorted(child.name for child in obj.children), 100),
        "collections": sorted(collection.name for collection in obj.users_collection),
        "location": roundValues(obj.location, 6),
        "rotation_euler": roundValues(obj.rotation_euler, 6),
        "scale": roundValues(obj.scale, 6),
        "dimensions": dimensions,
        "hide_viewport": bool(obj.hide_viewport),
        "hide_render": bool(obj.hide_render),
        "hide_select": bool(obj.hide_select),
        "users": int(obj.users),
        "materials": materialNames(obj),
        "modifiers": modifiers,
        "constraints": constraints,
        "mesh": meshInfo(obj),
        "camera": cameraInfo(obj),
        "light": lightInfo(obj),
        "armature_bones": len(obj.data.bones) if obj.type == "ARMATURE" and obj.data is not None else None,
        "vertex_groups": len(getattr(obj, "vertex_groups", [])),
    }
    return result


def listMaterials(arguments: dict[str, object]) -> dict[str, object]:
    name_contains = arguments.get("name_contains")
    offset = int(arguments.get("offset", 0))
    limit = min(max(int(arguments.get("limit", 50)), 1), 100)
    if offset < 0:
        raise ValueError("offset must be non-negative")
    materials = sorted(bpy.data.materials, key=lambda material: material.name.lower())
    if name_contains:
        lowered = str(name_contains).lower()
        materials = [material for material in materials if lowered in material.name.lower()]
    total = len(materials)
    page = materials[offset : offset + limit]
    entries = []
    for material in page:
        node_count = 0
        if getattr(material, "use_nodes", False) and getattr(material, "node_tree", None) is not None:
            node_count = len(material.node_tree.nodes)
        entries.append(
            {
                "name": material.name,
                "users": int(material.users),
                "use_nodes": bool(getattr(material, "use_nodes", False)),
                "node_count": node_count,
            }
        )
    return {"total": total, "offset": offset, "limit": limit, "materials": entries}


def listCollections(arguments: dict[str, object]) -> dict[str, object]:
    offset = int(arguments.get("offset", 0))
    limit = min(max(int(arguments.get("limit", 100)), 1), 200)
    if offset < 0:
        raise ValueError("offset must be non-negative")
    collections = sorted(bpy.data.collections, key=lambda collection: collection.name.lower())
    total = len(collections)
    page = collections[offset : offset + limit]
    entries = [
        {
            "name": collection.name,
            "object_count": len(collection.objects),
            "child_collection_count": len(collection.children),
            "children": clampList(sorted(child.name for child in collection.children), 100),
            "hide_viewport": bool(collection.hide_viewport),
            "hide_render": bool(collection.hide_render),
        }
        for collection in page
    ]
    return {"total": total, "offset": offset, "limit": limit, "collections": entries}


def dispatch(command: str, arguments: dict[str, object]) -> dict[str, object]:
    if command == "scene_info":
        return sceneInfo()
    if command == "list_objects":
        return listObjects(arguments)
    if command == "inspect_object":
        return inspectObject(arguments)
    if command == "list_materials":
        return listMaterials(arguments)
    if command == "list_collections":
        return listCollections(arguments)
    raise ValueError(f"Unknown read-only command: {command}")


def writeResponse(payload: dict[str, object]) -> None:
    sys.stdout.write(response_prefix + json.dumps(payload, ensure_ascii=True, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def main() -> None:
    writeResponse({"ready": True, "scene_name": activeScene().name})
    for raw_line in sys.stdin:
        line = raw_line.strip()
        if not line:
            continue
        request_id = None
        try:
            request = json.loads(line)
            request_id = request.get("id")
            command = str(request.get("cmd", ""))
            arguments = request.get("args") or {}
            if not isinstance(arguments, dict):
                raise ValueError("args must be a JSON object")
            result = dispatch(command, arguments)
            writeResponse({"id": request_id, "ok": True, "result": result})
        except Exception as exc:
            message = str(exc).replace("\r", " ").replace("\n", " ")[:300]
            writeResponse({"id": request_id, "ok": False, "error": {"type": type(exc).__name__, "message": message}})


if __name__ == "__main__":
    main()
