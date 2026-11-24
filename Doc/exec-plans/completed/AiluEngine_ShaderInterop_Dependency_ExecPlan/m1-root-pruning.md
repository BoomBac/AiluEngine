# M1 — Remove Dead ABI Dependencies and Redundant Sizes

## Purpose

以零新增源码文件为原则，先删除 `Buffer.h` 的死声明以及 `RenderConstants.h` 的无用数值，清理最容易处理的旧接口；本阶段保留 `RenderConstants.h -> ShaderInterop.h`，确保阶段可以独立验收。

## Scope

### A. `Buffer.h`

1. 源码全局再次确认 `PrimitiveIndirectDrawArguments` 不被任何目标、生成代码、序列化/反射工具使用；目前 ZIP 内仅见其声明。
2. 确认无隐式外部兼容要求后，删除 `PrimitiveIndirectDrawArguments`（不要移动到新头）；移除 `#include "Render/ShaderInterop.h"`。
3. `DrawIndexedArguments` 与 GPUBuffer 类型不应改变，确保 `Buffer.h` 可独立包含。若出现上游缺失 ABI 类型错误，修复真实使用点的显式 Include，不要把 ShaderInterop 加回 Buffer。

### B. `RenderConstants.h` 的无用常量

4. 删除 `kPerMaterialDataSize`、`kMaxPassDataCount`、`kPerFrameTotalSize`（上传快照中只构成无使用的计算链）。
5. `kPerObjectDataSize`、`kPerCameraDataSize`、`kPerSceneDataSize` 替换为使用点的 `sizeof(CBufferPerObjectData)` 等，再删除旧常量。注意复制 API 的语义，`sizeof` 是 GPU 布局字节数，**不是**待复制指针的 `sizeof(pointer)`。
6. 把确实需要完整类型的 `.cpp` 显式引入 `Render/ShaderInterop.h`，先保持 `RenderConstants.h` 当前 Include，确认 API 迁移无副作用。
7. **本阶段不要删除 RenderConstants 的共享光源数量别名，也不要处理动态容量**；它们是 M2 的依赖解除步骤。

## Non-goals

不改 ShaderInterop 内容、不改 Shader、不改 BufferDesc 与资源分配策略、不改 PCH/Unity/构建配置、不改变 `CBuffer` 分配字节数。

## Architecture Constraints

- 无新头、无 GPU ABI 变更；保留引擎可编译状态。
- 修改尺寸使用点必须是字节数等价替换。对 `memcpy`、`SetGlobalBuffer`、`ConstantBuffer::Create` 逐项复核。
- 若有隐藏的 `PrimitiveIndirectDrawArguments` ABI 用途，停止删除并记录证据；不可强行改结构体布局。

## Baseline

`PrimitiveIndirectDrawArguments` 在 ZIP 内只有声明；三个 `kPer*DataSize` 分别用于 Render/FrameResource/CommandBuffer/RenderPipeline/Gizmo/UI/CommonPasses 等源码；`kPerFrameTotalSize` 未见实际引用。

## Target Outcome

`Buffer.h` 不再依赖 `ShaderInterop.h`；RenderConstants 不再包含冗余的 `sizeof` 别名和无用总尺寸；Engine + Editor 构建及相应基础用例保持通过。

## Relevant Files

- `Engine/Inc/Render/Buffer.h`、`RenderConstants.h`
- `Engine/Src/Render/{FrameResource.cpp,RenderPipeline.cpp,CommandBuffer.cpp,Gizmo.cpp,Features/CommonPasses.cpp}`
- `Engine/Src/UI/{DrawerBlock.cpp,TextRenderer.cpp,UIRenderer.cpp}` 等实际命中文件

## Milestones

M1 单独验收，通过后才进入 M2。

## Implementation

示例（仅示意，实际替换必须保留当前作用域及类型）：

```cpp
// Before
auto cb = ConstantBuffer::Create(RenderConstants::kPerCameraDataSize);

// After
auto cb = ConstantBuffer::Create(sizeof(CBufferPerCameraData));
```

逐一检查：旧尺寸 = 新 `sizeof(T)`；Camera/Scene/Object CPU 上传量保持相同。改完执行 `rg` 确认无旧名字残留。

## Acceptance Criteria

