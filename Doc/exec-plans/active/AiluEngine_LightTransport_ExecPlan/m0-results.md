# M0 — Baseline Results (2026-11-26)

## Disposition

**后续用户决定（2026-11-26）**：明确豁免 M0–M4 的硬件 DXR 和 GPU 图像门禁，保留未验证；编译和 CPU 数值验收仍必须通过。
M0 因而以 Passed with explicit waiver 交接 M1。下述停在 M0 的内容是豁免前调查结果，保留其真实缺口；GPU 验证没有因此变成 Pass。

**M0 未通过，停在 M0，不进入 M1。** 源码调查、Debug 构建、双语言 tiny probe 和生产配置 shader 离线编译已完成。
固定场景的 Compute/DXR 线性 HDR 图像与 guide 基线尚未建立；本机所有枚举设备的 DXR tier 都是 0，不能执行硬件 DXR 验收。
README §4.2.11 要求缺失的 DXR 验证记为 blocker，且跨阶段豁免必须由用户明确同意。本次没有豁免。

M4 仍为本轮目标及停止点，尚未交付。没有加载 M1–M7 文档、修改生产 transport 算法或提前实施后续阶段。

## Actual checkout versus plan baseline

| 项目 | 实际状态 |
|---|---|
| 分支 / SHA | `master` / `a1755bf8a63ee8af6bc62396a028971586c1a458` |
| 计划参考 | `34fc58931e60c8319943f78ff38a4d0e016ff35b`，本地直接父提交 |
| 初始 dirty files | 无 |
| GPU transport | `Engine/Res/Shaders/hlsl/ray_trace`、`D3DShader.cpp`、`D3DRayTracingShader.cpp` 相对参考提交无差异 |
| CPU Placement | 已增加 `SurfelPlacement`、`SurfelSceneGeometry`、`SurfelGI` 集成及三个 CPU smoke tests |
| Surfel 数据/UI | 已有静态重建、64B debug 点记录、4096 容量、GPU 上传及 Deferred 消费；尚无 CPU 参考积分/填充/导出 |
| CPU texture | 已有读取 helper；并非完整 GPU sampler 等价实现，且 imported backing 与 helper 读取入口不连通 |

调用链与功能说明见 [m0-shader-audit.md](m0-shader-audit.md)，CPU 数据、纹理格式、ownership、BVH 和 Placement 说明见
[m0-snapshot-audit.md](m0-snapshot-audit.md)。这两个文件是当前源码调查记录，不是后续 milestone 的实现文档。

## Environment and build/package path

- Windows x64；MSVC toolset `14.50.35717`（VS 18 BuildTools）；CMake `4.2.0`。
- 仓库 DXC：`Engine/Ext/Packages/dxc/bin/x64/dxc.exe`，`dxcompiler 1.7.2308.7 (69e54e290)` / `dxil 1.7.2308.12`。
- Debug cache：Editor/Player ON，asserts/profiler/Tracy ON，D3D debug layer OFF；OIDN GPU、FSR、Streamline OFF。
  本轮没有更改这些 feature flags，也没有把普通 Debug 结果标成 GBV/支持 DXR 结果。
- 构建目录 `F:/AiluEngine/build/debug`，输出根 `F:/AiluEngine/artifacts`。
- 实际生产 shader targets：Compute `PrimaryRay` 为 `cs_6_1`，DXR 为 `lib_6_3`；独立 inline-query 路径需要 `cs_6_5`。
  MNEE / POWER_LIGHT_SAMPLING / OIDN_GUIDES 三个二进制开关各产生 8 个主积分器变体。
- `Engine/CMakeLists.txt` 扫描 C++ 文件；shader 由 DXC runtime/cook 处理，不因 C++ 构建成功而自动证明 shader 正确。
- tiny probe 使用 `Build::CookPackageShaders` → `D3DComputeShader`/DXC → artifact serialization/rekey → package metadata/payload →
  strict package cache load，验证实际包内 DXIL 与 root signature，未创建该 kernel 的 GPU PSO 或 dispatch。
  部署到包后依赖已编译 artifact，不要求最终用户目录含源 include。

### Device query

实际 DXGI/D3D12 查询结果保存于 `probe/gpu-capabilities.json`，没有依赖旧机器记录。

| 设备 | 驱动 | 支持 SM（查询上限 6.6） | DXR tier |
|---|---|---|---|
| NVIDIA GeForce GTX 1050 | `31.0.15.5161` | 6.5 | 0 |
| Intel UHD Graphics 630 | `30.0.100.9805` | 6.5 | 0 |
| Microsoft Basic Render Driver（software） | `10.0.19041.5794` | 6.2 | 0 |

