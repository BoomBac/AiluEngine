# M0 — Baseline and Boundaries

## Goal

在不改变现有光照行为的前提下建立可信回归基线，确定双语言共享文件的真实编译/打包路径。禁止以猜测的 API 开始大规模重构。

## Implementation

1. 记录 git SHA、dirty files、编译器/DXC/Shader Model、配置、RHI backend、GPU 型号与驱动；核实当前是否存在 CPU Placement 的新提交。检查 engine build、ShaderInterop 的 include/package 条件、测试框架。
2. 从 README 的文件追踪调用关系：`TracePath`、`EvaluatePathDirectLighting`、`SamplePathBounce`、`TracePathRay/Segment`、`IsPathOccluded`、`LoadPathTriangle`、material/environment/light load；明确 inline DXR 与 pipeline DXR 入口。记录所有调用者，包括 ReSTIR DI、其他 `sampling.hlsli` 用户，不能只看 PathTrace。
3. 列出 GPU 当前支持的 shader permutation 与 feature：材质/光源种类，alpha/null、玻璃/粗糙透射、介质吸收、环境 NEE/CDF、light selection PMF、emissive hit、MNEE、OIDN guides。记录 `TracePath` 当前 max_depth、terminal segment、单位、法线、可见性与 PDF 约定。对实际不支持的功能标 N/A，不猜测功能。
4. 记录 CPU 数据可访问性：Mesh/transform/submesh、material parameters、texture format/CPU backing、统一 light/cache/lookup；静态/动态过滤、稳定 ID 来源、scene extraction 的线程边界。现有 GPU proxy 的 front/back slot 不可直接作为长生命周期 CPU 快照。
5. 建立最小可重现 GPU baseline：DXR 与 Compute 各保存固定 camera、scene、seed、spp、depth、环境/光源、exposure（固定）、feature flags、linear HDR radiance 与必要 guide 输出。优先复用已存在的 Car/Glass/ShadingNormal acceptance 和 PSO、denoiser tests；补充简单常量 sky、漫反射色溢场景。无需新建测试系统。
6. 建立纯数值测试 harness 方案：C++ executable/test target 与 HLSL compute test kernel 输出小批量数值，读取到 CPU 比较。GPU 工程 shader packaging 与部署规则必须覆盖新共享 include；先做 tiny 双语言编译探针（一个纯函数和类型），不迁移整个库。

## Validation / Acceptance Criteria

- [ ] 实际编译、测试执行命令和可复现参数写入 progress 或引用的 artifact；至少明确 GPU 两后端当前 baseline 及其已知问题。
- [ ] 普通及现有高级 feature 的基线固定；输出采用未 tone map 的线性数据，图像比较和统计阈值在重构前设定。
- [x] 明确 CPU snapshot 输入、Ray Hit/ID/法线/PDF/深度语义、支持 profile、共享 include 的位置和打包路径。
- [x] 双语言 tiny compile probe 成功，并通过实际 shader package 路径（若适用）。任何无法运行的 DXR 验证记为 Not Run/blocker，不伪造通过；按 README 门禁处理。
- [x] 不修改生产光传输算法；允许添加独立测试工具或基线记录。

2026-11-26：前两项仍未通过，**M0 不验收、不推进 M1**。执行结果和缺口见 [m0-results.md](m0-results.md)；
其中 tiny probe 通过不能覆盖硬件 DXR 图像验收。本轮整体停止点仍为 M4 通过后等待人工验证。

后续用户决定（2026-11-26）：明确豁免本轮 M0–M4 的硬件 DXR 和 GPU 图像门禁，记为未验证；编译和 CPU 数值测试仍必须通过。
因此 M0 以 Passed with explicit waiver 交接 M1，前两项 GPU 图像内容并未被补验或改写为 Pass。

## Handoff

更新 progress 与当前 milestone；M1 只提取已验证的纯数学代码。若 baseline 存在已知图像差异，必须量化并保持其状态，不在重构中顺手修复。
