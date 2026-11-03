# Contract F — Validation Matrix & 非回归门禁（所有阶段）

> M15 contract review / 2026-11-03 (D107): 当前源码归属与兼容边界见 `type-inventory.md`、`migration-map.md` 和 `../migration_summary.md`；旧阶段的验收数字/失败保留，本次动态验收以progress和ValidationReport为准。

## Purpose / Baseline

原 M0 提供基线框架，本文收束新类型与旧渲染路径的最低验证标准。静态审查不等于运行验收。

## 证据约定

每个阶段 `evidence/MX/`（实施时生成，**不要在本规划包伪造**）：`build.log`、`tests.log`、`dx12_validation.log`、`scene_golden.csv`、`cpu_gpu_metrics.csv`、`changes.md`（包含 HEAD/Commit、配置、GPU/Driver/SDK、测试命令、预期、实测、Pass/Fail）。无法运行记录 `BLOCKED + 原因`，不能写通过。复现类测试先 RED 再 GREEN。

## 最低矩阵

| 类别 | 必须覆盖 |
|---|---|
| Format | color/linear/sRGB/depth/stencil/BC/compressed tail/Unknown；实际设备 Format caps |
| Sampler | Point/Linear/Trilinear/Aniso/Comparison/Border/LOD；缓存同值、差异与上限 |
| Texture | 2D/3D/Cube/Array、mips、MSAA、UAV、RTV/DSV、Copy/Resolve、动态 RG resize |
| Buffer | Vertex/Index/Uniform/Structured/Typed/Raw/Append/Counter/Indirect、Upload/Readback、Alignment、64bit size |
| View | 全 mip/partial mip、array slices、depth/stencil aspects、3D W-slice、format reinterpretation、generation stale |
| Binding | Material/Global/Compute/RT Pipeline、Sampler & Texture 同时绑定、root signature、Bindless in-flight |
| PSO | Depth reversed-Z、Stencil front/back、MRT blend/write mask、Topology/VertexInput、MSAA、PSO key/version |
| Sync | Copy→Compute→Graphics、UAV ordering、Multi command lists、Fence retire、Queue submit、Acquire/Present |
| Systems | RenderGraph pass dependencies、TAA/Cloud/Fog/PathTracing、ImGui、multiple windows、Editor viewport resize |
| External | SDK FSR/Streamline/OIDN/PIX/RenderDoc/DXR 当前存在的实际接入用例，未配置 SDK 则明确 Not Tested |

## Performance Tracking（D036：不阻塞阶段）

M0 固定至少：空 Editor 帧、典型 3D 场景、Compute-heavy 场景、RenderGraph pass 数、描述符分配耗时与总数、PSO 创建缓存命中、GPU frame time、CPU render thread time、内存峰值；每场景使用相同分辨率、相同 GPU/driver、相同 Debug/Release 和预热策略。

每阶段检查：记录热路径新增的 O(resources × commands) 全局查找、每 draw map 反复分配和 descriptor 创建成本。**性能差异阈值由 M0 真实噪声/重复测量后冻结**（建议先取 3 次中位数、记录波动范围），不得凭空将某百分比宣布为通过标准。性能问题汇总到Known Follow-ups，之后统一处理；采样和真实结果记录仍按阶段要求执行。

## 通过/不通过

- 所有适用功能用例 Pass、DebugLayer 无新增 Error；运行稳定，无越界释放/资源泄漏；独立阶段门禁与修复验证证据齐全。
- 若测试环境不具备 SDK 或 GPU 功能，记录 Not Supported/Not Configured，并明确哪些关键 Gate 因此 BLOCKED；不能将被跳过的关键 Gate 视为 Pass。
- 性能超出M0冻结阈值：按用户D036全局决定，当前及后续所有Milestone（包括最终收尾）均不因此阻塞验收或推进，无需逐阶段再次批准，之后统一处理。保留原阈值、实际FAIL、数值、环境限制和调查线索；延期不代表性能实测通过。本规则优先于各mX文件中旧的性能阻塞要求。
- 性能测量若发现已确认的资源泄漏、无界生命周期增长、Fence/ownership错误或功能回归，仍按正确性门禁处理；进程内存指标超界本身不等同于已证明泄漏。

## Known Follow-ups / Resume Protocol

跨平台专属功能可后续 backend 增加；每阶段从 `progress.md` 的 Current Task 恢复并附本矩阵证据，无证据不晋级。
