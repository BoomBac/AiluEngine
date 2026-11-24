# M0 — Baseline and Measurement

## Purpose

建立真实、可复现的“ShaderInterop 改动影响多少 C++ 编译单元”基线，避免仅凭文本 Include 次数评价收益。

## Scope

1. 确认当前工程工作树与 `AiluEngine_Source(20261119-162723).zip` 关键文件一致；若不一致，记录差异并修订计数。
2. 记录完整构建选项：MSVC/Windows SDK、Debug/Release、PCH、Unity Build、Engine/Editor 目标、生成代码与编译数据库是否可用。注意上传 ZIP 不含顶层 CMake，因此不能在本快照做实际构建。
3. 生成递归 Include 依赖图（允许临时脚本放构建/报告目录，**不必新增引擎源码文件**）。至少统计：总 `.cpp`、可达 `ShaderInterop.h` 的 `.cpp`、Engine/Editor 分布、直接包含边、受影响排名前十的公共头。
4. 使用 `cl /showIncludes`、MSVC 构建日志或等效依赖信息对静态估算采样复核；处理配置宏、PCH 和 generated cpp 的差异。
5. 记录 Warm build 和触碰 `ShaderInterop.h` **可还原**变更后的增量编译数量及时间。注意 MSVC/CMake 各生成器的重新编译触发方式；测试后还原原始文件的内容与时间戳并恢复正常构建状态。
6. 保存 Shader ABI 基线：`sizeof/offsetof`、Shader Compile/Artifact 缓存行为的已有测试；如果已有 GPU 冒烟测试，记录其可执行命令。

## Non-goals

本阶段不改源码和 ABI，不为了统计扩展编译系统、不引入构建依赖。

## Architecture Constraints

同一配置、同一生成器、同一机器、相同缓存状态分别测量；静态 Include 图须记录解析规则，不能拿误差较大的扫描值冒充编译结果。样本需区分 Engine 与 Editor，排除第三方/未启用 target。

## Baseline

上传快照初步结果：555 个 `.cpp`；363 个静态受影响 `.cpp`（Engine 230 / Editor 133）。这些计数包含上传的 generated `.cpp` 和未解析条件 Include 的可能边。直接 Include 节点 8 个。

## Target Outcome

产出能复测的 baseline report：静态指标、实际编译数与耗时、编译选项、必要构建命令、产物路径、快照差异。

## Relevant Files

`Engine/Inc/Render/ShaderInterop.h`、`RenderConstants.h`、`Buffer.h`、`StaticDiffuseProbeSystem.h`；`Engine/Inc/pch.h`；实际 CMake 工程与 Engine/Editor 编译日志。

## Milestones

M0 为单独可验收阶段；通过后进入 M1。

## Implementation

- 先用递归解析本地 `#include` 的静态图测“潜在范围”；确保不混淆源文件总数与编译目标中的编译单元数。
- 再用编译器依赖和构建日志测“实际范围”。有 Unity Build 时报告 Unity TU 与源 `.cpp` 两种粒度。
- 做一次对照：仅改动 ShaderInterop 的空白/注释，观察真实增量编译行为；完成后恢复。
- 记录 `CBufferPerObjectData / CBufferPerCameraData / CBufferPerSceneData / CBufferPrimitiveDrawData` 的 C++ `sizeof` 与 HLSL 反射值（如已有测试可用）。

## Acceptance Criteria

- [x] 真实 Engine + Editor Debug 基线构建成功。
- [x] 提供依赖统计报告及原始日志，准确标注静态扫描和实际编译的区别。
- [x] 当前源码差异与 ZIP 快照被记录，不误用旧的 GitHub 分支结论。
- [x] 生成的验证命令可在同一开发机重复运行；工作树未留探针改动。

## Validation

| 验证 | 结果 |
|---|---|
| `cmake --build --preset build-debug -- /v:minimal` | PASS；MSBuild 18.4.0；Engine/Editor 与 preset 默认 targets 完成。首次因 CMake 重配置而重编多个目标。 |
| warm build，同一命令 | PASS；无 `.cpp` 编译输出，工具墙钟约 13 秒（含 MSBuild/依赖扫描）。 |
| 时间戳探针增量 build | PASS；头文件内容未改，仅临时前移时间戳后构建，再恢复原时间戳；新写入对象 Engine 230、Editor 133、Plugins 2、Test 5。原始日志归档于 `F:\AiluEngine\TestArtifacts\ShaderInterop-M0-20261120\shaderinterop_incremental_build.log`。 |
| 静态 Include 图 | 361/555；Engine 230、Editor 131；4 个头和 4 个 `.cpp` 直接 Include。 |
| ZIP 关键源码对比 | 7 个关键头逐字节 MATCH。 |

