# M1 — Minimal Closed-Loop GPU Emitter

> 状态：Pending。前置：[M0](m0-contract-baseline.md) Gate 通过。  
> 核心目标：打通“合法 GPU 资产 → Scene 一次调度 → 显存粒子池 → 显式计数与压实 → `DrawIndexedIndirect` 绘制 → 双视口/独立 Preview”最小闭环。

## Supported M1 Feature Scope

- 仅开放：`point` / `box` shape、`world` space、`billboard` renderer、`kNone` sort、`additive` / `premul` blend、constant color/size、rate/burst + gravity/acceleration/drag/angular、play/pause/stop-emitting(drain)/stop-and-clear/restart、必填有效 `bounds`。
- 其余组合（含 CPU/GPU 混用 Effect、`sort != kNone`、`parameter_bindings`、`trails`、`events`、`prewarm`、`preview seek`）由 `ValidateVfxEffect` 与 runtime 显式拒绝（见 [M0](m0-contract-baseline.md) 矩阵）。

## Suggested File Changes

以下为建议新增/修改路径（新增路径不代表现已存在）：

- **纯 CPU 契约（设备无关）**：`Engine/Inc/Vfx/` 下仅放 `VfxGpuTickPlan`、epoch/generation、capability 矩阵；不引入 `GraphicsContext`、`GPUBuffer`、`RenderGraph` 或 `Editor`。
- **Schema / Authoring / Editor**：
  - `Engine/Inc/Vfx/VfxTypes.h`：新增可选 `bounds`（默认未设置）。
  - `Engine/Src/Vfx/VfxCodec.cpp`：解码（562–573）、typed validate（776–777）、encoder（1206，真实写 `"gpu"`、省略未设置 `bounds`）、schema（1386+ / 1399–1401 / 1573–1580）四处同步开放。
  - `Editor/Src/Assets/VfxAuthoring.cpp`、`Editor/Src/Editors/VfxAssetEditor.cpp`（含 line 1438 字段列表，增加 backend 下拉与 `bounds` 控件）、`AutomationVfxService.cpp`。
  - `Test/VfxCodecSmoke.cpp`：验证旧 CPU JSON roundtrip 不变及新 GPU/bounds 校验。
- **Scene Scheduling**：
  - `Engine/Src/Vfx/VfxSystem.cpp`：scheduling + 独立 `_initial_boundary_pending` 标志（仅转入 `kPlaying` 时置位，实际入队初始 GPU tick 后清零，避免 `VfxPreview` 8 处 `PrepareForRender(0)` 漏发/双发 `zero_burst`）。
- **GPU Runtime & Render Packet（`Engine/{Inc,Src}/Render/Vfx/`）**：
  - `Engine/Inc/Render/Vfx/VfxGpuRuntime.h`、`Engine/Src/Render/Vfx/VfxGpuRuntime.cpp`（由 `Renderer` 或 `RenderPipeline` 托管，按 `(scene_id, entity_id, emitter_id, epoch)` 建池；提供显式 `ReleaseSceneGpuVfx(scene_id)`）。
  - `Engine/Inc/Render/Vfx/VfxGpuRenderData.h`（独立 GPU packet，不伪造 CPU samples）。
  - `Engine/Src/Render/RenderPipeline.cpp`：在 **`UIRenderer::Prepare()`（line 319）之后、`capture_jobs`（line 378）之前** 收集去重的 `ActiveScene()` ∪ 有效 `capture_jobs._scene_owner`，录制 scene pre-view compute graph。
  - `Engine/Src/Render/Vfx/VfxRenderPass.cpp`：保留 CPU 路径；新增 GPU 分支（lazy 加载 `vfx_gpu_particle.alasset`、独立预算不复用 CPU `kMaxViewParticles=1'000'000u`、后端感知 `HasVfxMaterialContract` 与 `BoundBuffers()` 白名单、共享 6-index quad `IndexBuffer`）。
- **Shaders（隔离 CPU Artifacts）**：
  - `Engine/Res/Shaders/hlsl/Compute/vfx_gpu_interop.hlsli`（独立于全局 `ShaderInterop.h`）。
  - `Engine/Res/Shaders/hlsl/Compute/vfx_gpu_sim.hlsl` + `.alasset`。
  - `Engine/Res/Shaders/hlsl/vfx_gpu_particle.hlsl` + `.alasset`（专用 pass 名 `vfx_gpu_alpha` / `vfx_gpu_additive` / `vfx_gpu_premul`，**不修改 `vfx_particle.hlsl`**）。
