"""Inventory legacy format declarations, native mappings and source references.

The declaration/mapping snapshot defaults to the frozen pre-M5 commit b412ed0b,
so replay after migration retains the old serialized ordinals and switch gaps.
Optional creation evidence annotates only formats/usages actually probed by a
passing FORMAT-LEGACY run; source references do not imply callsite execution.
"""

import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import subprocess


def ReadSnapshot(root, revision, relative_path):
    return subprocess.check_output(["git", "show", f"{revision}:{relative_path}"], cwd=root).decode("utf-8-sig")


def EnumValues(source, enum_type):
    match = re.search(r"enum\s+class\s+" + enum_type + r"\b[^\{]*\{(.*?)\};", source, re.S)
    if match is None:
        raise ValueError(f"Missing enum: {enum_type}")
    body = re.sub(r"//[^\n]*|/\*.*?\*/", "", match.group(1), flags=re.S)
    values = []
    current_value = -1
    for item in body.split(","):
        item = item.strip()
        if not item:
            continue
        parts = item.split("=", 1)
        current_value = int(parts[1].strip(), 0) if len(parts) > 1 else current_value + 1
        values.append((parts[0].strip(), current_value))
    return values


def SwitchMapping(source, function_name, input_type, output_pattern):
    match = re.search(r"\b" + function_name + r"\s*\([^)]*\)\s*\{", source)
    if match is None:
        raise ValueError(f"Missing mapping: {function_name}")
    start = match.end()
    end = source.find("\n    }", start) if input_type == "EALGFormat" else source.find("\n        }", start)
    body = source[start:end]
    mapping = {}
    for cases, result in re.findall(r"((?:\s*case\s+" + input_type + r"::\w+\s*:\s*)+)return\s+(" + output_pattern + r")\s*;", body):
        for case in re.findall(input_type + r"::(\w+)", cases):
            mapping[case] = result
    return mapping


def Category(name):
    if "TYPELESS" in name:
        return "Typeless/ViewLegacy"
    if "BC" in name:
        return "Compressed"
    if re.search(r"(?:Format|^k)D(?:16|24|32)", name) or name in ("kDepth", "kShadowMap"):
        return "DepthStencil" if "S8" in name or "Depth" in name else "Depth"
    if name in ("kUnknown", "kALGFormatUNKOWN"):
        return "Unknown"
    if any(token in name for token in ("R8G8_B8G8", "G8R8_G8B8", "XR_BIAS", "R1_UNORM", "A8_UNORM", "B5G")):
        return "Packed/SpecialLegacy"
    return "Color"


def MigrationDisposition(name):
    if name == "kALGFormatUNKOWN":
        return "Invalid/Unknown"
    if "TYPELESS" in name or name in ("kALGFormatR1_UNORM", "kALGFormatR8G8_B8G8_UNORM", "kALGFormatG8R8_G8B8_UNORM",
                                     "kALGFormatR10G10B10_XR_BIAS_A2_UNORM"):
        return "Legacy/UnsupportedPublicPixelFormat"
    return "Active/TypedPublicPixelFormat"


def Purpose(relative_path):
    path = relative_path.lower()
    if "/generated/" in path:
        return "reflection-generated"
    if "/assets/" in path or "/parser/" in path:
        return "asset-import/artifact-serialization"
    if "pso" in path or "pipelinestate" in path:
        return "pipeline/PSO-recipe"
    if "/rendergraph/" in path:
        return "rendergraph-logical-resource"
    if "/rhi/dx12/" in path:
        return "native-resource/view/binding"
    if relative_path.startswith("Editor/"):
        return "editor-display/picking/preview"
    if relative_path.startswith("Test/"):
        return "test-fixture"
    if "/imagecapture/" in path:
        return "readback/encoding"
    return "runtime-render/resource-callsite"


