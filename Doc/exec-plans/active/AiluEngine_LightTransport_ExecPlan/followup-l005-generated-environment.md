# LT-L005 — Generated environment CPU snapshots

## Purpose / Scope

2026-11-27用户要求LT-L005必须提供支持。为latlong/procedural/fallback所发布的实际GPU cubemap提供显式CPU快照提取，
继续复用现有CPU cube求值、rotation/intensity与CDF/PDF。默认资产CubeMap路径和纯CPU积分不依赖图形设备。

## Non-goals / Architecture Constraints

- 不复制大气LUT/sky shader为另一套CPU天空renderer，不新增CPU/GPU常驻镜像、全局cache或每帧自动readback。
- 新的生成资源提取是显式同步owner-thread操作；调用方先提交生成graph，在稳定runtime资源上构建快照，结果完全自有。
- GPU提取只位于Engine adapter/现有DX12 readback实现；纯scene/math/integrator不引入GPU、RHI或全局owner。
- 复用RenderTexture已有ReadBack接口，处理GetCopyableFootprints/row padding、face/subresource、资源状态、fence与AL_ALLOC/AL_FREE。
- 不改变GPU环境生成数学、MNEE或其他已知精度限制。Fallback明确清为黑，避免把未定义新纹理内容当环境。

## Baseline / Target Outcome

基线为M7当前dirty checkpoint（HEAD `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`），保留A/B/C/类型统一和M7文档。
`EnvironmentSystem`把latlong转换与多级GPU大气LUT结果发布为RenderTexture；旧adapter仅接受CPU-backed CubeMap，
且DX12的RenderTexture::ReadBack是返回nullptr的stub。新增显式入口将当前GPU结果复制成CPU六face，而不是从原输入近似生成。
调用方因此需要一次有图形设备的提取，之后CPU积分/快照复用不需要设备；不宣称支持无GPU的procedural sky生成。

目标：真实latlong/procedural/fallback资源可提取，原始texel、rotation/intensity、CDF及失败事务通过独立/生产资源验证。
本任务的证据根为`F:/AiluEngine/TestArtifacts/LightTransport_L005_20261127_01/`。

## Relevant Files

- `CpuTextureSnapshotAdapter.{h,cpp}`、`CpuEnvironmentSnapshot.h`：生成资源和runtime提取、现有自有快照与CDF。
- `RHI/DX12/D3DTexture.cpp`：现有RenderTexture::ReadBack接口落地。
- `Render/Environment.cpp`：真实fallback六face黑色初始化。
- `Test/LightTransportTextureSnapshotSmoke.cpp`：无图形设备的mock/事务/owned边界与既有资产回归。
- `Test/RhiSkyCubemapValidation.h`及生成环境测试helper：真实DX12生成、读回、后续使用和CDF验证。

## Milestones / Current Milestone / Progress

当前为M7后的LT-L005独立支持补充，已实现并通过本轮验证；结果见[l005-results.md](l005-results.md)。
不创建CPU高级玻璃任务，不将原M7报告改写成已验证新增代码。

1. 补齐既有同步readback，添加generated/runtime snapshot入口和fallback初始化。
2. 添加CPU边界及真实latlong/procedural/fallback GPU验证；批量完成后一次完整build-debug。
3. 执行最小回归，记录真实数值、debug layer与资源继续使用结果，检查diff并更新能力/限制/架构。

## Decision Log

- D45：用户明确要求LT-L005提供支持，不能继续仅作为排除能力收尾。
- D46：生成环境通过显式GPU结果readback提取；这是对旧“无readback提取”边界的有范围调整，仅用于已发布生成cube，
  既有CPU-backed资产入口和纯CPU算法保持无GPU。无需用户再次批准实现方式。

## Surprises & Discoveries

- RenderTexture::ReadBack/Async接口存在，但DX12同步实现是stub；不能只在adapter里调用它就宣称功能已支持。
- procedural生成依赖transmittance/multiple-scatter/sky-view LUT，复刻CPU生成会引入另一套长期算法及精度契约。
- fallback此前只有资源创建；本任务明确初始化黑色，使CPU和GPU实际消费同一已定义radiance。

## Validation / Acceptance Criteria

- [x] 原资产路径及mock生成路径通过：face顺序、格式、参数、nonfinite/readback失败事务、数据独立所有权。
- [x] 真实生成GPU cube可读回；覆盖latlong转换、procedural生产sky路径和黑fallback，校验数值/CDF/PDF。
- [x] rotation/intensity仅应用一次、图形资源读回后可继续使用、debug layer无新增错误；不是单纯“readback返回数据”。
- [x] `cmake --build --preset build-debug`、相关CPU/Engine与环境回归通过；所有产物在新F盘目录。
- [x] 同步提取的调用时机、线程、GPU设备依赖、所有权及现存LT-L003精度边界说明清楚。

## Known Follow-ups / Outcomes / Resume Protocol

LT-L005生成快照支持已关闭：Debug、108项CPU边界、55,752项光照回归与103项真实GPU验证通过，D3D验证错误0。
当前M7源代码复用hash证据对新增代码不再适用，新增实现以本任务新验证为准。
其余LT-001/LT-L001–004/LT-L006–007保持原状态；高级CPU玻璃按LT-L008仍明确排除。
恢复时读README/progress、本文件及实际新结果；不要重载全部M0–M7。保留原M7/type-refactor原始证据，不覆盖旧报告。
