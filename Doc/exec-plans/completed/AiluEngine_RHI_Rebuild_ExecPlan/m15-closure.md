# M15 — Legacy API Removal, Full Regression & Freeze

2026-11-03 **性能补测完成：16轮有效，独立审查109/109 PASS；M0冻结比较113 PASS / 25 FAIL，FINAL-07实测FAIL，按D036延期优化。** 四组CPU/GPU队列耗时通过，descriptor/private commit及部分计数仍超限；见 [性能报告](performance_report.md)。本次没有生产优化，Engine/Editor不变，测试EXE修复独占捕获冲突后单独冻结。

> 状态：PASSED_KEY_CORRECTNESS（D114） | 计划COMPLETE | 本机关键门禁闭环，D036性能延期 | 2026-11-03

本轮按用户要求仅进行关键正确性验收；README D036 优先于本文及 archive 的旧性能阻塞表述。保留原门限、FAIL 与未测项，不将延期改写为实测通过。FINAL-02 的干净拉取构建、历史黄金证据可恢复性等缺口仍须明确记录，不以增量构建代替。

## Purpose

对前 15 个阶段进行最终封版，删除真正废弃的重复类型与兼容桥接、验证长期性能和生命周期，产生维护手册与最小可恢复基线。

## Scope

- 移除已证明无业务调用的 legacy interfaces、重复转换和 dead code。
- 全面编译/运行/资源压力/场景/性能/项目生成器测试。
- 冻结 Public RHI contract、Format/Resource/Sampler/View/Pipeline/Binding/Sync 参考文档与迁移映射。
- 原 M6 最终验收/性能 Gate 完成。

## Non-goals

不在封版阶段启动新功能、未来第二后端、PSO 缓存新算法或异步调度大规模优化；不为了“清洁”破坏旧资产序列化兼容。

## Architecture Constraints

- 删除必须遵循使用者全局 `rg` 审查、编译依赖图、反射/序列化检查，不能按“旧名字”直接删资产读取逻辑。
- 所有 RHI public header DX12 隔离检查需要在 CI 或可重复脚本自动运行。
- 原旧计划 Gate 的全部真实结果必须保留。
- 性能异常不以“架构大改难免”豁免；按 M0 测定阈值回归定位。
- 任何未完成兼容工作都必须单独登记并视其严重程度阻塞封版。

## Baseline

M0–M14 全部 PASSED、当前运行二轨 Adapter、历史接口仍有别名/兼容层；要求以调用点清单证明可删除。

## Target Outcome

公共 RHI Header 和 DX12 Backend 单向依赖；类型没有双份语义；所有行为按构建/单元/动态测试证据支持；历史资产可加载；性能回归与变更风险有汇总。

## Relevant Files

