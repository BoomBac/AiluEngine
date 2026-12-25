"""Check that all VFX compute entry files expose the same ABI to legacy source reflection."""

from pathlib import Path
import re

root = Path(__file__).resolve().parents[1] / "Engine/Res/Shaders/hlsl/Compute"
names = ["vfx_gpu_sim", "vfx_gpu_sim_tg64", "vfx_gpu_sim_tg256", "vfx_gpu_sim_sparse"]
expected = [128, 64, 256, 128]
abi = None
kernels = None
for name, width in zip(names, expected):
    entry = (root / f"{name}.hlsl").read_text(encoding="utf-8")
    declarations = entry[entry.index('#include "cs_common.hlsli"'):entry.index('#include "vfx_gpu_sim_body.hlsli"')]
    entries = tuple(re.findall(r"^#pragma kernel (\w+)$", entry, re.M))
    assert len(entries) == 15 and len(set(entries)) == 15, name
    assert re.findall(r"^#define VFX_GPU_THREADGROUP_WIDTH (\d+)$", entry, re.M) == [str(width)], name
    assert bool(re.search(r"^#define VFX_GPU_SPARSE 1$", entry, re.M)) == (name.endswith("_sparse")), name
    assert "uint4 _VfxTickInfo;" in declarations and "uint4 _VfxSeedShape;" in declarations, name
    if abi is None:
        abi, kernels = declarations, entries
    assert abi == declarations, f"{name}: reflected declarations differ"
    assert kernels == entries, f"{name}: entry points differ"

body = (root / "vfx_gpu_sim_body.hlsli").read_text(encoding="utf-8")
assert "void GpuUpdateInternal" in body and "void GpuFinalize(" in body
print("VFX compute entry ABI PASS: four top-level declarations, 15 shared kernels, 128/64/256/sparse128")
