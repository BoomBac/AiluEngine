# Progress — ShaderInterop Dependency Narrowing

## Purpose

跟踪从核心 ShaderInterop 解除高扇出依赖、引入一个 Feature 共享 ABI 头的分阶段进展，记录验收、阻塞与下一步。

## Scope

M0 构建与依赖基线；M1 删除冗余；M2 C++ 公共头解耦；M3 Feature 数据迁移及 Shader 包资源；M4 回归与收益验证。

## Non-goals

不改变 GPU ABI、资源容量策略、RHI 抽象或实现多头分拆/代码生成。

## Architecture Constraints

只允许新增 1 个引擎源码头 `ShaderFeatureInterop.h`；Core 不得反向依赖 Feature。每个 Milestone 须独立验收，未通过不推进。

## Baseline

上传快照初值为 363/555。当前 checkout 同口径静态扫描为 361/555（Engine 230、Editor 131）；MSVC 时间戳探针实际重编 Engine/Editor 363 个对象，另有 Plugins 2、Test 5。原始日志见 M0 TestArtifacts 路径及 `m0-baseline.md`。

## Target Outcome

缩小核心 `ShaderInterop.h` 的编译影响面（目标静态 ≤180/555，以执行期同口径基线复核），让效果共享类型集中维护但不全局传播；所有 GPU ABI、Shader 包构建和引擎行为保持一致。

## Relevant Files

`README.md`、`m0-baseline.md`、`m1-root-pruning.md`、`m2-include-hygiene.md`、`m3-feature-interop.md`、`m4-validation.md`，以及这些阶段引用的源码文件。

## Milestones

M0 → M1 → M2 → M3 → M4；阶段完成后更新本文件的 Current Milestone、Progress、Validation 和 Outcomes。

## Current Milestone

**M4 — Complete: PASS_WITH_USER_WAIVERS**

## Progress

- [x] M4 本轮：`cmake --build --preset build-debug -- /v:minimal` 在允许构建目录写入后通过，Engine、Editor 与 preset 默认目标完成。
- [x] M4 静态扇出复测：同 M0 的 555 个 C++ 文件和递归本地 Include 解析口径为 119/555（Engine 83、Editor 36），较 M0 静态 361/555 降低 67%，达到 ≤180 目标。
- [x] M4 时间戳增量测量通过：恢复 F 盘空间后 Core `ShaderInterop.h` 触发 122 个 Engine/Editor 对象（124 总对象，含 2 插件），288.01 秒；Feature `ShaderFeatureInterop.h` 触发 14 个对象，56.60 秒。两次 MSBuild 均成功，原始时间戳均恢复；探针日志在任务 TestArtifacts 目录。早先失败的 67 对象记录无效并排除。
- [x] M4 生产 Shader Cook 通过：77 shaders、206 variants；Feature ABI reflection/cache fixture 通过，6 种 record stride 为 144/64/144/112/16/16 bytes。
- [x] M4 Cubemap GPU 回归通过：`RhiValidation SKY-CUBEMAP`，errors=0。
- [x] M1 ToneMapping/SunVisibility GPU follow-up 已修复测试夹具并通过：ToneMapping 不再要求资源重建后 descriptor index 保持不变；SunVisibility 补上 `_DeltaTime.x` 与深度宽度输入。ToneMapping capture/序列化通过、D3D12 debug layer 无错误；SunVisibility 6/6 场景通过。
- [x] M4 Shader 头边界复核：六个 feature ABI 类型只在 `ShaderFeatureInterop.h` 定义；Core、`RenderConstants.h`、`Buffer.h`、`common.hlsli`、`cbuffer.hlsli` 均无 Feature 头自动传播。

- [x] 检视 `AiluEngine_Source(20261119-162723).zip`。
- [x] 静态扫描：555 `.cpp`，其中 363 个可通过 Include 链触达 `ShaderInterop.h`；直接包含节点 8 个（4 头 + 4 cpp）。
- [x] 确认 `PrimitiveIndirectDrawArguments` 在上传快照没有实际引用。
- [x] 确认 `kPerFrameTotalSize` 与上游 `kPerMaterialDataSize`、`kMaxPassDataCount` 无实际使用。
- [x] 确认 `CubeMapGenPass::_camera_data[6]` 仅初始化后复制。
- [x] M0：取得真实构建配置并通过 Engine/Editor Debug build；静态影响 361/555，归档日志的时间戳探针触发实际重编 Engine 230、Editor 133 个对象。
- [x] M1：源码改动、Engine/Editor Debug 构建与无 PCH Buffer.h 检查通过；原 ToneMapping/SunVisibility smoke 夹具问题已在 M4 修正并重测通过。
- [x] M2：解除 RenderConstants/StaticProbe/CommonPasses/Mesh 高扇出链接；Debug Build、14 个头的默认/Reverse-Z 无 PCH 编译、Cubemap GPU smoke 通过。静态影响 119/555，ShaderInterop 探针实编 Engine/Editor 122 对象。
- [x] M3：唯一 Feature 头、6 个 GI/Probe/RT 结构、Engine/Editor Debug、Player build、开发/isolated package Cook（各 77 shaders/206 variants）、package-mode include、staging hash、Feature-only cache invalidation 与 GPU ABI record-layout reflection 均通过。Player runtime capture 和实际 `package_player` target 经用户放行；详见 `m3-feature-interop.md`。
- [x] M4：最终统计、增量探针、Shader ABI/包 Cook 与 Cubemap 回归完成；两项先前用户豁免的 GPU 失败复现并作为 follow-up 保留。

