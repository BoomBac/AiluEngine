"""Combine only owned test fixtures; no original scene or user preferences are opened or saved."""
import argparse
import hashlib
import json
import shutil
from pathlib import Path
import sys

import bpy
from mathutils import Vector


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--shared", type=Path, required=True)
    parser.add_argument("--uv", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    if bpy.data.filepath:
        raise RuntimeError("Factory startup required")
    for path in (args.shared, args.uv, args.output):
        if not path.resolve().is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
            raise ValueError("Only owned F: fixtures are permitted")
    args.output.mkdir(parents=True, exist_ok=False)
    image_directory = args.output / "images"
    image_directory.mkdir()
    dependencies = []
    for obj in list(bpy.data.objects):
        bpy.data.objects.remove(obj, do_unlink=True)
    for path, names in ((args.shared, ["Shared first", "Shared translated rotated"]), (args.uv, ["Runtime UV quad"])):
        before = hashlib.sha256(path.read_bytes()).hexdigest()
        old_images = {image.as_pointer() for image in bpy.data.images}
        with bpy.data.libraries.load(str(path), link=False) as (available, selected):
            if not set(names).issubset(available.objects):
                raise ValueError("Missing fixture objects")
            selected.objects = names
        for image in bpy.data.images:
            if image.as_pointer() in old_images or image.source != "FILE":
                continue
            candidates = {Path(bpy.path.abspath(image.filepath, library=image.library)),
                          Path(bpy.path.abspath(image.filepath, start=str(path.parent)))}
            available = [candidate for candidate in candidates if candidate.is_file()]
            if not available:
                raise ValueError("Missing fixture image: " + image.filepath)
            hashes = {hashlib.sha256(candidate.read_bytes()).hexdigest() for candidate in available}
            if len(hashes) != 1:
                raise ValueError("Ambiguous fixture image origins")
            digest = next(iter(hashes))
            filename = digest + available[0].suffix
            shutil.copyfile(available[0], image_directory / filename)
            image.filepath = "//images/" + filename
            dependencies.append({"image": image.name_full, "sha256": digest, "relative_path": "images/" + filename})
        for obj in selected.objects:
            bpy.context.scene.collection.objects.link(obj)
            if obj.name == "Runtime UV quad":
                obj.location = (-3, 0, 0)
        if hashlib.sha256(path.read_bytes()).hexdigest() != before:
            raise AssertionError("Input fixture was changed")
    camera = bpy.data.objects.new("Scope camera", bpy.data.cameras.new("Scope camera"))
    bpy.context.scene.collection.objects.link(camera)
    camera.location = (3, -7, 6)
    camera.rotation_euler = (Vector((0, 0, 0)) - camera.location).to_track_quat("-Z", "Y").to_euler()
    camera.data.lens = 35
    bpy.context.scene.camera = camera
    light = bpy.data.objects.new("Scope light", bpy.data.lights.new("Scope light", "AREA"))
    bpy.context.scene.collection.objects.link(light)
    light.location, light.data.energy = (0, 0, 6), 1000
    scene = bpy.context.scene
    scene.render.resolution_x, scene.render.resolution_y = 800, 600
    scene.render.resolution_percentage = 100
    path = args.output / "input.blend"
    bpy.ops.wm.save_as_mainfile(filepath=str(path), relative_remap=False)
    (args.output / "summary.json").write_text(json.dumps({"status": "PASS", "source": str(path),
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(), "mesh_objects": 3, "dependencies": dependencies}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    Main()
