"""Import a selected, licensed subset of Kenney's CC0 model packs for the FPS template.

Usage: python ImportKenneyTemplateModels.py <directory containing the two official zip files>
Geometry and UVs are preserved; the normal Ailu standard-PBR scene material uses the original palette.
"""
import base64
import hashlib
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile


def Guid(name):
    digest = hashlib.sha256(("S5Quality/3d/"+name).encode()).hexdigest()
    return f"{digest[:8]}-{digest[8:12]}-5{digest[13:16]}-a{digest[17:20]}-{digest[20:32]}"


def Write(file, document):
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(json.dumps(document, indent=2)+"\n", encoding="utf-8")


def Import(source_directory):
    root = Path(__file__).resolve().parents[2]/"Engine/Res/ProjTemplate/first-person"
    selection = [("blaster-kit", "blaster-a", "KenneyCarbine", True), ("blaster-kit", "blaster-n", "KenneyScatter", True),
                 ("space-station-kit", "computer-system", "KenneySentry", False),
                 ("space-station-kit", "computer-wide", "KenneyTerminal", False),
                 ("space-station-kit", "container-wide", "KenneyContainer", False)]
    manifest = []
    for pack, model, label, weapon in selection:
        with ZipFile(source_directory/(pack+".zip")) as archive:
            data = archive.read("Models/GLB format/"+model+".glb")
            json_length = struct.unpack_from("<I", data, 12)[0]
            document = json.loads(data[20:20+json_length])
            bin_start = 20+json_length
            binary_length, binary_type = struct.unpack_from("<II", data, bin_start)
            assert binary_type == 0x004e4942 and len(document["buffers"]) == 1
            binary = data[bin_start+8:bin_start+8+binary_length]
            document["buffers"][0]["uri"] = "data:application/octet-stream;base64,"+base64.b64encode(binary).decode()
            # Geometry alone is imported. The explicit project Material references the original palette by stable GUID.
            for key in ("materials", "textures", "images", "samplers", "extensionsUsed", "extensionsRequired"):
                document.pop(key, None)
            for mesh in document["meshes"]:
                for primitive in mesh["primitives"]:
                    primitive.pop("material", None)
            if weapon:
                # Native inspection confirms Kenney's open muzzle is source -Z; Ailu's normal glTF Z flip makes it local +Z.
                children = document["scenes"][document.get("scene", 0)]["nodes"]
                index = len(document["nodes"])
                document["nodes"].append({"name": label, "children": children})
                document["scenes"][document.get("scene", 0)]["nodes"] = [index]
            else:
                # Recenter the low-poly chassis / terminal for simple scene placement; preserve all proportions.
                children = document["scenes"][document.get("scene", 0)]["nodes"]
                index = len(document["nodes"])
                document["nodes"].append({"name": label, "translation": [0, -.3 if label == "KenneySentry" else 0, 0], "children": children})
                document["scenes"][document.get("scene", 0)]["nodes"] = [index]
            Write(root/"Assets/Meshes"/(label+".gltf"), document)
            Write(root/"Assets/Meshes"/(label+".alasset"), {"_header": {"_format_version": 1,
                "_guid": Guid("first-person/mesh/"+label), "_asset_type": "Ailu::Render::Mesh", "_asset_name": label, "_dependencies": []},
                "_file": label+".gltf", "_inner_file_name": "", "_import_setting": {"_is_recalculate_normals": False,
                "_import_flag": 1, "_is_combine_mesh": True, "_mesh_name": "", "_animation_stack_index": 0}})
            palette_name = "KenneyBlasterPalette" if pack == "blaster-kit" else "KenneyStationPalette"
            (root/"Assets/Textures"/(palette_name+".png")).write_bytes(archive.read("Models/GLB format/Textures/colormap.png"))
            (root/"Notices"/(pack+"-LICENSE.txt")).write_bytes(archive.read("License.txt"))
            manifest.append({"pack": pack, "source_model": model+".glb", "source_sha256": hashlib.sha256(data).hexdigest(),
                             "distributed_gltf": label+".gltf", "license": "CC0", "geometry_and_uvs": "preserved"})
    Write(root/"Notices/KENNEY-ASSETS.json", {"provider": "Kenney", "sources": ["https://kenney.nl/assets/blaster-kit",
        "https://kenney.nl/assets/space-station-kit"], "models": manifest})
    print("Imported", len(selection), "selected CC0 models and two original palette textures")


if __name__ == "__main__":
    Import(Path(sys.argv[1]).resolve(strict=True))