- [x] `Buffer.h` 直接 Include 列表不再出现 ShaderInterop；单独包含编译通过。
- [x] `PrimitiveIndirectDrawArguments` 在全部当前目标中无实际使用，删除无误。
- [x] 六个废弃/冗余常量名在有效代码中无残留（`kPerMaterialDataSize`、`kMaxPassDataCount`、`kPerFrameTotalSize`、三个 `kPer*DataSize`）。
- [x] 所有替换前后分配与复制字节数相等。GPU Smoke 有失败项，但用户于 2026-11-20 明确豁免并放行 M2；失败详情仍保留在 Validation。
- [x] Engine + Editor Debug 编译通过，不依赖 PCH 或 Unity Build 偶然提供类型。

## Validation

| 验证 | 结果 |
|---|---|
| `cmake --build --preset build-debug -- /v:minimal` | PASS；Engine、Editor、Plugins、preset 默认 Test targets 链接成功。 |
| Buffer.h 无 PCH 独立语法检查 | PASS；`cl /std:c++20 /utf-8 /Zs`，日志在 `F:\AiluEngine\TestArtifacts\ShaderInterop-M1-20261120\buffer_header_smoke_utf8.log`。 |
| 旧标识符搜索 | PASS；六个废弃常量与 `PrimitiveIndirectDrawArguments` 在 Engine/Editor/Player/Plugins/Test/AiluHeadTool 有效源码中无残留。 |
| ToneMappingSmoke | FAIL；pre-exposure captures 通过，之后 exposure history 重上传时 bindless SRV index 改变。fixture 在 M1 TestArtifacts/ToneMapping。 |
| SunVisibilityGpuSmoke | FAIL；4 个场景 PASS，empty_depth/half_occluded visibility 检查 FAIL。fixture 在 M1 TestArtifacts/SunVisibility。 |

Runtime Smoke 故障不在本阶段修改的字节数表达式/头依赖路径内，但未用改动前二进制证明为基线问题，因此保持 M1 未验收，不进入 M2。

## Current Milestone

M1（实现及编译已完成；Runtime Smoke 验收未通过，暂不推进 M2）。

## Progress

- [x] 删除 `PrimitiveIndirectDrawArguments` 及 `Buffer.h -> ShaderInterop.h` Include。
- [x] 删除六个常量并将分配/复制/上传大小替换为对应结构体 `sizeof`。
- [x] Engine + Editor `build-debug` 通过；`Buffer.h` 独立无 PCH 语法检查通过。
- [ ] Scene/Camera GPU smoke 全部通过；ToneMapping 与 SunVisibility 结果见下表。

## Decision Log

以最小修改范围消除不必要的全局 Include；Feature ABI 拆分留到 M3。

大小替换均与原常量定义完全同值：Object、Camera、Scene 分别仍是 `sizeof(CBufferPerObjectData)`、`sizeof(CBufferPerCameraData)`、`sizeof(CBufferPerSceneData)`。未更改 GPU 结构体、字段、资源分配策略或 Shader。

## Surprises & Discoveries

- `ToneMappingSmoke` 完成两个 pre-exposure capture 后，在后续 Exposure History 重上传的 bindless SRV index 检查失败；该失败发生在测试调用本阶段替换的 CBuffer 字节数之前。
- `SunVisibilityGpuSmoke` 的 fully-occluded、no-directional-light、behind-camera、offscreen 通过；empty-depth 与 half-occluded visibility 数值检查失败。该测试直接用局部对象 `sizeof` 上传 Scene/Camera 数据，与本阶段移除的 RenderConstants 尺寸别名无调用关系。
- 上述 smoke 失败需要单独基线/硬件诊断；本计划不扩展到 Texture bindless 或 SunVisibility 算法修复。

需验证当前源码实际依赖与构建配置，不能以静态搜索代替构建。

## Known Follow-ups

M3 统一 Feature 共享头，保持 ABI 原值。

## Outcomes

M1 源码改动、Debug/无 PCH 编译检查通过。ToneMapping 与 SunVisibility GPU smoke 有未解决失败项；用户于 2026-11-20 接受该豁免并授权进入 M2。失败仍作为 M4 Known Follow-up。

## Resume Protocol

若 M1 不能独立构建，先修本阶段，不能以“下个阶段才补 Include”为由跳过验收。
