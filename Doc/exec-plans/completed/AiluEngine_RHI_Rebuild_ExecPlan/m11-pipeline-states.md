# M11 — Pipeline State & Vertex Layout Canonicalization

> 状态：PASSED（USER_RELEASED，D084） | 前置门禁：M10 PASSED | 2026-11-02 用户放行，后续测试由用户执行；实际证据和未完成项见 progress.md

## Purpose

把散布在 Render/Shader/PSO 的状态类型统一为易验证、无 DX12 依赖的管线描述，保证 PSO Key、Artifact 和缓存行为正确。

## Scope

- `PipelineDesc.h` 统一 Rasterizer/DepthStencil/Blend/VertexInput/Topology/Multisample/RenderTarget Formats。
- 建 Graphics/Compute Pipeline canonical desc 与原 `GraphicsPipelineStateInitializer` adapter。
- D3D12 pipeline 转换与 PSO cache key/version 验证。
- 保留 DXR 特定 Pipeline Native adapter。

## Non-goals

不重做 Shader 编译、PSO Cache 的任务调度/硬盘存储架构；不在本阶段修改材质着色算法或改变深度 Z 约定。

## Architecture Constraints

- 默认值必须与已有 Render/Shader 的实际 state 一致，不能为了形式“更标准”改变反向 Z、Blend 或 FrontFace。
- Rasterizer/DepthStencil/Blend 的 hash/equal 必须使用 canonical 字段，避免 padding/bitfield 直接哈希。
- Bind Layout / RTV format / sample count / Shader revisions 影响 Key，动态 Viewport/Scissor 不进入 Key。
- Cached Artifact 的 schema 改变必须 bump version，旧缓存 clean rebuild 可验证。

## Baseline

`PipelineState.h` 有多种枚举、hash cache、Rasterizer/DepthStencil/Blend；`GraphicsPipelineStateObject.h` 用 `GraphicsPipelineStateInitializer` 和 PsoKey/Artifact。Shader 内也存在部分状态描述。见 `contracts/pipeline-binding-contract.md`。

## Target Outcome

单一 Canonical Pipeline State 真值，MRT Blend/Stencil front/back/Depth/VertexInput/Multisample 均可完整表达，PSO Key 安全版本化，旧材质 Draw 与 PSO 热缓存继续工作。

## Relevant Files

