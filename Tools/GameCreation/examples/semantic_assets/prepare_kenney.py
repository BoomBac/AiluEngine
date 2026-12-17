"""Prepare a reproducible, licensed M3 fixture from the supplied local Kenney and KayKit packs."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct


kTrees = ("Tree_1_A", "Tree_1_B", "Tree_1_C", "Tree_2_A", "Tree_2_B", "Tree_2_C", "Tree_2_D", "Tree_2_E",
          "Tree_3_A", "Tree_3_B", "Tree_3_C", "Tree_4_A", "Tree_4_B", "Tree_Bare_1_C", "Tree_Bare_2_C")
kChairs = ("chair", "chairCushion", "chairDesk", "chairModernCushion", "chairModernFrameCushion", "chairRounded")
kTables = ("tableCross", "table", "tableCloth", "tableCoffee", "tableCoffeeSquare", "tableCrossCloth", "tableRound",
           "sideTable", "sideTableDrawers")
kUnlit = "KHR_materials_unlit"


def Digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def ReadGlb(path):
    if path.stat().st_size > 16 * 1024 * 1024:
        raise ValueError("GLB exceeds the fixture size limit")
    data = path.read_bytes()
    if len(data) < 28 or struct.unpack_from("<4sII", data) != (b"glTF", 2, len(data)):
        raise ValueError("Expected a complete glTF 2.0 binary")
    offset, chunks = 12, []
    while offset < len(data):
        if offset + 8 > len(data):
            raise ValueError("Truncated GLB chunk")
        size, kind = struct.unpack_from("<II", data, offset)
        offset += 8
        if size % 4 or size > len(data) - offset:
            raise ValueError("Invalid GLB chunk length")
        chunks.append((kind, data[offset:offset + size]))
        offset += size
    if len(chunks) != 2 or chunks[0][0] != 0x4E4F534A or chunks[1][0] != 0x004E4942:
        raise ValueError("Expected one JSON and one BIN chunk")
    document = json.loads(chunks[0][1])
    buffers = document.get("buffers", [])
    if len(buffers) != 1 or "uri" in buffers[0] or not 0 < buffers[0]["byteLength"] <= len(chunks[1][1]):
        raise ValueError("Expected one embedded GLB buffer")
    if document.get("images") or document.get("textures"):
        raise ValueError("This adapter does not convert embedded images")
    if set(document.get("extensionsUsed", [])) != {kUnlit} or document.get("extensionsRequired"):
        raise ValueError("Only the Kenney unlit material extension is supported")
    for material in document.get("materials", []):
        extensions = material.get("extensions", {})
        if set(extensions) - {kUnlit}:
            raise ValueError("Unsupported material extension")
        if kUnlit in extensions:
            del extensions[kUnlit]
        if not extensions:
            material.pop("extensions", None)
    document.pop("extensionsUsed", None)
    document.pop("extensionsRequired", None)
    binary = chunks[1][1][:buffers[0]["byteLength"]]
    buffers[0]["uri"] = "geometry.bin"
    return document, binary


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source, output = args.source.resolve(strict=True), args.output.resolve()
    allowed = Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/sources").resolve()
    if not output.is_relative_to(allowed) or output == allowed or output.exists():
        raise ValueError("Use a new directory below the M3 sources artifact root")
    output.mkdir(parents=True, exist_ok=False)
    notices = output / "notices"
    notices.mkdir()
    packs = {
        "kaykit": source / "KayKit_Forest_Nature_Pack_1.0_FREE",
        "kenney": source / "Kenney_Furniture_Kit",
    }
    for name, pack in packs.items():
        notice = pack / "License.txt"
        content = notice.read_text(encoding="utf-8-sig")
        if "CC0" not in content or "creativecommons.org/publicdomain/zero/1.0" not in content:
            raise ValueError(f"Unexpected license notice: {notice}")
        shutil.copy2(notice, notices / f"{name}-LICENSE.txt")

    rows = []
    for category, names in (("tree", kTrees), ("chair", kChairs), ("table", kTables)):
        for name in names:
            pack_name = "kaykit" if category == "tree" else "kenney"
            pack = packs[pack_name]
            folder = output / category / name
            folder.mkdir(parents=True)
            if category == "tree":
                original = pack / "Assets/gltf" / (name + "_Color1.gltf")
                document = json.loads(original.read_text(encoding="utf-8"))
                if document.get("extensionsUsed") or document.get("extensionsRequired"):
                    raise ValueError(f"Unexpected glTF extension: {original}")
                shutil.copy2(original, folder / "model.gltf")
                dependencies = {}
                for kind in ("buffers", "images"):
                    for entry in document.get(kind, []):
                        uri = entry.get("uri")
                        if not isinstance(uri, str) or "/" in uri or "\\" in uri or ":" in uri or uri in (".", ".."):
                            raise ValueError(f"Unsupported dependency: {uri}")
                        dependency = original.parent / uri
                        shutil.copy2(dependency, folder / uri)
                        dependencies[uri] = Digest(dependency)
                original_copy = folder / "original.gltf"
                shutil.copy2(original, original_copy)
                operations = ["copy glTF and referenced dependencies without modification"]
            else:
                original = pack / "Models/GLTF format" / (name + ".glb")
                original_copy = folder / "original.glb"
                shutil.copy2(original, original_copy)
                document, binary = ReadGlb(original)
                (folder / "geometry.bin").write_bytes(binary)
                (folder / "model.gltf").write_text(json.dumps(document, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
                dependencies = {"geometry.bin": Digest(folder / "geometry.bin")}
                operations = ["unpack GLB JSON and BIN; preserve buffer bytes, geometry, transforms and base colors",
                              "remove KHR_materials_unlit for the native PBR importer; lighting response differs"]
                if category == "table" and not any(m.get("name") == "wood" for m in document.get("materials", [])):
                    raise ValueError(f"Expected an explicitly named wood material: {original}")
            tags = {
                "tree": ["tree", "outdoor", "lowpoly"],
                "chair": ["chair", "furniture", "indoor"],
                "table": ["table", "wood", "indoor", "furniture"],
            }[category]
            notice = notices / f"{pack_name}-LICENSE.txt"
            rows.append(dict(source=(folder / "model.gltf").relative_to(output).as_posix(), sha256=Digest(folder / "model.gltf"),
                             notice=notice.relative_to(output).as_posix(), notice_sha256=Digest(notice), license="CC0-1.0",
                             category=category, tags=tags, style="lowpoly", dependencies=dependencies,
                             original_source=original_copy.relative_to(output).as_posix(), original_sha256=Digest(original),
                             source_pack=pack_name, operations=operations))
    manifest = dict(version=1, assets=rows)
    (output / "inventory.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"Prepared {len(rows)} sources: {output / 'inventory.json'}")


if __name__ == "__main__":
    Main()
