# M10 — Binding Layout / Binding Set / Bindless Integration

> 状态：TODO | 前置门禁：M9 PASSED | 当前文件只供 M10 执行 | 2026-10-31 计划，未运行验证

## Purpose

统一 Shader 资源绑定的语义；将 sampler/texture/buffer view 与布局视为稳定契约，封装 Root Signature 与 descriptor heap 的 DX12 实现细节。

## Scope

- `EShaderStage`、`EBindingType`、`BindingLayoutDesc`、`BindingSetDesc`、`PushConstantRange`、BindlessTable Handle。
- 反射→布局校验、Material/Compute Shader/Global Material 适配、DX12 RootSignature/Descriptor Table 映射。
- GPU in-flight 的 immutable / versioned binding snapshot 与 M1 Descriptor 生命周期协调。

## Non-goals

不重新发明 Shader 编译器、不重写 Shader 资产格式或 Renderer 业务逻辑；不要把所有 Draw 都强制转 immutable BindingSet（先审计性能），不重写 descriptor allocator。

## Architecture Constraints

- Shader Property ID 是高层资源命名，不直接等价于 DX12 register index。
- `BindingLayout` 必须可 canonical hash/equal，兼容 Shader reflection；BindingSet 生命周期被 Command 捕获。
- 为现有 Bindless 指数稳定性制定版本协议，不能把随机 CPU 资源生命周期推给 Shader。
- Runtime 路径不能创建大量临时 C++ 对象和 Native root signatures；以缓存/快照批处理。

## Baseline

现有 `Shader.h` 记录 ShaderPropertyId 的 Texture/Buffer/Resource Binding；`DescriptorManager` 有 Bindless SRV/UAV 与 sampler heap；`D3DRootSignaturePool` 管 root signatures。详见 `contracts/pipeline-binding-contract.md`。

## Target Outcome

Shader Visibility、绑定布局和实际绑定内容可以独立表达；反射验证能报告 slot/type/space 冲突；Sampler/Texture/Buffer View 不再依靠裸 DX12 Descriptor index；无回归且无 per-draw 堆风暴。

## Relevant Files

`Render/{Shader.h,Material.h,GfxCommand.h,CommandBuffer.h,ShaderInterop.h}`、`RHI/DX12/{D3DRootSignaturePool.h,DescriptorManager.h,D3DShaderReflectionUtils.h,D3DCommandBuffer.h}`及 `.cpp`、`contracts/pipeline-binding-contract.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M10**；M9 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T10.1 反射/绑定审计
1. 列出 Shader.h 的 Material、Compute、Global Resource、RayTracing、ImGui 使用路径；将 `t/b/u/s + space + stage + array` 归一为 BindingLayout 数据。
2. 扫描 Bindless 索引的 HLSL 布局约定（包含 Texture2D[] 等）及 Texture/Buffer/Sampler index 传输路径。
3. 输出`binding_compatibility.csv`：stage、type、count、slot/space、Shader 依赖、根参数/descriptor 映射。

### T10.2 定义 Binding Layout/Set
1. 引入 `BindingLayoutDesc`/`BindingSetDesc`；Layout 键排除指针，包含 stage visibility、count、绑定类型及 space。
2. `ValidateBindingLayout` 对照 Shader reflection，禁止类型错误、数组长度不匹配、同 slot 冲突；保持旧 ShaderVariant 编译策略。
3. 引入 sampler/view handle 作为 BindingSet 的 typed value；Create/Update/Destroy 的并发与 in-flight 规则冻结。

### T10.3 DX12 实现/性能门禁
1. 将 Layout→Root Signature/Descriptor Table 的 mapping 放到 `RHI/DX12`；对常驻集合做缓存或快照重用。
2. Bindless 表更新通过可版本化的 descriptor 管理器，实现无提前覆盖的 fence retire；保持原 Shader 索引约定。
3. 对照 M0 CPU 时间/heap alloc/PSO cache 影响；验证无 per-draw 创建爆炸。

### T10.4 逐路径迁移
1. 最简单 Compute Shader 资源绑定→普通 Material Draw→Global Binding→Bindless→RayTracing/ImGui。
2. Shader 编译产出的 Reflection 与 PSO Layout 做 schema 验证；对旧 Setter 提供明确 adapter。
3. 故障注入：错误类型、缺少 view、stale handle、数组越界、GPU in-flight descriptor 复用。

## Tests / Validation

| ID | 用例 | 预期 |
|---|---|---|
| BIND-01 | Shader Reflection 与 Layout 匹配 | 允许创建 |
| BIND-02 | slot/type/array/visibility 冲突 | 明确失败原因 |
| BIND-03 | Texture+Sampler 的一组 Binding | 采样正确 |
| BIND-04 | CBV/SRV/UAV 组合 | Root Sig/Descriptor Table 正确 |
| BIND-05 | Global+Material+Command overrides | 覆写优先级保持 |
| BIND-06 | Bindless update/release/reuse | Fence 安全，无旧数据污染 |
| BIND-07 | Compute/Graphics 使用相同布局 | 无错误 root switching |
| BIND-08 | DXR/ImGui/外部资源绑定 | 原场景功能不回归 |
| BIND-09 | 多线程 Descriptor 创建/回收 | 生命周期正确，性能可控 |
| BIND-10 | 1k+ Draw 的绑定性能 | 与 M0 基线对比在冻结阈值内 |

## Acceptance Criteria

- [ ] BIND-01..10 通过且保留 Shader/Material 旧 API Wrapper。
- [ ] 反射校验与错误报告可用；GPU in-flight 资源/descriptor 强引用/代数不出错。
- [ ] 绑定 CPU 时间、Cache Hit、Descriptor 分配数据留档。

## Progress

执行者在 `progress.md` 记录 T10.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

如果 Shader ABI 使用 space8 Bindless 数组，不要为“跨 API 整洁”擅自修改寄存器约定；未来映射在 backend 处理。

## Surprises & Discoveries

Native descriptors 的外部 interop 用例可能无法完全无视平台；保留有约束的 Escape Hatch。

## Known Follow-ups

M11 可在不重写旧 Shader 资产体系的前提下创建 PipelineDesc。

## Outcomes

此文档编写时**未实施代码、未跑测试**。阶段结束后由执行者在 `progress.md` 填写实测 Outcome、回退策略与后续影响。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T10.x。所有 Acceptance Criteria 满足后将 M10 标记 PASSED，才允许进入 M11。