原始枚举还返回重复的 NVIDIA 项，原始 JSON 保留这些记录。所有记录均无 DXR；软件设备不作为硬件 DXR 替代验收。

## Contract and dependency decisions

以下是 M0 的边界决策，**并不代表 CPU scene/integrator 已实现**：

1. CPU snapshot 在 Scene owner thread / 既有同步点显式提取。复制同一版本的世界空间静态三角形、材质参数、光源与 ID 映射；
   BVH/result 拥有数据。工作期不持有 ECS、Mesh、Material、proxy cache 的可变裸指针。
2. 保留 Placement 的点顺序、position、normal、radius、surface ID、数量和 checksum。`SurfelDebugData` 不携带完整 Placement ID，
   后续填充必须消费 `_static_surfels` 的稳定映射；不修改生成算法或重建核。
3. 当前 GPU 深度上限包含 terminal miss/light/emission；`max_depth=1` 不能充当 pure indirect。
   本任务单次间接定义仍是接收点之后恰好一次其他表面散射，不包含接收点的直接照明。
4. CPU ray/hit 契约需要明确 normalized world direction、有限的 `[t_min,t_max)`、mask、hit kind、primitive/triangle/material ID、
   barycentrics、front face；两面几何命中与材质面策略分层。几何法线来自世界顶点绕序，负缩放会翻转绕序；
   shading normal 恢复后朝向 incident side，ray offset 使用几何法线。M2 必须用独立 oracle 验证这些选择。
5. Light selection PMF 与 light conditional solid-angle PDF 相乘；面积光需用距离平方/发光面余弦转换。输出为未 tone map 的线性 HDR，
   irradiance 不提前乘接收面的 albedo/π。不能用任意 scene-linear 值声称绝对 SI 校准。
6. 初始 CPU profile 限静态、不透明、无纹理依赖的明确基础场景。transmission/alpha/null、不可读取纹理、缺失材质参数、
   未支持的光源/环境功能必须诊断；不能静默白纹理、黑环境或 Lambert 替换。具体扩展留在对应 milestone。
7. 后续共享算法候选位置：`Engine/Res/Shaders/hlsl/light_transport/`；CPU adapter/API 位于 `Engine/{Inc,Src}/Render/LightTransport/`。
   CPU target 通过局部 include path 编译同一 shared 文件，不扩大全局 ShaderInterop 依赖。
   实际生产路径仍需 M1 用真实 engine/cook 样例验证；当前成功探针位于 `Test/LightTransportProbe/`，不能冒称该生产目录已验证。
8. 数值 harness 复用独立 CMake executable、DXC compute kernel、现有 DX12 buffer/readback 方式；M0 tiny probe 只证明双语言编译和 package load，
   没有比较 GPU 执行后的数值。CPU BVH 不依赖 RHI；GPU 数值测试可独立初始化 D3D12。

## Regression baseline gaps and frozen comparison policy

| 项目 | 状态 / 原因 |
|---|---|
| Compute 主积分器 8 variants 的 DXIL 编译 | Pass |
| DXR library 8 variants 的 DXIL 编译 | Pass；不证明 TraceRay/AS/PSO 可运行 |
| tiny C++ / HLSL / engine package include | Pass |
| 固定 camera/scene/seed/SPP/depth/exposure 的 Compute HDR/guide 图像 | Not Run；独立可复现图像 harness 尚未完成 |
| 同等固定输入的硬件 DXR HDR/guide 图像 | Not Run / Blocked；无支持 DXR 设备 |
| Car/Glass/ShadingNormal 图像回归 | Not Run；脚本依赖外部 Blender/特定 live scene，且当前没有运行中的 Editor |
| PathTracingDenoiserSmoke / RayTraceGIPsoCacheGpuAcceptance | Not Run；前者不证明 radiance，后者只测 PSO 而非图像；本次没有把它们算通过 |
| constant sky / diffuse color bleed reference | Not Run；未创建生产场景或改写用户项目 |
| inline DXR、RTXDI/DDGI 用户回归 | source audit only；未用主积分器 16 variants 代替这些用户的实际运行验收 |

现有 `render.path_tracer_settings` 可选择后端/累积/输出尺寸/部分特性，但没有固定 seed、SPP 或 depth 控制。
源代码 RNG 使用 pixel + frame index，`kMaxPathDepth` 为 `3u`（`path_tracer_common.hlsli:12`），已有 Car/Glass 脚本依赖等待时长而非固定样本完成点。
Compute `PrimaryRay` 每像素每次 dispatch 追踪一个 jittered camera path；DXR raygeneration 同样一个 path，但使用 pixel center、没有相同 jitter。
`PER_FRAME_SAMPLES=4` 属于其他 direct-light sampling 路径，不能写成主路径 4 SPP；`rt_common.hlsli` 的 `kMaxDepth=9` 也不是主路径深度。
因此直接重复运行这些脚本不足以满足 M0 的固定输入要求；也不能用 PNG/FinalBlit 当作线性辐射基线。

