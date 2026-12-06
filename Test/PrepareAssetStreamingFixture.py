#!/usr/bin/env python3
"""Prepare isolated M0 inputs. Structural validation is not Engine/GPU acceptance.

Uses only Python's standard library and repository template inputs. Existing output
is rejected: cold/hot DDC runs must use this isolated project's Library directory.
"""

import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import shutil
import struct
import uuid
import zlib

kNamespace = uuid.UUID("f5619b0f-42be-50cb-a08a-4ec3b4ecfa73")
kDefaultOutput = Path("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M0/fixture")


def Guid(name):
    return str(uuid.uuid5(kNamespace, name))


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def WriteJson(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def Header(name, asset_type, dependencies=()):
    return {"_format_version": 1, "_guid": Guid(name), "_asset_type": asset_type, "_asset_name": name,
            "_dependencies": [{"_guid": guid, "_type": "kRuntime"} for guid in dependencies]}


def WriteTexture(path):
    # A deterministic 4x2 RGBA test pattern, produced by a standard PNG encoder.
    def Chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    row = bytes([255, 32, 32, 255] * 2 + [32, 64, 255, 255] * 2)
    pixels = b"\0" + row + b"\0" + row
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + Chunk(b"IHDR", struct.pack(">2I5B", 4, 2, 8, 6, 0, 0, 0))
                     + Chunk(b"IDAT", zlib.compress(pixels, 9)) + Chunk(b"IEND", b""))