`Render/{PipelineState.h,GraphicsPipelineStateObject.h,Shader.h,PsoKey.h,PsoRecipeArtifact.h,RenderingStates.h}`、`RHI/DX12/{D3DGraphicsPipelineState.h,D3DRootSignaturePool.h,D3DPipelineCache.h}`及 `.cpp`、`contracts/pipeline-binding-contract.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M11**；M10 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T11.1 旧管线契约 inventory
1. 枚举 `PipelineState.h`、`Shader` 中所有 Pipeline state 构造与 Shader pass 标签；输出 `pipeline_state_map.csv`。
2. 分离顶点输入布局、拓扑、rasterizer、depth/stencil、color blend attachment、RT formats、multisample；记录当前 DX12 默认值。
3. 找出旧 `u8 hash`/静态状态缓存潜在类型碰撞和过度截断，形成修复前测试。

### T11.2 新通用 PipelineDesc
1. 定义单一 `GraphicsPipelineDesc`、`ComputePipelineDesc` 的资源句柄、Shader stage、layout、颜色附件格式、深度格式及动态状态。
2. 将 Blend 改为最多 8 MRT attachment 配置（按硬件 caps），包含颜色/Alpha 独立 Factor/Op、writeMask；DepthStencil 前/后面分别定义。
3. 将 `VertexInputDesc` 的 Attribute/Binding/Rate、offset/stride/format 与旧 `VertexBufferLayout` 做适配，不重写高层 Mesh Asset。

### T11.3 Canonicalization & DX12 映射
1. `ValidatePipelineDesc` 检查 shader stage 与 layout、RT formats、sample count、VertexInput 溢出/重复 slot。
2. 实现 Native D3D12 Raster/Blend/Depth/PrimitiveTopology/InputLayout 转换；用固定 key schema 生成 `CanonicalBytes`。
3. PSO Artifact `schema_version` 更新；旧 cache 被拒绝并重建，不能误报 ready。

### T11.4 回归和性能
1. 测试反向 Z、透明混合、AlphaToCoverage、Stencil 前后面、MRT、instancing、Line/Point/Patch（在已支持范围）。
2. 重复 Pipeline 创建验证 key equal、hash collision、cache hit、Shader revision invalidation。
3. 捕捉 RenderDoc/PIX frame 对比旧版 State，以静态描述相等替代只看像素结果。

## Tests / Validation

| ID | 用例 | 预期 |
|---|---|---|
| PSO-01 | Backface/Frontface/Cull/Fill/FrontFace | Native raster 状态匹配 |
| PSO-02 | Reverse-Z DepthTest / DepthWrite | 场景深度行为保持 |
| PSO-03 | Front/Back stencil compare/op/mask | 独立配置可验证 |
| PSO-04 | 多 RT Blend + Alpha 独立 | 颜色正确且 write mask 对应 |
| PSO-05 | VertexInput multi-stream/instance rate | Buffer slot/offset/stride 正确 |
| PSO-06 | Topology Point/Line/Triangle/Patch | 对 unsupported 明确拒绝 |
| PSO-07 | MSAA/AlphaToCoverage/RT format | 创建时校验一致 |
| PSO-08 | 同 key 多次建 PSO，含 hash collision | 只创建一次正确 native PSO |
| PSO-09 | Shader revision/artifact 旧版本 | 失效重建，无错误磁盘缓存命中 |
| PSO-10 | 真实场景 CPU/GPU/PSO hit rate | 没有超过 M0 冻结阈值 |

## Acceptance Criteria

- [ ] PSO-01..10 全部实测通过：尚未全部完成；Key/Artifact迁移已验证，PSO-10性能按D036延期，剩余场景/M0对照由用户接手。
- [x] 新公共 PipelineDesc 没有 DX12 类型，DX12 Native 转换集中。
- [ ] Material、Mesh、Instancing、Postprocess、Compute PSO 全场景无回归：已有专项通过，实际Editor存在已记录的天空状态冲突，剩余由用户测试。
- [x] D084 用户明确指示“放行M11，后续我自己测试”，阶段按用户决定关闭为 PASSED（USER_RELEASED），未完成的实测标准保留原状态。

## Progress

执行者在 `progress.md` 记录 T11.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

已有 PSO Artifact 系统可能对 canonical bytes 有依赖，改 key 时必须定位所有磁盘/内存调用点和 cache version。

D084（2026-11-02）：用户明确放行M11并接手后续测试。此决定仅关闭本阶段，优先于本文件原“所有测试通过才能关闭”的要求；原始FAIL和未验证项照实保留，不改写为自动验收通过。

## Surprises & Discoveries

保留 RayTracing 独有 Pipeline/Shader Table API，不为它们强加全部 GraphicsPipelineDesc 字段。

## Known Follow-ups

M12 重整同步/命令，M13 才移动 GraphicsContext 职责。

用户后续测试：procedural sky用于仅RTV的cubemap目标却启用depth/stencil；实际Editor/视觉尚未通过；M0原始黄金证据本机缺失。DeferredLighting RG/legacy附件绑定分歧与cloud compose状态也需核对。上述问题未因用户放行而修复。

## Outcomes

2026-11-02 M11 按 D084 用户决定关闭为 PASSED（USER_RELEASED），后续测试由用户执行。T11.1–T11.3及D083诊断修复已实施，35项真实注入、CPU/native Debug/GBV、Shader/PSO、五项生产GBV及Debug/Player通过。正常Editor的procedural sky无DSV状态冲突、视觉未通过和M0原始黄金缺失保留；原严格汇总仍FAIL。0B118E4B DLL证据在 `infoqueue-fix/`，本轮不启动M12。

## Resume Protocol

本文件已按D084关闭；不要自动重开M11或替用户补跑剩余测试。后续收到新实施指令时按 `README.md → progress.md → 下一阶段文件 → 明确依赖与源码` 恢复，M12在本轮仍为TODO/未启动。