def LoadCreationEvidence(directory, declarations):
    if directory is None:
        return {}, None
    directory = directory.resolve()
    result_path = directory / "result.json"
    result = json.loads(result_path.read_text(encoding="utf-8-sig"))
    validation = result.get("validation", {})
    if result.get("case_id") != "FORMAT-LEGACY" or result.get("status") != "PASS" or validation.get("errors") != 0:
        raise ValueError("Creation evidence requires FORMAT-LEGACY PASS and validation.errors == 0")
    evidence_path = directory / "legacy-format-gpu.csv"
    ordinal_names = {value: name for name, value in declarations["EALGFormat"]}
    observed = {}
    counts = {"ordinary": 0, "artifact": 0, "depth": 0, "negative": 0}
    rejected_2d_usages = {0: "unknown_format", 27: "typeless_public_format", 29: "sRGB_storage", 71: "compressed_storage"}
    with evidence_path.open(encoding="utf-8-sig", newline="") as stream:
        for row_number, row in enumerate(csv.DictReader(stream), 2):
            kind = row["kind"]
            ordinal = int(row["legacy_format"])
            if row.get("result") != "PASS" or kind not in counts or ordinal not in ordinal_names:
                raise ValueError(f"Invalid creation evidence row {row_number}")
            if kind in ("ordinary", "artifact"):
                if int(row["fence"]) <= 0 or int(row["bytes"]) <= 0 or int(row["mips"]) <= 0:
                    raise ValueError(f"{kind} evidence row {row_number} lacks completed upload/readback data")
                path_label = "ORDINARY_CPU_UPLOAD_READBACK" if kind == "ordinary" else "ARTIFACT_UPLOAD_READBACK"
                observation = f"PASS_{path_label}[{row['name']}]"
            elif kind == "depth":
                observation = "PASS_DEPTH_RESOURCE_DSV_CREATION"
            else:
                usage = rejected_2d_usages.get(ordinal, "unspecified_2D_usage") if row["name"] == "2D" else row["name"]
                observation = f"PASS_EXPECTED_REJECTION[{usage}]"
            counts[kind] += 1
            observed.setdefault(ordinal_names[ordinal], []).append({
                "result": observation, "kind": kind, "evidence": f"{evidence_path.as_posix()}:{row_number}",
            })
    if not all(counts[kind] for kind in ("artifact", "depth", "negative")):
        raise ValueError("Creation evidence must contain artifact, depth and expected-rejection probes")
    return observed, {
        "result_path": result_path.as_posix(), "csv_path": evidence_path.as_posix(),
        "validation": validation, "case_rows": counts, "probed_legacy_formats": len(observed),
        "scope": "Only the named format/fixture usages were probed; listed source callsites are not implied to have executed.",
        "observations": observed,
    }


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--baseline-ref", default="b412ed0bd06f81903c1724be6751dd6021b71cde")
    parser.add_argument("--creation-evidence", type=Path, help="Passing FORMAT-LEGACY run directory containing result.json and legacy-format-gpu.csv")
    args = parser.parse_args()
    root = args.root.resolve()
    alg_source = ReadSnapshot(root, args.baseline_ref, "Engine/Inc/Render/AlgFormat.h")
    texture_source = ReadSnapshot(root, args.baseline_ref, "Engine/Inc/Render/Texture.h")
    declarations = {
        "EALGFormat": EnumValues(alg_source, "EALGFormat"),
        "ETextureFormat": EnumValues(texture_source, "ETextureFormat"),
        "ERenderTargetFormat": EnumValues(texture_source, "ERenderTargetFormat"),
    }
    observations, creation_evidence = LoadCreationEvidence(args.creation_evidence, declarations)
    native = SwitchMapping(alg_source, "ConvertToDXGIFormat", "EALGFormat", r"DXGI_FORMAT_\w+")
    texture_map = SwitchMapping(texture_source, "ConvertTextureFormatToPixelFormat", "ETextureFormat", r"EALGFormat::\w+")
    texture_map["kUnknown"] = "EALGFormat::kALGFormatUNKOWN"
    target_map = SwitchMapping(texture_source, "ConvertRenderTextureFormatToPixelFormat", "ERenderTargetFormat", r"EALGFormat::\w+")
    legacy_maps = {"ETextureFormat": texture_map, "ERenderTargetFormat": target_map}
    tokens = {(enum_type, name): {} for enum_type, entries in declarations.items() for name, _ in entries}
    enum_refs = {enum_type: {} for enum_type in declarations}
    paths = subprocess.check_output(["rg", "--files", "Engine/Inc", "Engine/Src", "Editor", "Player", "Test", "-g", "!**/Ext/**"], cwd=root)
    suffixes = {".h", ".hpp", ".cpp", ".cc", ".cxx", ".inl", ".py", ".ps1"}
    for relative_path in paths.decode("utf-8").splitlines():
        relative_path = relative_path.replace("\\", "/")
        if Path(relative_path).suffix not in suffixes or relative_path == "Test/InventoryRhiFormats.py":
            continue
        lines = (root / relative_path).read_text(encoding="utf-8-sig", errors="replace").splitlines()
        for line_number, line in enumerate(lines, 1):
            # Remove end-of-line comments; source declarations remain in their own inventory rows.
            code = line.split("//", 1)[0]
            for enum_type in declarations:
                if re.search(r"\b" + enum_type + r"\b", code):
                    enum_refs[enum_type].setdefault(relative_path, []).append(line_number)
            for enum_type, name in re.findall(r"\b(EALGFormat|ETextureFormat|ERenderTargetFormat)::(\w+)", code):
                if (enum_type, name) in tokens:
                    tokens[(enum_type, name)].setdefault(relative_path, []).append(line_number)
    rows = []
    for enum_type, entries in declarations.items():
        for name, value in entries:
            legacy_format = name if enum_type == "EALGFormat" else legacy_maps[enum_type].get(name, "").removeprefix("EALGFormat::")
            mapped_format = native.get(legacy_format, "DXGI_FORMAT_UNKNOWN (implicit fallback)")
            references = tokens[(enum_type, name)] or {"": []}
            probes = observations.get(legacy_format, [])
            for relative_path, line_numbers in references.items():
                rows.append({
                    "enum_type": enum_type, "enum_name": name, "serialized_value": value,
                    "category": Category(legacy_format or name), "legacy_pixel_format": legacy_format,
                    "migration_disposition": MigrationDisposition(legacy_format),
                    "baseline_native_mapping": mapped_format, "baseline_mapping_explicit": legacy_format in native,
                    "usage_file": relative_path, "usage_lines": ";".join(map(str, line_numbers)),
                    "purpose": Purpose(relative_path) if relative_path else "declaration-only",
                    "persistence": "u32 cooked texture artifact; reflected ordinal retained" if enum_type == "EALGFormat"
                    else "reflected enum ordinal retained; high-level preset mapping",
                    "native_creation_result": ";".join(probe["result"] for probe in probes) if probes else "NOT_PROBED",
                    "native_creation_evidence": ";".join(probe["evidence"] for probe in probes),
                })
        # Include generic type uses (artifact casts, PSO members, API signatures) even when no enumerator is named.
        for relative_path, line_numbers in enum_refs[enum_type].items():
            rows.append({
                "enum_type": enum_type, "enum_name": "(type-reference)", "serialized_value": "",
                "category": "TypeReference", "legacy_pixel_format": "", "migration_disposition": "PreserveLegacyABI",
                "baseline_native_mapping": "", "baseline_mapping_explicit": "", "usage_file": relative_path,
                "usage_lines": ";".join(map(str, line_numbers)), "purpose": Purpose(relative_path),
                "persistence": "Inspect owning API/serialization path; see enum ordinal rows",
                "native_creation_result": "N/A_TYPE_REFERENCE", "native_creation_evidence": "",
            })
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output / "format_inventory.csv").open("w", newline="", encoding="utf-8-sig") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    summary = {
        "baseline_ref": subprocess.check_output(["git", "rev-parse", args.baseline_ref], cwd=root).decode().strip(),
        "declaration_hashes": {"AlgFormat.h": hashlib.sha256(alg_source.encode()).hexdigest(),
                               "Texture.h": hashlib.sha256(texture_source.encode()).hexdigest()},
        "enum_counts": {key: len(value) for key, value in declarations.items()},
        "ordinals": {key: dict(value) for key, value in declarations.items()},
        "baseline_native_mapping": native,
        "high_level_mapping": legacy_maps,
        "missing_native_cases": [name for name, _ in declarations["EALGFormat"] if name not in native],
        "enum_type_references": enum_refs,
        "reference_stats": {
            enum_type: {"files": len(references), "type_reference_lines": sum(len(lines) for lines in references.values()),
                        "enumerator_file_pairs": sum(len(tokens[(enum_type, name)]) for name, _ in declarations[enum_type])}
            for enum_type, references in enum_refs.items()
        },
        "distinct_reference_files": len({path for references in enum_refs.values() for path in references}),
        "rows": len(rows),
        "creation_evidence": creation_evidence or "No runtime evidence supplied; all format entries are NOT_PROBED.",
    }
    (args.output / "format_inventory_summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: summary[key] for key in ("baseline_ref", "enum_counts", "reference_stats", "distinct_reference_files", "rows")}))


if __name__ == "__main__":
    Main()