- **Tests**：新增 `Test/VfxGpuSimulationSmoke.cpp`、`Test/VfxGpuRenderSmoke.cpp`、`Test/VfxGpuDualViewSmoke.cpp`（或沿用现有注册范式）。

## GPU Particle Pool & ABI

推荐 **稳定 slot ID + AoS state + 独立紧凑索引**（不是 dense AoS ping-pong）。

```cpp
// C++/HLSL 一致，16-byte groups；static_assert + shader reflection 检查
struct GpuParticleState {
    float4 position_age;        // xyz m (local or emitter world anchor-relative), w seconds
    float4 velocity_lifetime;   // xyz m/s, w seconds
    float4 birthSize_rotation;  // size.xy metres, z rotation rad, w angular speed rad/s
    float4 birthColor;          // linear HDR rgba
    uint4  identity;            // serial.lo, serial.hi, seed/flags(reserved), state flags
}; // 80B

struct DrawIndexedArgs {
    uint indexCount, instanceCount, startIndex;
    int  baseVertex;
    uint startInstance;
}; // 20B
```

| GPU 资源 | 格式/容量 | 每粒子成本 |
|---|---|---:|
| State | `RWStructuredBuffer` 80B×N | 80B |
| AliveA/B | `uint[N]` 两份，交换输入/输出 | 8B |
| Free stack | `uint[N]` | 4B |
| Per-view Visible indices | `uint[N]`（独立 view） | 4B/view |
| Counter / args / diagnostics / emitter desc | 每 emitter/view 固定，独立 `uint` counters；1 draw command 20B | 小量固定 |

- 逻辑显存：65536 slot 单视口 6 MiB / 双视口 6.25 MiB；262144 slot 单视口 24 MiB / 双视口 25 MiB（不含对齐、heap、常量与帧版本）。空 Scene/禁用不分配池；硬限制沿用 65536/emitter、262144/effect 与 scene 全局 reserve cap。
- **参数上传**：`ComputeShader::kCBufferSize` 硬限制 `1024u`（`Shader.h:413`），CB 只放标量/头信息，burst 列表必须走 structured buffer；同 pass 内循环 0–8 tick 时 `CaptureDispatchState` + `AllocFrameUpload`（`CommandBuffer.cpp:1318`, `Shader.cpp:2096`）已为每次 dispatch 分配独立 upload 切片。
- **Args buffer**：使用 `GPUBuffer::CreateSync(const BufferCreateDesc &, ...)`（`Buffer.cpp:356–372`，`EBufferUsage::kIndirect | kStorage`，`_create_counter=false`，structured `element_size=4` 即 5 `uint`/command），避免 `Buffer.cpp:85` 隐式分配多余 counter buffer。
- **DrawIndexedIndirect**：共享 6-index quad `IndexBuffer`（4 vertices/6 indices 匹配原 billboard winding），no count buffer、`max_command_count=1`、`startInstance=0`；DX12 Debug Layer 下验证 `vb == nullptr`（`is_produced`）+ `ib != nullptr`（`is_indexed_draw`）无警告。
- **时间与随机**：CPU 用 `f64` planner 计算 spawn crossing 参数，GPU age 用 FP32 + 固定步整数/lifetime clamp。随机性仅由 `(EffectSeed, emitterGUID hash, spawn serial, sample dim)` 决定；若 GPU 用 `32×2` hash，确定性误差门（≤1cm）仅适用于无随机差异的 fixture 或统一 `32×2` 的 CPU 参考。

## Explicit Counters, Passes & Barrier Rules

Counters：`aliveInCount`, `aliveOutCount`, `freeCount`, `spawnRequested`, `spawnAccepted`, `died`, `dropped`, `invalid`。禁止依赖隐式 `AppendBuffer`。

- **Reset**（仅 generation 改变）：`Free[i]=i`, `freeCount=N`, alive counts=0, args `instanceCount=0`, diagnostics=0, `spawn_serial=(0,0)`。普通 tick 仅清 `aliveOutCount`/每 tick counters/本次 args，**禁止每帧重置 `freeCount=N`**。

场景级 pre-view compute passes（**`RenderGraph.cpp:1343,1364` 不自动插 UAV barrier，必须在 pass 内显式调用 `cmd->UavBarrier()`；多 emitter 按阶段批量 barrier**）：