`Engine/Inc/RHI/Types`、`Engine/Inc/Render` 全部迁移相关头、`Engine/Inc/RHI/DX12`、`Engine/Src/RHI/DX12`、`Engine/Src/Render`、`Editor/`，`README.md`/`progress.md`/所有 `contracts/*.md`/`archive/m6-rendergraph-integration.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M15**；M14 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T15.1 遗留接口/生成器/资产处理
1. `rg` 旧 enum/old desc/old GetView/GraphicsContext 具体方法、Duplicate Type 定义；分类 remove/retain-as-asset-adapter/native interop。
2. 针对 `EALGFormat`/`SamplerDesc` 等历史存盘类型，保留迁移读取器；删除仅没有调用的“冗余纯转发”与魔法编号方法。
3. 运行自动反射代码生成和全项目 Editor/Player Build；确认 `.gen.*` 由生成器重建而非手工补丁。

### T15.2 架构静态检查
1. 公共 RHI Header 禁止 DXGI/D3D12 include，除受控 native interop 入口外 Render 普通代码不 include DX12。
2. 所有 Create/Normalize/Validate/Hash/Equal/Retire/ErrCode 接口的类型 owner 唯一；核查 Enum 值不依赖 DX12。
3. 清点 class/virtual method、缓存和内存开销变化，解释新增抽象是否必要。

### T15.3 全量运行与性能对比
1. 原 M0–M4、FMT/SMP/TEX/BUF/VIEW/BIND/PSO/SYNC/DEV/RG 所有 Gate 复跑，自动测试与黄金图结果汇总。
2. 全量 DX12 Debug Layer 与 GPU Validation；渲染复杂场景、关闭/打开编辑器、多个窗口反复创建销毁、长时多 Pass/Buffer/Descriptor 压力。
3. CPU render thread、GPU frame、Descriptor allocations、PSO hit、Memory/Fence/Barrier metrics 与 M0 基线横向对比。

### T15.4 封版交付
1. 更新 `README.md` Target Outcome 完成度及所有 Contract 版本/Decision Log。
2. 生成 `migration_summary.md`（旧→新 API、拆除的类型、无法迁移的 Adapter）、`performance_report.md` 与最终 `ValidationReport`。
3. 文档或代码缺口以明确 Known Follow-ups 记录；要求所有阻塞项闭环再批准 COMPLETE。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| FINAL-01 | 全部新增/原有 Gate | 实际 PASS + 可查询证据 |
| FINAL-02 | 干净拉取全量 Build | 无缓存依赖、无隐藏本地步骤 |
| FINAL-03 | 公共头独立编译且无 DX12 引用 | 可跨平台包含（无需新 backend） |
| FINAL-04 | 旧 Shader/Texture/Material/Scene 资产 | 加载数据语义兼容 |
| FINAL-05 | 引擎运行/Editor/多窗口 GPU Stress | 无死锁/泄漏/资源复用错 |
| FINAL-06 | DX12 DebugLayer/GPU Validation | 无新增 Error/Warning 风险项解释 |
| FINAL-07 | 性能基线 3+ run 中位数比较 | 通过阶段冻结阈值 |
| FINAL-08 | 格式/采样器/资源/视图/管线类型唯一 owner | Duplicate 删除或明确资产 Adapter |
| FINAL-09 | 旧原计划 M5/M6 Gate 完全覆盖 | BND/RG 均留存运行证据 |
| FINAL-10 | 交接/断点恢复演练 | 新 Agent 只读 README/progress/当前文件能重现验证 |

## Acceptance Criteria

- [x] FINAL-01/02/03/04/05/06/08/09/10适用关键正确性通过；FINAL-07已补齐16轮采样，原M0比较25项FAIL，按D036延期优化，原阈值/FAIL保留。
- [x] 交付汇总、Build/Logs、版本/源快照、已知后续与保留原dirty的回滚边界；本轮未提交。
- [x] `progress.md`顶部D114写COMPLETE，计划归档；历史BLOCKED原样保留且明确为历史。

## Progress

执行者在 `progress.md` 记录 T15.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

“类型现代化”的唯一标准是职责清晰且验证完整，不允许只把枚举名称移动到新文件就判定目标达成。

## Surprises & Discoveries

PSO Artifact、旧 asset schema、外部 SDK 的历史兼容桥接可能必须永久保留；该类保留需要写明原因和测试。

## Known Follow-ups

未来 Vulkan 后端、Memory Defragmentation、Advanced Barrier 优化使用独立 ExecPlan，不与本轮封版混合。

## Outcomes

D114本机剩余关键验收闭环，计划COMPLETE。319项独立审查通过；真实光追/同源clean build/旧载荷/M0黄金/cooked Player/当前PIX与RDC回放和恢复均有证据。修复两处网格DrawMesh参数错误，保留原失败、性能延期及其他明确边界；详见ValidationReport和evidence/M15/rtx5070-validation.md。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T15.x。所有适用关键正确性 Acceptance Criteria 满足后将 M15 标记 PASSED / 计划 COMPLETE，并归档；本计划止于 M15，没有 M16。
