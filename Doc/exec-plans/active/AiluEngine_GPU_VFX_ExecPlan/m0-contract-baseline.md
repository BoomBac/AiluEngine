# M0 — Contract & Baseline

> 状态：Pending。进入条件：无。退出条件：本页 Gate 全部通过后再进入 [M1](m1-minimal-gpu-emitter.md)。

## Objective

在不默认启用 GPU VFX 模拟路径的前提下，固定后续所有阶段共享的底层能力查询、ABI 布局、序列化字段契约、验证拒绝矩阵和 CPU/Graph 基线。

## Relevant Files

- `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan/m5-future-gpu-integration.md`
- `Engine/Inc/RHI/Types/DeviceCaps.h`
- `Engine/Src/RHI/DX12/D3DDeviceCaps.cpp`
- `Engine/Src/Render/Foliage/FoliageRenderer.cpp`（参考 indirect UAV 与 `UavBarrier` 写法）
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`（复核状态映射与跨 graph state tracking）
- `Engine/Inc/Vfx/VfxTypes.h` / `Engine/Src/Vfx/VfxCodec.cpp`
- `Test/CheckRhiPublicHeaders.py`
- 新增建议：`Test/VfxGpuAbiSmoke.cpp`

## Deliverables

1. **复核既有约束与基线**：
   - 复查 VFX M5 future note、DX12 Foliage indirect、RDG barrier/lifetime、shader artifact（`kUseArtifact` 与 DXC cold/warm 路径）。
   - 记录当前 CPU VFX 固定粒子档 smoke 基准及 actual RenderGraph baseline（产物写入 `F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m0\`）。
2. **补齐 `RHI::DeviceCaps` Shader Model 查询字段**：
   - 在 `Engine/Inc/RHI/Types/DeviceCaps.h` 增加无 Windows/DX12 泄漏的 SM 能力字段（默认不宣称支持）。
   - 在 `Engine/Src/RHI/DX12/D3DDeviceCaps.cpp` 中通过 `CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, ...)` 填充，参照 line 25 的 `E_INVALIDARG` 旧运行时容错约定。
   - 运行 `python Test/CheckRhiPublicHeaders.py` 确认公共头隔离通过。
3. **固定可选 `bounds` 字段与坐标系契约**：
   - 确认 `VfxEmitterDesc` 可选 `bounds`（`bounds_min` / `bounds_max`，保持 `schema_version: 1`；CPU 缺省不变，编码未设置时省略以保持旧 CPU JSON roundtrip）。
   - 确定 `kLocal`（转世界变换 8 角点或 Arvo）与 `kWorld`（推荐 `emitter-origin-relative` + 移动发射器按位移扩张）语义。
4. **明确 M1 Capability / Validation 拒绝矩阵**：
   - `EVfxBackend` 是 per-emitter 的；M1 在 `ValidateVfxEffect` 与 runtime 显式拒绝并输出结构化路径诊断（不静默忽略）：
     - 含 GPU emitter 的 Effect 暂不支持与 CPU emitter 混用；
     - GPU emitter 上的 `sort != kNone`、`parameter_bindings`、`trails`、`events`（source 或 target）、`prewarm`、`preview seek`；
     - GPU emitter 缺少有效 `bounds`、非 `point/box` shape、非 `world` space、非 `billboard` renderer、非恒定 curve/gradient。
5. **ABI 静态/小测试**：
   - 新增 `Test/VfxGpuAbiSmoke.cpp`（沿用现有注册范式），`static_assert` 校验 C++/HLSL 共享结构（`GpuParticleState` 80B、`DrawIndexedArgs` 20B、16B 对齐）及 `DeviceCaps` 默认/填充契约。

## Gate

- 现有 CPU VFX smoke 基准（`VfxCodecSmoke`、`VfxSimulationSmoke`、`VfxRenderDataSmoke`、`VfxRenderSmoke`、`VfxRuntimeAutomationSmoke`、`VfxEditorLifecycleSmoke`）通过且记录基线。
- `RHI::DeviceCaps` SM 字段与 `python Test/CheckRhiPublicHeaders.py` 通过。
- `VfxGpuAbiSmoke` 通过（size/offset/alignment 全部匹配）。
- Backend module matrix、M1 拒绝矩阵、`bounds` 坐标系契约已书面锁定。
- GPU path 默认未启用，无现有资产/渲染回归。
