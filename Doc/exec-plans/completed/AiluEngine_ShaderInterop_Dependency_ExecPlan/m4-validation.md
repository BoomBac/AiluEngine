# M4 — Compile Fanout and ABI Regression Gate

## Purpose

证明依赖范围缩小不只是静态“删 Include”的表面变化，而是实际 MSVC 增量构建范围下降，且没有破坏当前引擎行为。

## Scope / Implementation

1. 使用 M0 完全相同的文件集合、Include 解析器、CMake/MSVC 选项，记录总 `.cpp`、ShaderInterop 可达 `.cpp`、Engine/Editor 分组、公共头高扇出排名。
2. 执行 Engine + Editor Debug clean build；可用时运行 Release + Player / 编译目标，检查 MSVC 在禁用 PCH/Unity 或对应默认配置下的头自包含性。
3. 用 M0 同一方法测 Warm build 与修改 `ShaderInterop.h` 与 `ShaderFeatureInterop.h` 后分别的实际 C++ 重编源文件数量和耗时；严格记录 Unity Build/PCH、依赖编译器时间缓存及环境因素。
4. 核对 `ShaderInterop.h` 仅做约定的效果结构体迁移、字段/布局未变；检查 `ShaderFeatureInterop.h` 的 HLSL 引用、Shader Artifact 缓存和打包资源路径。对 `sizeof`、必要 `offsetof`、CBuffer bytes、Draw root constants、StructuredBuffer strides 进行基线对照；**不在本计划修 ABI 问题**。
5. 至少运行（或在真实工程列出替代测试及原因）：Camera/Scene/Object CB 更新、Main Light/Shadow、CubemapGen、Mesh artifact load/build、Renderer/RenderPipeline、Static Diffuse Probe、DXR Scene Proxy、GfxCommand、UI/Text Renderer、Editor Pick/Preview。
6. 最终检查空白头/全新 `.cpp` 单独包含关键头的构建；检索不能再由 `RenderConstants.h`/`Buffer.h` “顺手”获得 ABI 类型的隐式使用。
7. 生成一份前后对比表：静态潜在 TUs、实际编译 TUs、增量秒数、头自包含状态、文件增删、Shader ABI 差异。

## Non-goals

不扩展本计划至动态容量、Shader hot reload 重写、第二个及以上的 Feature ABI 文件或其他性能专题。

## Architecture Constraints

M0 与 M4 相同测试条件；不得删除测试或弱化断言来通过构建。若实际构建目标不可用，明确标识未通过，不能凭静态计数完成验收。M3 移出的 GPU ABI 类型须使用 sizeof/offsetof 与 Shader 编译或反射测试验证，不能只验证 C++。

## Baseline

静态 363/555 个 `.cpp` 可能受 ShaderInterop 变更影响；实际 MSVC 增量计数需从 M0 输入。

## Target Outcome

- 静态依赖影响面 ≤180/555（至少减少约 50%；若真实工作树文件数变动，以**相同比例**且以 M0 当前实测基线为准）；理想进一步靠近 100–150。
- 实际 MSVC 修改 ShaderInterop 后的重编译翻译单元数 **低于 M0 实际值**，提供数量与时间；若时间噪声较大，以编译动作数为第一指标并说明。
- 仅新增 `ShaderFeatureInterop.h` 一个源码头文件；Engine/Editor Debug + 可用回归测试通过。
- GPU ABI 字段、布局、CB bytes 不变；Shader Include、Cook/打包依赖允许为显式引用 Feature 头作必要调整，Reverse-Z、Cubemap、Mesh、GI/RT、UI/Editor 功能无回归。

## Relevant Files

所有 M1/M2 实际修改文件、M0 构建和测量日志，以及 Engine/Editor 运行/测试入口。

## Milestones

M4 为最终验收；不通过继续修 M2/M3/M4，不允许宣告完成。

## Acceptance Criteria