| Pass | Read | Write | 说明 |
|---|---|---|---|
| `VFX/GpuInit` or tick reset | tick plan | owner buffers（必要部分）、counts/Free/args | 零 tick 可跳更新 |
| `VFX/GpuUpdate` | AliveIn、count、state、constants | state UAV、AliveOut、free/count UAV | `ceil(N/128)` groups，检查 `i<aliveInCount`；阶段末 1 次 `UavBarrier` |
| `VFX/GpuSpawnReserve`（`PrepareSpawn`） | counts、birth desc | reserve metadata/counts、`uint2 spawn_serial` | 1 线程/emitter；先按 `max_spawn_per_emitter_step=4096` 截断，再算 `accepted=min(...)`；软件 32-bit 进位仅对 `accepted` 分配 serial；保持 rate 在前、burst 按数组顺序在后；阶段末 1 次 `UavBarrier` |
| `VFX/GpuSpawn` | reserve、free、birth desc | state、spawn survive flags/temp | 按出生 crossing 剩余 dt 更新；阶段末 1 次 `UavBarrier` |
| `VFX/GpuSpawnCompact/Finalize` | spawn survive flags、temp | AliveOut、free/counters | 仅存活追加 `AliveOut`（无洞）；当步死亡立即归还 `Free` 并计 `died`；swap A/B 与 count finalize |
| `VFX/GpuPublish` | final handles | explicit output version/retained wrappers | 供后续 view graph 重新 import 并转 SRV |

View 级 passes：

| Pass | Read | Write |
|---|---|---|
| `VFX/ViewCull` | scene final state+alive/counts、camera/frustum | 当前 view visible index/count/args UAV（转 `INDIRECT_ARGUMENT`） |
| `VFX/Draw` | state/visible SRV、args `IndirectArgument`、scene depth RO、material、pre-exposure | HDR color RT（order 485，depth 不写） |

## Verification & Performance Targets

- **核心不变量**：alive 唯一、free 唯一、集合不交、count 和为 N、所有 index < N、计数不负/越界；零粒子 `instanceCount=0`；无 OOB 或未初始化读。
- **场景与边界用例**：capacity 16 / 256 / 65536；spawn 0/1/满池/超额 + **10000 burst**（CPU `_max_spawn_per_emitter_step = 4096`，预期 emit 4096、drop 5904，GPU `PrepareSpawn` 必须一致）；死亡全池、重用、短 lifetime < 1 step（验证 `SpawnCompact` 无洞且立即归还 `Free`）、切 seed、pause/play/stop/reset/restart、loop burst、`PrepareForRender(0)` 多次刷新不漏发/双发 `zero_burst`、旧 generation 丢弃、非有限输入、no view / 2-view / 独立 Preview、resize、scene 销毁 `ReleaseSceneGpuVfx`。
- **Dispatch 就绪性警告**：必须检查实际 dispatch 计数 / frame capture，**不能只断言 `RenderGraph::Execute() == true`**（`D3DContext.cpp:3306–3313` 在 `!_bindings._is_ready` 时仅打 WARNING 并跳过）。
- **数值误差门**（无碰撞简单运动、无随机 hash 差异的确定性 fixture 或统一 `32×2` hash）：10s 平移误差 ≤ 1cm、velocity ≤ 1mm/s（或按尺度明确浮点容差），birth/death/accept/drop 精确一致。
- **CPU/GPU 初始性能观察门槛（待实测，非承诺）**：
  - 硬件分别独立记录：CY017669 GTX1050（960×540）、BoomBac RTX5070（1280×720），预热后 ≥ 300 frame median/P95，记录 DXC 版本/参数、clocks、驱动、shader hash。
  - 首轮参考：GTX1050 16K simple compute ≤ 0.5ms、低 overdraw 透明 draw ≤ 0.7ms、总增量约 ≤ 1.2ms（计算与像素绘制分列预算）；64K/256K 作扩展曲线。
  - CPU 热路径不随 N 线性增长；无 GPU emitter 场景零新增 dispatch 与常驻池；区分逻辑显存与 committed/resident。

## Gate

- 合法 GPU asset 实际完成模拟与绘制，上述所有场景/不变量/DX12 Validation Layer 通过。
- 诊断区分“已提交 indirect command 数”与“异步 readback 实际存活/可见数”；无 GPU emitter 场景零编译/零常驻开销。
- CPU 现有 smoke 与 `vfx_particle.hlsl` artifact/hash 零变化。