在任何算法迁移前固定以下比较规则；如需调整必须先记录原因和用户决定，不能依据迁移后的结果放宽：

- RNG integer 测试逐项完全相等；确定性数学 CPU/GPU 批量输出满足 `abs_error <= 2e-5 + 2e-4 * abs(reference)`，全部输出有限。
- 同设备/编译配置/固定种子相同样本路径的 HDR 回归：全图 RGB NRMSE ≤ 0.5%，P99 的
  `abs(delta)/(0.01+abs(reference))` ≤ 2%；以 `max(RMS(reference),0.01)` 归一，guide 单独比较。
- 跨后端若路径因舍入分叉，用至少 8 个独立固定 seed 批次做 ROI 均值比较，差异 ≤ 三倍合并标准误差 + 1% reference 均值尺度；
  解析场景仍需独立解析值。未固定场景/原始数据前，不对该统计规则宣称 Pass。
- 目标图像参数待补齐：两种基础场景、camera、geometry/material/light 数值、sky、seed、精确 SPP、depth、固定 exposure/pre-exposure、
  MNEE/PMF/environment/guides flags，以及无 tone map 的 HDR/guide 文件哈希。当前这些字段没有被伪造填入。

## Executed commands and evidence

本轮证据根：`F:/AiluEngine/TestArtifacts/LightTransport_M0_20261126/`。

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target LightTransportCompileProbe
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/LightTransportCompileProbe.exe `
  F:/AiluEngine/TestArtifacts/LightTransport_M0_20261126/probe
./Test/LightTransportShaderBaseline.ps1 `
  -OutputDirectory F:/AiluEngine/TestArtifacts/LightTransport_M0_20261126/runtime-shader-variants
# 各 executable 从证据目录执行，避免向 checkout 写日志：
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/SurfelPlacementSmoke.exe
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/SurfelRejectionSmoke.exe
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/SurfelSceneGeometrySmoke.exe
git diff --check
```

| 证据 | 实际结果 |
|---|---|
| `validation.json` | 汇总真实结果：M0 NotPassed，后续阶段未开始，图像/数值执行/视觉验收未通过 |
| `build-debug.log` | Pass；Engine/Editor/Player 与默认 targets 编译链接成功 |
| `build-probe-final.log` | Pass；修正探针 JSON 输出后的局部重编译 |
| `probe.log`、`probe/Data/` | Pass；C++ ALMath 单份函数、真实 cs_6_1 cook/serialize/package load，DXIL/root signature 非空 |
| `probe/gpu-capabilities.json` | 查询成功；全部 DXR tier 0 |
| `runtime-shader-variants/shader-baseline.json` | 16/16 exit 0；含精确 DXC 参数、关键词、DXIL SHA256 和 ray_trace 源码哈希 |
| `runtime-shader-variants/*.log` | 保留既有 `path_tracer_manifold.hlsli:659` 逻辑运算括号 warning；没有顺手修改 |
| `surfel-tests.json`、三个 `Surfel*Smoke.log` | 3/3 Pass；Placement、rejection、scene geometry/orientation/filter/order |
| `compute-base.*`、`dxr-base.*`、`shader-variants/` | 初步 SM 6.6 / release 编译实验，非生产运行配置；与正式 runtime baseline 分目录保留 |

上述 shader 是离线编译，没有 GPU dispatch、HDR capture transport、图像分析或实际视觉验收结果。

## Architecture changes and Editor status

本轮只增加独立测试探针、shader 编译脚本和 M0 文档；没有新增 runtime subsystem、全局状态、CPU RHI、shader ABI 或资产字段。
无需将未实现的计划写成 `Doc/architecture` 的现状。现有 Editor 仍只有 CPU Static/Rebuild Surfels；**没有 M4 CPU Reference Fill/Export 操作入口**。
M4 操作指南与架构变更说明应在 M4 实际实现、验收后提交，本次不能用预期操作说明代替可运行结果。

## Resume

继续前只读 README、progress 和 m0-baseline；必要时引用本记录与两个 M0 audit。不要读取/实施 M1 以绕过门禁。
补充可复现 Compute 图像 harness 与基础/高级场景；在支持 DXR 的设备执行对应固定输入基线，或先取得明确且记录范围的阶段豁免。
M0 所有未豁免条目验收后才读取 M1。后续仍以 M4 验收通过后停止、等待人工验证为上限，不自动进入 M5。