- [x] M1、M2、M3 均通过且保留验收证据；M1/M3 的用户放行与 GPU follow-up 明确记录。
- [x] 静态扇出 119/555，达到 ≤180。
- [x] 实际增量编译下降：Core 头 363 → 122 Engine/Editor 对象；Feature 头 14 对象；M4 日志和计数已归档。
- [x] 完整 Engine + Editor Debug 构建成功；Player Debug 构建证据见 M3。
- [x] 关键回归：生产 Cook、Feature ABI reflection/cache、Cubemap GPU、ToneMapping GPU 与 SunVisibility GPU 均 PASS。ToneMapping/SunVisibility 原失败来自测试夹具，已修正并重测通过。
- [x] 仅一个新增引擎源码头 `ShaderFeatureInterop.h`；Feature ABI 定义唯一；时间戳探针已还原；没有新增测试源码文件。
- [x] `progress.md` 记录量化对比、日志路径、Follow-ups 和最终 Outcomes。

## Validation

建议在 `progress.md` 维护以下最终表：

| Metric | M0 | M4 | Change |
|---|---:|---:|---:|
| C++ 源文件总数 | 555（同 M0 口径） | 555 | 不变 |
| 静态可达 ShaderInterop 的 `.cpp` | 361（当前 checkout M0） | 119 | -242，下降 67% |
| Engine 受影响 `.cpp` | 230 | 83 | -147 |
| Editor 受影响 `.cpp` | 131 | 36 | -95 |
| MSVC 实际重编 Engine/Editor 对象 | 363 | Core 头 122；Feature 头 14 | Core 下降 66%；Feature 单独影响 14 |
| 增量构建时间 | M0 基线探针记录于 M0 日志 | Core 288.01 秒；Feature 56.60 秒 | MSBuild 18.4，单机结果 |
| 新增源码头 | 0 | 目标为 1 (`ShaderFeatureInterop.h`) | +1 |
| Shader/GPU ABI 差异 | 无修改基线 | 待比对 | — |

## Current Milestone

M4（待 M3 验收通过后进入）。

## Progress

- [x] 同 M0 解析规则复测静态 Include 图：555 `.cpp`，ShaderInterop 可达 119（Engine 83、Editor 36），较 361 降低 67%，达到目标。
- [x] `cmake --build --preset build-debug -- /v:minimal` 恢复构建通过；warm build 约 6.3 秒。
- [x] 可还原时间戳探针通过：Core 头 122 Engine/Editor 对象（124 总对象），288.01 秒；Feature 头 14 对象，56.60 秒。首次遇到磁盘不足的 67 个部分写入计数被排除；重试前 build 成功，所有时间戳恢复。
- [x] 生产 Shader Cook 77 shaders/206 variants 通过；`ShaderCookSmoke --artifacts` reflection/cache 验证通过，record strides 144/64/144/112/16/16 bytes。
- [x] `RhiValidation SKY-CUBEMAP` 通过，D3D12 errors=0。
- [x] ToneMapping 与 SunVisibility GPU smoke 夹具修复后重测通过：ToneMapping capture/序列化完成且 D3D12 debug layer 无错误；SunVisibility 六个场景通过。
- [x] 源码 Include 边界复核通过：Core 与高扇出共享入口没有自动包含 Feature 头；6 个 feature ABI 类型只在 Feature 头定义。

## Decision Log

仅一个 Feature ABI 新头。

## Surprises & Discoveries

必须检验 Shader Artifact 的 transitive include/hash 与 Player staging，不能仅通过引擎本体构建判定成功。

## Known Follow-ups

跨 Effect 的进一步拆分由未来实际扇出测量决定；本计划不预先细分。

## Outcomes

M4 **PASS_WITH_USER_WAIVERS**。静态 Include 影响面达到目标；Core 头真实增量编译从 363 降至 122 个 Engine/Editor 对象，Feature 头单独触发 14 个对象；Debug build、Cook、ABI reflection/cache、Cubemap、ToneMapping 和 SunVisibility GPU 回归通过。M3 的 Player runtime 与实际 package target 用户放行仍不作为 PASS。

## Resume Protocol

先阅读 `progress.md` 与 M0 数据，用相同工具重测。若失败保留日志、继续当前阶段；不得用估算数据代替实测。