静态 Include 图中按传递可达 `.cpp` 数排序的前十公共头：`Platform/Api.h` 542、`Platform/Platform.h` 542、`Core/Types.h` 530、`Platform/Compiler.h` 529、`Core/String.h` 526、`Containers/Vector.h` 521、`Common/Assert.h` 518、`Core/SmartPtr.h` 518、`Core/CoreMinimal.h` 517、`Core/ReflectionMacros.h` 517。该排名描述整个本地公共头图，不表示它们都直接包含 ShaderInterop。

Preset 指向 `F:\AiluEngine\build\debug`，其中 `CMAKE_HOME_DIRECTORY` 确认是当前 OneDrive checkout；产物位于 `F:\AiluEngine\artifacts`。复测命令如上。未找到专用 ABI size/offset 或 Shader reflection 验证测试。

## Current Milestone

M0。

## Progress

- [x] Current checkout 与上传 ZIP 的 7 个关键 Include/ABI 头逐字节一致；当前 commit 为 `61d80838`。
- [x] Debug 使用 Visual Studio 18 2026/MSBuild 18.4.0、Windows SDK 10.0.26100.0；Player/Editor 均启用，Unity Build 未启用，Engine/Editor 工程配置了 PCH。
- [x] 复测 555 个 `.cpp`（Engine Src 313、Editor Src 138、reflection generated 104）；静态可达 `ShaderInterop.h` 为 361（Engine 230、Editor 131），直接 Include 边 8 个（4 头、4 源）。
- [x] `build-debug` Debug 构建成功；Engine、Editor、Player-enabled 配置及 preset 默认 smoke targets 编译/链接通过。
- [x] warm build 成功；可还原时间戳探针增量构建成功，MSVC 新写入对象 370 个：Engine 230、Editor 133、Plugins 2、Test 5。
- [x] `ShaderInterop.h` 时间戳恢复为 `2026-10-18 09:37:38 UTC`；源码工作区无遗留修改（ExecPlan 目录除外）。
- [x] 原始探针构建输出归档于 `F:\AiluEngine\TestArtifacts\ShaderInterop-M0-20261120\shaderinterop_incremental_build.log`；实际对象数由日志与探针后 `.obj` 时间戳复核，未将整段日志复制进计划。

## Decision Log

以最小修改范围消除不必要的全局 Include；Feature ABI 拆分留到 M3。

复测以实际 Engine/Editor source、reflection generated `.cpp` 为静态口径，不计 `Engine/Ext` 第三方源。静态扫描只解析本地 Include，不求值预处理宏，表示潜在依赖。MSVC 实际增量数按探针构建后新写入的 `.obj` 计数。

## Surprises & Discoveries

- 当前仓库 `.cpp` 口径与 ZIP 报告的 555 一致，但静态 Include 命中为 361，ZIP 初值为 363；Engine/Editor 分布为 230/131。
- 时间戳触碰后的 Engine+Editor 实际重编对象数为 363，与静态潜在范围 361 接近；本次 MSVC 配置中生成源和实际依赖使少数边界单元存在差异。
- ZIP 中 `Buffer.h`、`RenderConstants.h`、`StaticDiffuseProbeSystem.h`、`CommonPasses.h`、`Mesh.h`、`Renderer.h`、`ShaderInterop.h` 均与当前 checkout 字节一致；顶层 CMake/build 配置来自实际工作树。
- 未发现可复用的专用 C++/HLSL ABI size/offset 测试入口；M0 记录现有 Debug 构建，布局验证方法需在后续阶段确定。

需验证当前源码实际依赖与构建配置，不能以静态搜索代替构建。

## Known Follow-ups

M3 统一 Feature 共享头，保持 ABI 原值。

## Outcomes

M0 基线已建立，并通过 Debug Engine/Editor 构建及可还原增量构建。静态基线为 361/555，实际 Engine+Editor 重编对象为 363；原始构建日志已归档。M1 可以开始；引擎源码尚未修改。

## Resume Protocol

M0 通过。恢复时读取 `m1-root-pruning.md`，执行 M1，只有完成 `build-debug` 构建验收并更新进度后再进入 M2。