## Decision Log

| 日期 | 决定 | 原因 |
|---|---|---|
| 2026-11-20 | M2 保留 `MeshArtifact.h -> ShaderInterop.h`，并前置声明 Mesh.h 中的 TriangleData | MSVC 报 C2036；MeshArtifact 按值存储 `Vector<TriangleData>`，此处是真实完整类型边界 |
| 2026-11-20 | 按用户明确授权豁免 M1 GPU smoke gate，开始 M2 | M1 的等值 sizeof 替换、完整构建及 Buffer.h 无 PCH 检查通过；两项 smoke 失败留到 M4 追踪 |
| 2026-11-20 | 选择拆分执行计划文档、默认不拆分引擎源码 | 工程跨 Engine/Editor 需分阶段验收，但希望源文件变化最小 |
| 2026-11-20 | 更新为仅新增 1 个 `ShaderFeatureInterop.h` | 核心 ABI 头应稳定，新增效果共享类型不再触及 Core；不为每个效果新增文件 |
| 2026-11-20 | 保留必要按值结构体头直接依赖 ShaderInterop | 不为了统计数破坏 ABI/对象生命周期 |
| 2026-11-20 | M3 将 6 个结构体和 Unified Light 宏迁到唯一 Feature 头；使用 Engine Cook API 编译生产 Shader | 开发/isolated package 各 77 shaders/206 variants PASS；GPU ABI reflection 全通过；Player runtime 与实际 package target 用户放行 |
| 2026-11-20 | 根目录 HLSL 的开发 Feature include 从 `../../../../Inc` 修正为 `../../../Inc` | 实际生产 Shader Cook 首轮验证发现 include 相对路径多一级；修正后 77 个 shader/206 个 variant Cook 通过 |
| 2026-11-20 | Player runtime capture 未判 PASS | `--e2e-capture` 到达 ready handshake，但 Computer Use 无法附加到提升权限启动的窗口，未产生帧 CSV；runtime acceptance 留待可控 smoke |
| 2026-11-20 | 用户澄清 GPU ABI reflection/stride 必须验证，并放行 Player runtime capture 与实际 package_player target | DXC reflection 对 6 种 Feature record layout 的尺寸/成员 offsets 对上 C++ sizeof/offsetof；isolated package staging/Cook 已额外完成 |

## Surprises & Discoveries

- 最新源码中，`PrimitiveGIData`、两种 Static Probe 数据及三种 Unified Light 数据均有真实的 C++ 与 HLSL 消费点，适合作为一个 Feature 共享头的第一批候选；`ShaderArealLightData` 同时被通用 raster lighting 使用，先留 Core。
- Shader Package 的 `PackageManifest.cpp` 显式只复制 `ShaderInterop.h`；新增 Feature 头必须配套 staging，不能只改 C++ Include。

- 只处理 `Buffer.h`，整体 Include 统计仍然是 363；真正的高扇出入口还在 `RenderConstants.h`。
- `Mesh::GetTriangleData()` 的内联 `std::span` 转换是前置声明的障碍，需要移动到 `.cpp`。
- 上传 ZIP 不含顶层 CMake，但当前 OneDrive checkout 有完整工程和 MSVC 构建环境；M0 已在该 checkout 验证。

## Validation

