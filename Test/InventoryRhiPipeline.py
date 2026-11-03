"""Export M11 source inventory. The CSV is evidence of source locations, not runtime validation."""

import argparse
import csv
import re
from pathlib import Path


def CollectRows(root):
    state_names = "VertexBufferLayout|VertexBufferLayoutDesc|RasterizerState|DepthStencilState|BlendState|RenderTargetState"
    constructor = re.compile(rf"\b({state_names})\s*(?:\(|\{{|\s+\w+\s*(?:\(|\{{|;))")
    tag = re.compile(r"^\s*//\s*(name|vert|pixel|geometry|Cull|Topology|Blend|Conservative|Queue|Fill|ZTest|ZWrite|Stencil|ColorMask)\s*:(.*)$", re.I)
    rows = []
    for source_root in ("Engine/Inc", "Engine/Src", "Editor/Inc", "Editor/Src", "Player", "Test"):
        for path in sorted((root / source_root).rglob("*")):
            if path.suffix not in (".h", ".hpp", ".cpp") or "generated" in path.parts or path.name.endswith(".gen.cpp"):
                continue
            for line_number, line in enumerate(path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1):
                match = constructor.search(line)
                if match:
                    rows.append(("state_construction_or_declaration", path.relative_to(root).as_posix(), line_number, "", match[1], line.strip()))
    for path in sorted((root / "Engine/Res/Shaders").rglob("*.hlsl")):
        pass_index = -1
        pass_name = ""
        for line_number, line in enumerate(path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1):
            if re.match(r"^\s*//\s*pass begin", line, re.I):
                pass_index += 1
                pass_name = ""
            match = tag.match(line)
            if match:
                if match[1].lower() == "name":
                    pass_name = match[2].strip()
                rows.append(("shader_pass_tag", path.relative_to(root).as_posix(), line_number,
                             f"{pass_index}:{pass_name}", match[1], match[2].strip()))
    defaults = (
        ("RasterizerState", "Back/Solid/CW=true/Conservative=false; native legacy ignores CW override"),
        ("DepthStencilState", "write=true; GreaterEqual with _REVERSED_Z else LessEqual; stencil=false; masks=255"),
        ("BlendState", "disabled; SrcAlpha/InvSrcAlpha color; One/Zero alpha; Add/Add; RGBA"),
        ("RenderTargetState", "one R16G16B16A16_FLOAT HDR color; D32_FLOAT_S8X24_UINT depth"),
        ("Multisample", "sample count=1; quality=0; mask=UINT_MAX; alpha-to-coverage=false"),
        ("InputLayout", "reflection semantic stream; all per-vertex; no native instance step"),
        ("RuntimePsoKey", "snapshot runtime id/pass/variant/topology plus full state equality; no pointer persistent key"),
        ("PersistentPsoKey", "effective native fields plus stage/root/layout content; canonical bytes collision verified"),
    )
    for symbol, value in defaults:
        rows.append(("audited_baseline_default", "Engine/Src/Render/PipelineState.cpp", "", "", symbol, value))
    return rows


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    rows = CollectRows(args.root.resolve())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", newline="", encoding="utf-8-sig") as output:
        writer = csv.writer(output)
        writer.writerow(("kind", "source", "line", "pass", "symbol", "value"))
        writer.writerows(rows)
    print(f"Wrote {len(rows)} source inventory rows to {args.output}")


if __name__ == "__main__":
    Main()