def Gltf(name, reordered=False, embedded=False):
    # Two real indexed triangles, independent positions/normals/UVs, two material slots.
    positions = [-1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0]
    normals = [0, 0, 1] * 6
    uvs = [0, 0, 0.5, 1, 0.5, 0, 0.5, 0, 0.5, 1, 1, 0]
    blobs = [struct.pack("<18f", *positions), struct.pack("<18f", *normals), struct.pack("<12f", *uvs),
             struct.pack("<3I", 0, 2, 1), struct.pack("<3I", 3, 5, 4)]
    offset = 0
    views = []
    for blob in blobs:
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(blob)})
        offset += len(blob)
    accessors = [{"bufferView": 0, "componentType": 5126, "count": 6, "type": "VEC3", "min": [-1, 0, 0], "max": [1, 1, 0]},
                 {"bufferView": 1, "componentType": 5126, "count": 6, "type": "VEC3"},
                 {"bufferView": 2, "componentType": 5126, "count": 6, "type": "VEC2"},
                 {"bufferView": 3, "componentType": 5125, "count": 3, "type": "SCALAR"},
                 {"bufferView": 4, "componentType": 5125, "count": 3, "type": "SCALAR"}]
    primitives = [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3 + index,
                   "material": index, "mode": 4} for index in range(2)]
    if reordered:
        primitives.reverse()
    data = b"".join(blobs)
    materials = [{"name": f"Embedded{index}", "pbrMetallicRoughness": {"baseColorFactor": color, "roughnessFactor": 0.6}}
                 for index, color in enumerate(([1, 0.1, 0.1, 1], [0.1, 0.2, 1, 1]))]
    return {"asset": {"version": "2.0", "generator": "Ailu AssetSystem M0 deterministic fixture"},
            "buffers": [{"byteLength": len(data), "uri": "data:application/octet-stream;base64," + base64.b64encode(data).decode()}],
            "bufferViews": views, "accessors": accessors, "materials": materials if embedded else materials[:1],
            "meshes": [{"name": name, "primitives": primitives if embedded else [dict(primitives[0], material=0)]}],
            "nodes": [{"name": name, "mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0}


def Entity(name, position=(0, 0, 0), parent="", mesh=None, material=None):
    entity = {"_entity_guid": Guid("entity/" + name),
              "_tag_component": {"_name": name, "_tag": "AssetStreamingM0", "_layer_mask": 1,
                                 "_source_scene_guid": "", "_source_object_guid": "", "_prefab_entity": ""},
              "_disabled_components": [],
              "_transform_component": {"_position": list(position), "_rotation": [0, 0, 0, 1], "_scale": [1, 1, 1]},
              "_hierarchy_component": {"_parent_guid": parent, "_sibling_index": 0,
                                       "_inv_matrix_attach": "1,0,0,0;0,1,0,0;0,0,1,0;0,0,0,1", "_enabled": True}}
    if mesh:
        entity["_static_mesh_component"] = {"_mesh_guid": mesh, "_material_guids": [material] if material else []}
    return entity


def Prepare(repo, output, entity_count):
    if output.exists():
        raise ValueError("Output must be a new directory; existing evidence is never overwritten: " + str(output))
    if output == repo or repo in output.parents:
        raise ValueError("Fixture output must be outside the repository")
    template = repo / "Engine/Res/ProjTemplate/rendering-showcase"
    shutil.copytree(template, output)
    assets = output / "Assets"
    database = ReadJson(output / "Config/TemplateAssetDatabase.json")
    added = []

    def Add(path, document):
        WriteJson(assets / path, document)
        row = {"guid": document["_header"]["_guid"], "path": "project://" + path, "type": document["_header"]["_asset_type"]}
        database["assets"].append(row)
        added.append(row)

    texture = ReadJson(repo / "Engine/Res/ProjTemplate/platformer/Assets/Textures/Platformer/player.alasset")
    texture["_header"] = Header("T", "Ailu::Render::Texture2D")
    texture["_file"] = "T.png"
    texture["_import_setting"]["_is_readable"] = True
    WriteTexture(assets / "Fixture/Textures/T.png")
    Add("Fixture/Textures/T.alasset", texture)
    shader = ReadJson(repo / "Engine/Res/Shaders/hlsl/defered_standard_lit.alasset")
    shader["_header"] = Header("S", "Ailu::Render::Shader")
    shader["_file"] = "engine://Shaders/hlsl/defered_standard_lit.hlsl"
    Add("Fixture/Shaders/S.alasset", shader)
    material = ReadJson(template / "Assets/Materials/Blue.alasset")
    material["_header"] = Header("M", "Ailu::Render::Material", (Guid("S"), Guid("T")))
    material["_shader_guid"] = Guid("S")
    for prop in material["_texture_properties"]:
        if prop["_name"] == "_AlbedoTex":
            prop["_texture_guid"] = Guid("T")
    Add("Fixture/Materials/M.alasset", material)
    for name in ("A", "B", "Embedded"):
        embedded = name == "Embedded"
        WriteJson(assets / f"Fixture/Meshes/{name}.gltf", Gltf(name, embedded=embedded))
        mesh = {"_header": Header(name, "Ailu::Render::Mesh", () if embedded else (Guid("M"),)),
                "_file": name + ".gltf", "_inner_file_name": name,
                "_import_setting": {"_is_recalculate_normals": False, "_import_flag": 1,
                                    "_is_combine_mesh": False, "_mesh_name": name, "_animation_stack_index": 0},
                "_skeleton": "", "_materials": [""] * 2 if embedded else [Guid("M")],
                "_material_identity_version": 1, "_embedded_materials": []}
        if embedded:
            for index in range(2):
                mesh["_embedded_materials"].append({"_local_id": Guid(f"embedded/local/{index}"), "_binding_key": "",
                    "_legacy_slots": [index], "_slot": index, "_name": f"Embedded{index}", "_source_id": 0,
                    "_texture_paths": [], "_diffuse": [1, 0.1, 0.1, 1] if index == 0 else [0.1, 0.2, 1, 1],
                    "_specular": [1, 1, 1, 1], "_emissive": [0, 0, 0, 1], "_roughness": 0.6})
        Add(f"Fixture/Meshes/{name}.alasset", mesh)
        if embedded:
            # Separate inputs, deliberately outside Assets/database. A test explicitly applies and reloads them.
            WriteJson(output / "Variants/slot-reordered/Embedded.gltf", Gltf(name, reordered=True, embedded=True))
            reordered = copy.deepcopy(mesh)
            reordered["_embedded_materials"][0]["_slot"] = 1
            reordered["_embedded_materials"][1]["_slot"] = 0
            WriteJson(output / "Variants/slot-reordered/Embedded.alasset", reordered)
    sprites = [{"_guid": Guid(f"sprite/{index}"), "_name": f"Sprite{index}", "_uv_rect": [index * 0.5, 0, 0.5, 1],
                "_pivot": [0.5, 0.5], "_size": 1, "_border": [0, 0, 0, 0]} for index in range(2)]
    Add("Fixture/Sprites/Atlas.alasset", {"_header": Header("Atlas", "Ailu::Render::SpriteAtlas", (Guid("T"),)),
                                        "_texture": Guid("T"), "_sprites": sprites})
    Add("Fixture/Animations/Clip.alasset", {"_header": Header("Clip", "Ailu::AnimationClip", tuple(s["_guid"] for s in sprites)),
        "_clip_name": "M0SpriteClip", "_frame_count": 2, "_duration": 1, "_frame_rate": 2, "_frame_duration": 0.5,
        "_is_looping": True, "_skeleton": "", "_preview_mesh_guid": "", "_tracks": [], "_events": [],
        "_sprite_frames": [{"_time": index * 0.5, "_sprite": sprite["_guid"]} for index, sprite in enumerate(sprites)]})
    root = Entity("PrefabRoot", mesh=Guid("A"), material=Guid("M"))
    child = Entity("PrefabChild", (0, 1.5, 0), root["_entity_guid"], Guid("A"), Guid("M"))
    prefab_entities = [{"_guid": Guid("prefab/local/" + str(index)), "_parent": "" if index == 0 else Guid("prefab/local/0"),
                        "_name": e["_tag_component"]["_name"], "_enabled": True, "_entity": copy.deepcopy(e)}
                       for index, e in enumerate((root, child))]
    Add("Fixture/Prefabs/Pair.alprefab", {"_header": Header("Pair", "Ailu::PrefabAssetDocument", (Guid("A"), Guid("M"))),
                                         "_root": Guid("prefab/local/0"), "_entities": prefab_entities})
    for index, entity in enumerate((root, child)):
        entity["_tag_component"]["_prefab_entity"] = Guid("prefab/local/" + str(index))
    script = {"_header": Header("Script", "Ailu::ScriptAsset"), "_file": "Observe.lua"}
    Add("Fixture/Scripts/Observe.alasset", script)
    source_script = """local script = {}

function script:on_create()
    engine.log_info("[AssetStreamingM0] Observe:on_create")
end

function script:on_destroy()
    engine.log_info("[AssetStreamingM0] Observe:on_destroy")
end

return script
"""
    (assets / "Fixture/Scripts/Observe.lua").write_text(source_script, encoding="utf-8")
    source = ReadJson(assets / "Scenes/Main.almap")
    source["_header"] = Header("Main", "Ailu::SceneManagement::Scene")
    source["_header"]["_dependencies"] = [{"_guid": Guid(name), "_type": "kRuntime"} for name in ("A", "B", "M", "Embedded", "Atlas", "Clip", "Pair", "Script")]
    primary = [Entity("Shared0", (-2, 1, 0), mesh=Guid("A"), material=Guid("M")),
               Entity("Shared1", (0, 1, 0), mesh=Guid("A"), material=Guid("M")),
               Entity("ExclusiveB", (2, 1, 0), mesh=Guid("B"), material=Guid("M")),
               Entity("EmbeddedSlots", (0, 2, 2), mesh=Guid("Embedded"))]
    primary[3]["_static_mesh_component"]["_material_guids"] = [Guid("Embedded") + ":EmbeddedMaterial:" + Guid(f"embedded/local/{index}") for index in range(2)]
    representative = Entity("Representatives", (0, 3, 0))
    first_person = ReadJson(repo / "Engine/Res/ProjTemplate/first-person/Assets/Scenes/Main.almap")
    physics = next(e for e in first_person["_entities"] if "_rigidbody_component" in e and "_collider_component" in e)
    representative["_rigidbody_component"] = copy.deepcopy(physics["_rigidbody_component"])
    representative["_collider_component"] = copy.deepcopy(physics["_collider_component"])
    representative["_script_component"] = {"_script_asset": Guid("Script"), "_properties": []}
    representative["_animator_component"] = {"_controller_guid": "", "_clip_guid": Guid("Clip"), "_speed": 1, "_play_on_awake": True, "_root_motion_mode": 0}
    representative["_sprite_renderer_component"] = {"_sprite_guid": sprites[0]["_guid"], "_material_guid": "", "_color": [1, 1, 1, 1],
        "_sorting_layer": 0, "_order_in_layer": 0, "_blend_mode": 0, "_flip_x": False, "_flip_y": False, "_visible": True}
    source["_entities"].extend(primary + [root, child, representative])
    source["_prefab_instances"].append({"_prefab_asset": Guid("Pair"), "_root_entity": root["_entity_guid"], "_overrides": []})
    source_uri = "project://Scenes/Main.almap"
    database["assets"] = [row for row in database["assets"] if row["path"] != source_uri]
    Add("Scenes/Main.almap", source)
    streaming = copy.deepcopy(source)
    streaming["_header"] = Header("Streaming", "Ailu::SceneManagement::Scene", (Guid("A"), Guid("B"), Guid("M")))
    streaming["_entities"] = [copy.deepcopy(e) for e in source["_entities"]
                               if any(k in e for k in ("_camera_component", "_light_component", "_environment_component"))]
    streaming["_prefab_instances"] = []
    for index in range(entity_count):
        name = "Static" + str(index)
        streaming["_entities"].append(Entity(name, ((index % 50) * 2, 0, (index // 50) * 2),
                                             mesh=Guid("B" if index == entity_count - 1 else "A"), material=Guid("M")))
    Add("Scenes/Streaming.almap", streaming)
    descriptor = ReadJson(output / "Sample.ailuproject")
    descriptor["_project_name"] = "AssetStreamingM0"
    descriptor["_project_guid"] = Guid("project")
    WriteJson(output / "Sample.ailuproject", descriptor)
    database["assets"].sort(key=lambda row: row["path"])
    WriteJson(output / "Config/TemplateAssetDatabase.json", database)
    WriteJson(output / "Library/AssetDatabase.json", database)
    profiles = ReadJson(output / "Config/BuildProfiles.json")
    profile = profiles["profiles"]["windows_development"]
    profile["scenes"] = [source_uri, "project://Scenes/Streaming.almap"]
    profile["additionalAssets"].extend(row["path"] for row in added if row["path"] not in profile["scenes"])
    WriteJson(output / "Config/BuildProfiles.json", profiles)
    summary = Validate(repo, output, entity_count)
    summary["validation_level"] = "STRUCTURAL_ONLY; Engine deserialize/load, GPU, reload, Play and package runtime NOT RUN"
    summary["limitations"] = ["Repository Engine domain is required; shader S refers to its real standard-lit source.",
        "No cold/hot performance numbers, handler/cache counters or payload measurements are produced by this preparer.",
        "Slot reordering is prepared as a variant input; it has not been applied to a running Engine.",
        "Streaming scene has full ordinary Scene documents; it contains no future streaming configuration fields."]
    summary["inputs_sha256"] = {str(path.relative_to(output)).replace('\\', '/'): hashlib.sha256(path.read_bytes()).hexdigest()
                               for path in sorted(output.rglob('*')) if path.is_file()}
    WriteJson(output / "FixtureManifest.json", summary)
    return summary


def Validate(repo, output, entity_count):
    database = ReadJson(output / "Library/AssetDatabase.json")["assets"]
    guids = [row["guid"] for row in database]
    paths = [row["path"] for row in database]
    assert len(guids) == len(set(guids)), "duplicate catalog GUID"
    assert len(paths) == len(set(paths)), "duplicate catalog URI"
    for row in database:
        document = ReadJson(output / "Assets" / row["path"].removeprefix("project://"))
        assert document["_header"]["_guid"] == row["guid"], row["path"]
        assert document["_header"]["_asset_type"] == row["type"], row["path"]
    main = ReadJson(output / "Assets/Scenes/Main.almap")
    streaming = ReadJson(output / "Assets/Scenes/Streaming.almap")
    for scene in (main, streaming):
        entity_guids = {e["_entity_guid"] for e in scene["_entities"]}
        assert len(entity_guids) == len(scene["_entities"]), "duplicate scene entity identity"
        for entity in scene["_entities"]:
            parent = entity.get("_hierarchy_component", {}).get("_parent_guid", "")
            assert not parent or parent in entity_guids, "unresolved hierarchy parent"
    static = [e for e in streaming["_entities"] if e["_tag_component"]["_name"].startswith("Static")]
    assert len(static) == entity_count
    assert sum(e["_static_mesh_component"]["_mesh_guid"] == Guid("B") for e in static) == 1
    assert sum(e["_static_mesh_component"]["_mesh_guid"] == Guid("A") for e in static) == entity_count - 1
    by_name = {e["_tag_component"]["_name"]: e for e in main["_entities"]}
    assert by_name["Shared0"]["_static_mesh_component"] == by_name["Shared1"]["_static_mesh_component"]
    animator = by_name["Representatives"]["_animator_component"]
    expected_fields = {"_controller_guid", "_clip_guid", "_speed", "_play_on_awake", "_root_motion_mode"}
    assert set(animator) == expected_fields, "Animator must match SceneAnimatorComponentDocument"
    assert animator["_clip_guid"] == Guid("Clip") and animator["_play_on_awake"] is True
    script_source = (output / "Assets/Fixture/Scripts/Observe.lua").read_text(encoding="utf-8")
    assert script_source.startswith("local script = {}") and script_source.rstrip().endswith("return script")
    for lifecycle in ("on_create", "on_destroy"):
        assert f"function script:{lifecycle}()" in script_source
        assert script_source.count(f"[AssetStreamingM0] Observe:{lifecycle}") == 1
    atlas = ReadJson(output / "Assets/Fixture/Sprites/Atlas.alasset")
    assert len(atlas["_sprites"]) == 2 and len({s["_guid"] for s in atlas["_sprites"]}) == 2
    original = ReadJson(output / "Assets/Fixture/Meshes/Embedded.alasset")
    reordered = ReadJson(output / "Variants/slot-reordered/Embedded.alasset")
    assert {m["_local_id"] for m in original["_embedded_materials"]} == {m["_local_id"] for m in reordered["_embedded_materials"]}
    assert [m["_slot"] for m in original["_embedded_materials"]] == [0, 1]
    assert [m["_slot"] for m in reordered["_embedded_materials"]] == [1, 0]
    for gltf_path in list((output / "Assets/Fixture/Meshes").glob("*.gltf")) + [output / "Variants/slot-reordered/Embedded.gltf"]:
        gltf = ReadJson(gltf_path)
        data = base64.b64decode(gltf["buffers"][0]["uri"].split(',', 1)[1], validate=True)
        assert len(data) == gltf["buffers"][0]["byteLength"]
        assert all(v["byteOffset"] + v["byteLength"] <= len(data) for v in gltf["bufferViews"])
        for primitive in gltf["meshes"][0]["primitives"]:
            accessor = gltf["accessors"][primitive["indices"]]
            view = gltf["bufferViews"][accessor["bufferView"]]
            triangle = struct.unpack_from("<3I", data, view["byteOffset"])
            points = [struct.unpack_from("<3f", data, index * 12) for index in triangle]
            edge_a = [points[1][axis] - points[0][axis] for axis in range(3)]
            edge_b = [points[2][axis] - points[0][axis] for axis in range(3)]
            assert edge_a[0] * edge_b[1] - edge_a[1] * edge_b[0] > 0, "source winding must agree with +Z normals"
    return {"project": str(output / "Sample.ailuproject"), "catalog_assets": len(database), "main_entities": len(main["_entities"]),
            "streaming_entities": len(streaming["_entities"]), "static_entities": len(static), "atlas_sprites": 2,
            "embedded_materials": 2, "fixed_identities": {name: Guid(name) for name in ("T", "S", "M", "A", "B", "Embedded", "Atlas", "Clip", "Pair")}}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, default=kDefaultOutput)
    parser.add_argument("--entities", type=int, default=2000)
    args = parser.parse_args()
    if args.entities < 2000:
        parser.error("M0 fixture requires at least 2000 static entities")
    result = Prepare(args.repo.resolve(), args.output.resolve(), args.entities)
    print(json.dumps({key: value for key, value in result.items() if key != "inputs_sha256"}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    Main()
