"""Compare read-only source inventory to recorded main meshes and wire bindings to actual Engine state."""
import argparse
import json
from pathlib import Path

from validate_material_bindings import ReadPackets


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inventory", type=Path, required=True)
    parser.add_argument("--packets", type=Path, required=True)
    parser.add_argument("--snapshot", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reference = json.loads(args.inventory.read_text(encoding="utf-8"))
    wire = ReadPackets(args.packets)
    snapshot = json.loads(args.snapshot.read_text(encoding="utf-8")) if args.snapshot else None
    actual = {item["entity_guid"]: item for item in snapshot["inspections"]} if snapshot else {}
    source_by_name = {item["name"]: item for item in reference["objects"] if item.get("triangles", 0) > 0}
    represented = set()
    checks, failures = [], []

    def Check(subject, field, expected, value):
        record = {"subject": subject, "field": field, "expected": expected, "actual": value}
        (checks if expected == value else failures).append(record)

    for guid, obj in wire["objects"].items():
        mesh = wire["meshes"].get(obj.get("prototype_guid", guid))
        if mesh is None:
            continue
        subject = obj.get("name", guid)
        source = source_by_name.get(subject)
        slots = obj.get("material_guids", [])
        if source:
            represented.add(subject)
            Check(subject, "source.triangles", source["triangles"], mesh["triangles"])
            Check(subject, "source.loop_vertices", source["loops"], mesh["loop_vertices"])
            Check(subject, "source.slot_triangles", source["triangle_material_counts"], mesh["slot_triangles"])
            Check(subject, "source.material_table_size", len(source["material_slots"]), len(slots))
            for index, name in enumerate(source["material_slots"]):
                material_guid = slots[index] if index < len(slots) else None
                if name is None:
                    Check(subject, f"source.material[{index}].empty", "", material_guid)
                elif index in mesh["used_slots"]:
                    material = wire["materials"].get(material_guid, {})
                    Check(subject, f"source.material[{index}].name", name, material.get("name", "").split("@", 1)[0])
        if snapshot is not None:
            engine = actual.get(guid, {}).get("mesh_data", {})
            Check(subject, "engine.mesh_present", True, bool(engine))
            Check(subject, "engine.triangles", mesh["triangles"], engine.get("triangle_count"))
            bindings = engine.get("material_slots", [])
            Check(subject, "engine.submesh_material_count", len(mesh["used_slots"]), len(bindings))
            for ordinal, source_index in enumerate(mesh["used_slots"]):
                expected_guid = slots[source_index] if source_index < len(slots) else ""
                # Empty source slots retain existing fallback semantics; assert only explicitly published bindings.
                if expected_guid:
                    binding = bindings[ordinal] if ordinal < len(bindings) else {}
                    Check(subject, f"engine.material[{ordinal}].source_guid", expected_guid, binding.get("source_guid"))
                    Check(subject, f"engine.material[{ordinal}].unexpected_fallback", False, binding.get("is_fallback"))
    unrepresented = sorted(source_by_name.keys() - represented)
    result = {"schema_version": 1, "status": "FAIL" if failures else "INCONCLUSIVE" if unrepresented else "PASS",
              "evidence": "independent bpy main-mesh shape/material-name comparison; recorded wire to Engine mesh/binding comparison",
              "inventory": str(args.inventory), "packets": str(args.packets), "snapshot": str(args.snapshot) if args.snapshot else None,
              "represented_main_meshes": len(represented), "unrepresented_source_meshes": unrepresented,
              "check_count": len(checks), "failure_count": len(failures), "checks": checks, "failures": failures,
              "limitations": ["Source GUIDs generated in the disposable Blender session are mapped by exact unique source object names.",
                              "Evaluated instances/static merges get wire-to-Engine checks; their source transform/UV oracle is separate.",
                              "These checks do not establish shader/pixel parity, GPU completion or visual acceptance."]}
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "assertions.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps({key: result[key] for key in ("status", "check_count", "failure_count", "represented_main_meshes")}), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(Main())
