# M10 — Binding Layout / Binding Set / Bindless Integration

> 状态：PASSED（2026-11-02，D079） | 前置门禁：M9 PASSED | 本轮只执行M10 | 实现1be19854，最终83C5 DLL；关键正确性D075，性能D036；实测见progress.md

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

实际交付还包括 `RHI/Types/Binding.h`、`Render/{CoreType,MaterialDrawState,ShaderArtifact}`接缝、M9 Texture/Buffer view查询、`Test/RhiBinding*`、三个分析器及汇总入口；RootSignaturePool复用原实现未改。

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

- [x] BIND-01..09与BIND-10关键正确性/有界性通过，保留Shader/Material旧API Wrapper；完整性能比较按D036未重跑，不标为实测PASS。
- [x] 反射/实际root blob校验、明确错误报告、in-flight资源/descriptor强引用与代数通过Debug/GBV及真实Fence验证。
- [x] 1025实际Draw的CPU观测、Cache Hit与Descriptor分配数据留档；原冻结性能阈值/FAIL不变。

## Progress

执行者在 `progress.md` 记录 T10.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

如果 Shader ABI 使用 space8 Bindless 数组，不要为“跨 API 整洁”擅自修改寄存器约定；未来映射在 backend 处理。

- 2026-11-01：公共 `RHI/Types/Binding.h` 表达 register namespace、space、stage、type、count 与 push constant 字节范围；ShaderPropertyId 仍只负责高层命名。原 RootSignaturePool 的完整 blob 比较/缓存继续使用。
- 旧 Material/Compute/Global 快照与 native Command 的 M1/M9 retain/Fence 继续拥有在途资源；typed BindingSet 仅为录制期间不可变的调用方数据，录制后 native Command 捕获精确资源与 descriptor，不创建独立 set registry 或每 draw root signature。
- 保持 space8 texture / space9 buffer / space11 sampler 的 ABI。共享表的 typed value 表示一个 immutable publication（SamplerHandle 表示已有 sampler palette），不展开复制整张表。Bindless 的资源状态仍由调用者显式声明。
- 普通资源数组、stage-disjoint register alias 和非固定 static sampler 不适配到不完整的旧单 descriptor 路径，明确拒绝；公共类型仍可描述合法数组。新增字段进入 Shader Artifact schema/ABI，旧缓存失效并重新编译，既有 HLSL 寄存器与 native root blob 保持兼容。

## Surprises & Discoveries

Native descriptors 的外部 interop 用例可能无法完全无视平台；保留有约束的 Escape Hatch。

- T10.1 实际调用审计见 `binding_compatibility.csv`；这是静态 HLSL 声明清单，最终 visibility/优化后存在性/隐式 slot 以 compiled reflection 为准。
- 旧资源 `_array_size` 是 cbuffer 成员数组字段，不能用作 descriptor count；新增独立 count。DXR library 暂采用保守 ray stage mask，未宣称精确逐 entry visibility。
- 反射原按名字 insert 会丢失跨阶段冲突；GS reflection 已取得但未送入公共资源合并；graphics UAV texture 的 range 原误映射为 SRV。这些作为本阶段接线修复并单独验证。

## Known Follow-ups

M11 可在不重写旧 Shader 资产体系的前提下创建 PipelineDesc。

## Outcomes

M10 PASSED，实现`1be19854`，最终Engine83C5CABF。CPU149、Binding Debug/GBV各133/7GPU、PS UAV19/3GPU、真实mixed-library28、八项生产用例、Debug/Player/cook、实际Editor严格M0黄金图与真实RenderThread DXR/Compute/DXR12帧通过；9文件精确恢复、任务进程0，严格summary无失败。证据、版本边界和回退点见progress.md；性能D036保留，本轮未进入M11。

## Resume Protocol

本轮M10已关闭；无新代码/失败不重跑。下一次新实施指令才从`README.md → progress.md → M11 → 明确依赖`恢复，保留本轮canonical布局、owner/Fence、Shader ABI与早期失败证据，不自动进入下一阶段。