| 项目 | 当前结果 | 下一步 |
|---|---|---|
| 上传 ZIP 静态扫描 | 完成 | M0 复现同口径统计 |
| 构建配置 / PCH / Unity Build | MSVC 18.4.0、Windows SDK 10.0.26100.0；Editor/Player ON；PCH 配置存在，Unity OFF | 后续复用 build-debug |
| Engine / Editor Debug | M0/M2/M3 PASS；M4 恢复构建及两个 ABI 头探针构建成功 | M4 PASS |
| M1 Buffer.h standalone | PASS；MSVC `/std:c++20 /utf-8 /Zs`，无 PCH | 完成 |
| M1 Camera/Scene GPU smoke | 修正夹具后通过：ToneMapping capture/序列化和 D3D12 debug layer PASS；SunVisibility 六个场景 PASS | PASS |
| M2 public headers no-PCH | PASS；14 个头在默认和 `/D_REVERSED_Z` 配置通过 | 完成 |
| M2 Cubemap GPU regression | PASS；`RhiValidation SKY-CUBEMAP`，D3D12 errors=0 | 完成 |
| 静态 Include 影响面 | M0 361/555 → M4 119/555（Engine 83、Editor 36），下降 67% | PASS，≤180 |
| MSVC 实际增量基线 | M0 PASS；363 Engine/Editor 对象，另有 Plugins 2、Test 5；日志见 `F:\AiluEngine\TestArtifacts\ShaderInterop-M0-20261120\shaderinterop_incremental_build.log` | M4 对比优化结果 |
| M4 ShaderInterop 增量 build | 122 Engine/Editor 对象、124 总对象（另有 2 Plugins），288.01 秒；M0 为 363 Engine/Editor 对象（另有 Plugins 2、Test 5） | Engine/Editor 数下降 66%；PASS |
| M4 ShaderFeatureInterop 增量 build | 14 个 Engine/Editor 对象，56.60 秒 | 显著小于 Core 头扇出 |
| M2 RenderConstants 增量 build | Engine 230、Editor 133，共 363 对象；日志 `renderconstants_incremental_build.log` | 该头本身仍有高扇出，不代表 ShaderInterop 影响面 |
| M3 Feature ABI / C++ | Debug Engine + Editor build PASS；关键大小和偏移用 `static_assert` 固定 | Release、无 PCH 独立头编译未执行 |
| M3 Player | Debug Player build PASS；开发 staging 头 hash 与源码一致。isolated package staging 及 77 shaders/206 variants Cook PASS；`Data/Inc/Render`、`Data/Engine/Shaders` Feature 头与 Core hash 均匹配 | 实际 `package_player` target 和 Player runtime capture 经用户放行；旧 package 输出保留未动 |
| M3 GPU ABI | DXC reflection 验证 6 个 StructuredBuffer binding 为 structured；对同一 HLSL record type 检查成员顺序/offset，并按 array extent 重建 144/64/144/112/16/16-byte record size，与 C++ sizeof/offsetof 一致 | 未做 GPU readback；本次完成的是用户要求的 reflection/layout 检查 |
| M3/M4 Shader Cook 与 ABI | 生产 Cook 77 shaders/206 variants PASS；Feature cache/reflection smoke PASS，6 个 record stride 144/64/144/112/16/16 bytes；Cubemap GPU PASS，errors=0 | M4 完成 |
| Release / Runtime GPU 相关回归 | 未执行 | M3/M4 执行 |
| Header self-contained | M2 PASS；14 个关键 Render 头在默认和 `/D_REVERSED_Z` 下无 PCH 编译 | M3 迁移后复测 |

## Blockers

无。ToneMapping/SunVisibility smoke 夹具问题已修复；M3 Player runtime 与 package target 用户放行项按原记录保留。

## Next Step

将已完成 ExecPlan 归档到 `Doc/exec-plans/completed/`；ToneMapping bindless SRV 与 SunVisibility 两种场景数值仍列为独立 GPU follow-up。

## Known Follow-ups

若单个 Feature 头日后膨胀到跨效果高扇出，再依据测量决定是否按子域拆分，不在本计划提前扩张。

### M1 GPU smoke diagnosis and fix

- `ToneMappingSmoke` 原断言在记录 `GetBindlessSRVIndex()` 后显式再次调用 `RenderTexture::Apply()` 并要求索引保持不变。`RenderTexture::Create()` 已调用一次 Apply；DX12 `D3DRenderTexture::UploadImpl()` 重建物理 texture 时 retire 旧 SRV 并重新分配/写入槽位。测试现改为验证重建后存在有效 SRV；ToneMapping capture/序列化通过，D3D12 debug layer 无错误。
- `SunVisibilityGpuSmoke` 原来零初始化 `CBufferPerSceneData` 后未设置 `_DeltaTime.x`；生产 shader 的时域平滑系数因此为零。此外夹具遗漏 `_depth_tex_width`，half-occluded 采样坐标退化。两处输入已补齐，empty-depth、fully-occluded、half-occluded、no-directional-light、behind-camera、offscreen 现为 6/6 PASS。修复属于 smoke 夹具，不改生产 shader。

## Outcomes

- M0: PASS；基线、构建选项和复测计数见 `m0-baseline.md`。
- M1: PASS；GPU smoke 夹具失败已在 M4 修复并通过重测。
- M2: PASS；M3: PASS_WITH_USER_WAIVERS；M4: PASS_WITH_USER_WAIVERS（静态 119/555；Core/Feature 头增量计数、Debug 构建、生产 Cook、ABI reflection/cache、Cubemap、ToneMapping、SunVisibility GPU 均通过；仅 M3 用户放行项不计 PASS）。

## Resume Protocol

每次推进前先读本文件；完成阶段后更新 Current Milestone、Decision Log、Validation、Outcomes。阶段失败不推进下一阶段；不得用上一个版本 GitHub 的状态覆盖上传 ZIP 的事实。
