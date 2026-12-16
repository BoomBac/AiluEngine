"""Read-only native report from the same producer as Blender Link Analyze. No Engine or baking required."""
from contextlib import ExitStack
import hashlib
import json
from pathlib import Path
import sys
import traceback
from unittest import mock

import bpy

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
from ailu_live_link import analysis, identity, material_bake, material_sync, mesh_sync, object_sync
if Path(analysis.__file__).resolve() != (ROOT / "Tools/Blender/ailu_live_link/analysis.py").resolve():
    raise RuntimeError("Report must use the checkout add-on: launch Blender with --factory-startup --disable-autoexec")


def FileHash(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def Markdown(snapshot, provenance=None):
    summary = snapshot["summary"]
    lines = ["# Blender Import Analyzer", "", "Scene: " + summary["header"]["scene_name"], "",
             "Required identities describe the current plan. Actual bakes, cache misses and elapsed bake time are unavailable.", "",
             "| Mode | Source materials | Source/prototype rows | Instances | Slot refs | Bake bindings | Unique identities | Unknown |",
             "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for mode, value in summary["modes"].items():
        lines.append("| " + mode + " | " + " | ".join(str(value[key]) for key in ("source_material_count", "object_count", "instance_count",
                     "slot_ref_count", "bake_binding_count", "unique_bake_identity_count", "unknown_binding_count")) + " |")
    lines.extend(["", "## Full material ranking", "", "| Material | Route | Identities | Slot refs | Decision codes |",
                  "| --- | --- | ---: | ---: | --- |"])
    for material in sorted(snapshot["materials"], key=lambda value: (-value["modes"]["full"]["bake_identity_count"], value["name"]))[:25]:
        value = material["modes"]["full"]
        lines.append("| " + material["name"].replace("|", "\\|") + " | " + value["route"] + " | " + str(value["bake_identity_count"]) +
                     " | " + str(value["slot_ref_count"]) + " | " + ", ".join(value["reasons"]) + " |")
    lines.extend(["", "## 原因维度", "", "各分类均按集合去重；同一 identity 可有多个原因，不能相加。", ""])
    for name, values in summary["modes"]["full"].get("reason_groups", {}).items():
        lines.extend(["### " + name, "", "| Code | Materials | Bindings | Identities |", "| --- | ---: | ---: | ---: |"])
        lines.extend("| " + value["code"] + " | " + str(value["material_count"]) + " | " + str(value["binding_count"]) + " | " +
                     str(value["identity_count"]) + " |" for value in values)
        lines.append("")
    opportunities = [value for value in summary.get("opportunities", []) if value["mode"] == "full"]
    lines.extend(["## 优化机会：单项反事实", "", "Affected 是匹配模式及已释放 atlas 依赖的源材质/当前 identity；"
                  "proven 是现有 direct transport 契约下的保守下界，不是普遍 Shader 等价证明。不同单项不可相加。", "",
                  "| Code | Classification | Materials | Affected IDs | Provable removed | Remaining known IDs |",
                  "| --- | --- | ---: | ---: | ---: | ---: |"])
    for value in opportunities:
        show = lambda key: str(value[key]) if value.get(key) is not None else "N/A"
        lines.append("| " + value["code"] + " | " + value["classification"] + " | " + show("affected_material_count") + " | " +
                     show("affected_identity_count") + " | " + show("provable_removed_identity_count") + " | " + show("remaining_bake_count") + " |")
    lines.extend(["", "单位 Mapping/显式 UV 必须匹配真正导出的 active/render UV；采样/projection、实例坐标、clamp 与未知分支均保守保留。"
                  "显式 BAKE、其他通道与其他槽触发的 atlas 会重新判断；共享 identity 只在全部引用释放后消失。", ""])
    for value in opportunities:
        if value["affected_material_count"]:
            lines.extend(["### " + value["code"], "", value["required_engine_changes"], "", value["limitations"], "",
                          "代表材质：" + "; ".join(value["representative_evidence"]), ""])
    timing = summary.get("timing", {"status": "unavailable", "reason": "no_timing_report", "batches": []})
    lines.extend(["## 实际耗时", "", "Status: " + timing["status"] + "; reason: " + timing["reason"], "",
                  "现有历史诊断缺少可验证 source/exporter/quality、mode 与 identity 关联时，不按名字猜测匹配、不均分多材质 batch。"
                  "required identities 不折算为秒数、实际 passes 或 cache misses。", ""])
    if timing["status"] == "matched":
        lines.extend(["Run: " + timing["run_id"], "", "```json", json.dumps(timing, indent=2), "```", ""])
    # A review queue uses measured workload cardinality and conservative proofs, never inferred seconds.
    priority = {"IDENTITY_MIX": 0, "EXPLICIT_UV": 1, "IDENTITY_MAPPING": 2, "CONSTANT_FOLDING": 3,
                "TEXTURE_FACTOR": 4, "UV_TRANSFORM": 5, "TEXTURE_2D": 6, "NORMAL_STRENGTH": 7, "PARTIAL_CHANNEL_BAKE": 8}
    ranked = [value for value in opportunities if value["code"] != "COMBINED_IDENTITY" and value["affected_identity_count"]]
    ranked.sort(key=lambda value: (0 if (value.get("provable_removed_identity_count") or 0) else 1,
                                  -(value.get("provable_removed_identity_count") or value["affected_identity_count"]), priority[value["code"]]))
    lines.extend(["## 下一轮建议（等待用户审核）", "", "先看已证明的消除下界，再看候选约束/工程成本；不是实际加速排名。"
                  "此次没有实现下面的转换算法，也没有改变导出策略。", ""])
    for index, value in enumerate(ranked[:5], 1):
        removed = str(value["provable_removed_identity_count"]) if value["provable_removed_identity_count"] is not None else "N/A（候选）"
        lines.extend([str(index) + ". **" + value["code"] + "**：当前覆盖 " + str(value["affected_identity_count"]) +
                      " 个 required identities；单项可证明消除下界 " + removed + "。" + value["required_engine_changes"], ""])
    lines.extend(["## Coverage / route totals", "", "```json", json.dumps({"coverage": summary["header"]["coverage"],
        "route_totals": {mode: value.get("route_counts", {}) for mode, value in summary["modes"].items()},
        "analysis_duration_ms": summary["header"]["duration_ms"]}, indent=2), "```", "",
        "完整逐材质、对象/slot、逻辑identity、节点证据和剩余阻塞见同目录 material_bake_analysis.json；Markdown只展示Top25材质。", ""])
    if provenance:
        dependencies = provenance.get("dependencies", [])
        lines.extend(["## Provenance", "", "Source: " + provenance.get("source_path", ""), "",
                      "SHA256: " + str(provenance.get("source_sha256_before")), "",
                      "Blender: " + provenance.get("blender", "") + "; dependencies: " + str(len(dependencies)) +
                      "; missing: " + str(sum(not value["exists"] for value in dependencies)), "",
                      "逐依赖/源码/报告 hash、源不变和状态恢复结论见 run.json / restoration.json。", ""])
    return "\n".join(lines)


def Capture(context):
    packets = []

    class Link:
        connected, connection_epoch = True, 1

        def send_json(self, kind, value):
            packets.append({"type": kind, "value": value})

    analysis.Analyze(context, Link(), "readonly-report")
    objects, details = [], []
    for packet in packets:
        if packet["type"] == 42:
            objects.extend(packet["value"]["objects"])
            details.extend(packet["value"].get("details", []))
    return {"summary": next(value for value in details if value["kind"] == "summary"), "objects": objects,
            **{plural: [value for value in details if value["kind"] == kind]
               for kind, plural in (("material", "materials"), ("binding", "bindings"), ("identity", "identities"))}}, packets


def Fingerprint():
    return {"data": {name: [(value.name_full, repr(dict(value.items()))) for value in getattr(bpy.data, name)]
                     for name in ("objects", "meshes", "materials", "images", "scenes", "node_groups")},
            "selection": [value.name_full for value in bpy.context.selected_objects], "mode": bpy.context.mode,
            "active": bpy.context.view_layer.objects.active.name_full if bpy.context.view_layer.objects.active else None,
            "scene": bpy.context.scene.name_full, "policy": material_bake._sync_mode,
            "payloads": repr(material_bake._payloads), "mesh_cache": repr(material_bake._meshes)}


def Guards(stack):
    def Block(*values, **options):
        raise AssertionError("Read-only analyzer attempted a production export side effect")
    for module, name in ((identity, "get_guid"), (identity, "get_session_guid"), (material_bake, "prepared_mesh"),
                         (material_bake, "_export_materials"), (material_bake, "_temporary_scene"),
                         (material_sync, "_image_path"), (material_sync, "export_material"),
                         (material_sync, "_export_scalar_texture"), (mesh_sync, "encode_mesh"), (object_sync, "full_sync")):
        stack.enter_context(mock.patch.object(module, name, Block))


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Reports require a task-specific F: artifact directory")
    output.mkdir(parents=True, exist_ok=True)
    ExportReport(output)


def ExportReport(output):
    """Receipts invalidate previous files before work and always record failure/unchanged-state evidence."""
    output = Path(output)
    source = Path(bpy.data.filepath) if bpy.data.filepath else None
    report_names = ("material_bake_analysis.json", "material_bake_analysis.md", "analysis_packets.json")
    provenance = {"status": "RUNNING", "reports_valid": False,
        "evidence": "native metadata analysis; no bake, Engine Apply or image equivalence claim",
        "blender": bpy.app.version_string, "source_path": str(source) if source else "",
        "previous_report_files": [name for name in report_names if (output / name).is_file()]}
    restoration = {"status": "RUNNING", "source_unchanged": None, "state_unchanged": None}

    def WriteJson(name, value):
        path = output / name
        pending = path.with_suffix(path.suffix + ".writing")
        pending.write_text(json.dumps(value, indent=2), encoding="utf-8")
        pending.replace(path)

    WriteJson("run.json", provenance)
    WriteJson("summary.json", {"status": "RUNNING", "reports_valid": False})
    WriteJson("restoration.json", restoration)
    before = before_hash = snapshot = caught = None
    try:
        before = Fingerprint()
        before_hash = FileHash(source) if source else None
        provenance["source_sha256_before"] = before_hash
        with ExitStack() as stack:
            Guards(stack)
            snapshot, packets = Capture(bpy.context)
        dependencies = []
        paths, patterns = set(), []
        for image in bpy.data.images:
            if not image.filepath or image.packed_file or image.source == "GENERATED":
                continue
            path = bpy.path.abspath(image.filepath, library=image.library)
            if image.source == "TILED" and ("<UDIM>" in path or "<UVTILE>" in path):
                if len(image.tiles) > 256:
                    raise ValueError("Dependency tile metadata exceeds bounded report budget")
                expanded = [path.replace("<UDIM>", str(tile.number)).replace("<UVTILE>",
                            "u" + str((tile.number - 1001) % 10 + 1) + "_v" + str((tile.number - 1001) // 10 + 1)) for tile in image.tiles]
                paths.update(Path(value) for value in expanded)
                patterns.append({"image": image.name_full, "pattern": path, "files": expanded})
            else:
                paths.add(Path(path))
        paths.update(Path(bpy.path.abspath(library.filepath)) for library in bpy.data.libraries)
        for path in sorted(paths):
            exists = path.is_file()
            dependencies.append({"path": str(path), "exists": exists, "sha256": FileHash(path) if exists else None})
        provenance["dependencies"] = dependencies
        provenance["dependency_patterns"] = patterns
        provenance["code_hashes"] = {str(path.relative_to(ROOT)): FileHash(path)
                                     for path in sorted((ROOT / "Tools/Blender/ailu_live_link").glob("*.py"))}
        # A receipt is authoritative only after every requested report has been written and hashed.
        (output / report_names[0]).write_text(json.dumps(snapshot, indent=2), encoding="utf-8")
        (output / report_names[1]).write_text(Markdown(snapshot, provenance), encoding="utf-8")
        (output / report_names[2]).write_text(json.dumps(packets, separators=(",", ":")), encoding="utf-8")
        provenance["report_hashes"] = {name: FileHash(output / name) for name in report_names}
        provenance["status"] = "PASS"
    except Exception as error:
        caught = error
        provenance.update(status="FAIL", error=repr(error), traceback=traceback.format_exc())
    finally:
        try:
            after_hash = FileHash(source) if source else None
            provenance["source_sha256_after"] = after_hash
            restoration["source_unchanged"] = before_hash == after_hash if "source_sha256_before" in provenance else None
            restoration["state_unchanged"] = before == Fingerprint() if before is not None else None
            restoration["status"] = "PASS" if restoration["source_unchanged"] is True and restoration["state_unchanged"] is True else "FAIL"
        except Exception as error:
            restoration.update(status="FAIL", error=repr(error))
        provenance["source_unchanged"] = restoration["source_unchanged"]
        if restoration["status"] != "PASS":
            provenance["status"] = "FAIL"
        provenance["reports_valid"] = provenance["status"] == "PASS"
        summary = {"status": provenance["status"], "reports_valid": provenance["reports_valid"],
                   "error": provenance.get("error", restoration.get("error"))}
        if snapshot is not None and provenance["reports_valid"]:
            summary["summary"] = snapshot["summary"]["modes"]
        WriteJson("restoration.json", restoration)
        WriteJson("run.json", provenance)
        WriteJson("summary.json", summary)
    print(json.dumps(summary))
    if caught is not None:
        raise caught.with_traceback(caught.__traceback__)
    if not provenance["reports_valid"]:
        raise RuntimeError("Report failed source/state preservation checks; see run.json and restoration.json")
    return provenance


if __name__ == "__main__":
    Main()
