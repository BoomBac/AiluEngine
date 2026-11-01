# M8 — Buffer Descriptor, Memory & Upload/Readback

> 状态：PASSED（D061/D067） | 前置门禁：M7 PASSED（D060） | 当前文件只供 M8 执行 | 2026-11-01 验收关闭，M9未启动

## Purpose

统一 Buffer 的物理大小、用途、View 解释和 Memory 可见性，消除 Constant/Structured/Raw/Append 作为互斥底层资源类型的旧约束。

## Scope

- `RHI::BufferDesc` (u64 size + usage + memory) 与 `EBufferUsage/EMemoryUsage`。
- `GPUBuffer/VertexBuffer/IndexBuffer` 高层包装通过 RHI factory，底层尽量共享 buffer 类。
- Upload、Readback、Counter 资源及 Fence 生命周期。
- Buffer Pool canonicalization、size/offset/alignment 验证。

## Non-goals

不在此阶段彻底迁移 Shader bindings（M10）；不重写 VertexLayout（M11）；不自动实现完整 GPU Memory Allocator/Defrag。

## Architecture Constraints

- Buffer size 用 u64，不隐式乘法溢出；Mapped Pointer 与 coherent 行为只由 memory usage/设备决定。
- CBV offset/size 需 DX12 256-byte 约束，真实 Buffer size 与 padded allocation size 区分。
- Counter 是独立 Resource/State/Lease，而不是隐式篡改 Desc。
- Copy 的源/目的 usage、offset/size、CPU/GPU Fence 必须验证；默认 GPUOnly 不直接 Map。
- 将 “Structured/Raw/Typed” 作为 View 类型（M9），M8 暂以旧绑定兼容。

## Baseline

`BufferDesc` 混 `_target`、`_element_size`、`_is_create_srv`、`_is_create_uav`、`_is_readable`；常量 Buffer 默认可 UAV；DX12 创建依赖 `_target` 判 Heap，Counter 隐式追加；`Hasher<BufferDesc>` 的 P0 修复已在 M0 完成。详见 `contracts/resource-view-contract.md`。

## Target Outcome

RHI Buffer 无“VertexBuffer 子类”和“StructuredBuffer 子类”的物理差异，CPU Upload/Readback/GPULocal 生命周期明确；Copy 与 BufferView 解释分离；所有业务功能保持。

## Relevant Files

`Engine/Inc/Render/{Buffer.h,CommandBuffer.h,GpuResource.h,ResourcePool.h}`，`Engine/Inc/RHI/DX12/{D3DBuffer.h,UploadBuffer.h,D3DResource.h}` 与对应 `.cpp`；`contracts/resource-view-contract.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M8**；M7 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T8.1 完整 Buffer 访问审计
1. 枚举 `GPUBuffer::Create`、`VertexBuffer/IndexBuffer`、Constant、Structured、Raw、Append/Counter、Indirect、AS 资源创建及 `SetData/Readback` 路径。
2. 审计 `D3DGPUBuffer::UploadImpl` Heap 类型与描述变化；为每类创建矩阵记录 CPU/GPU 改动频率及 Readback 方法。
3. 确认 M0 Hash/Pool 修复没有覆盖 `_target`、Desc 等价的其他问题。

### T8.2 新 BufferDesc 与分配边界
1. 定义 `BufferDesc{_size, _usage, _memory}`；不强制 view stride/format 进入 ResourceDesc。
2. `ValidateBufferDesc` 按 caps 校验 Usage/Memory、Size、Constant alignment、Readback/Upload Map 规则。`size=0` 显式拒绝。
3. 定义 BufferResource 的 requested bytes / allocated bytes（CBV alignment）以及 `GpuAddress` 只能在后端/特定能力中使用。

### T8.3 Upload/Readback/Counter
1. GPUOnly 数据上传走已有 FrameUpload / Copy Buffer；长期 PersistentUpload 单独管理，不依赖 `Constant` 标记判 heap。
2. Readback 用 GPU Copy→Fence→Map；原 `ReadBackAsync` 的 callback 生命周期与任务完成条件不变。
3. Append/Consume 有显式 counter 子资源，Counter Resource 可按 Descriptor/Resource Lifetime 追踪；需要复制 counter 时明确 Barrier。

### T8.4 渐进迁移
1. 优先 `GPUBuffer` 创建通道，不动 Shader/Draw Binding 语义；逐条迁移 Vertex/Index/Constant/Storage/Indirect。
2. 清理只作用于 DX12 的目标位转换；旧 `_target` 保留兼容转换并输出弃用诊断。
3. 运行长时间上传/回读/异步 Copy 压测，排查持久资源释放与 GPU memory 峰值。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| BUF-01 | GPUOnly Vertex/Index 上传绘制 | 数据正确、无 CPU direct map |
| BUF-02 | 常量缓冲 1/255/256/257 bytes | 对齐、读写范围和真实大小正确 |
| BUF-03 | Structured stride 4/16/64/非对齐 | M9 View 迁移前后内容一致 |
| BUF-04 | Raw/Typed SRV/UAV | 格式与对齐校验，非法配置拒绝 |
| BUF-05 | Append/Consume counter reset/readback | counter 与主资源同步，数值正确 |
| BUF-06 | Indirect Draw/Dispatch | 参数布局与 GPU 执行数一致 |
| BUF-07 | Upload/Readback/GPUOnly memory | 映射/提交/完成后读数据正确 |
| BUF-08 | u64 size / 溢出 / 0 size | 不截断、不分配非法大小 |
| BUF-09 | GPU in-flight 大量更新与销毁 | Fence 正确、内存不泄漏 |
| BUF-10 | Buffer Pool hash collision/Equal | 资源规格正确、不复用错误 buffer |

## Acceptance Criteria

- [x] BUF-01..10 关键正确性通过：纯CPU222/119、native Debug/GBV各2136/160GPU、生产GBV与最终Resize增量49项；版本边界见progress。
- [x] BufferDesc 只关心物理资源、用途、内存；相同物理资源在native测试中解释为Typed/Raw/Structured/Counter view，旧包装默认views留M9，未抢跑完整View模型。
- [x] Counter/Fence/Upload 的内存与所有权证据齐全；最终单次Baseline3D实际Editor与M0 DDS payload逐字节一致，9文件恢复、任务进程退出；不声称全引擎无泄漏或完整性能通过。

## Progress

执行者在 `progress.md` 记录 T8.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

确认不同平台 `Uniform` 的对齐规则来自 caps；不能将 256 当成 public BufferDesc 的通用对齐。

## Surprises & Discoveries

Potential implicit counter/resource 状态耦合容易引入 Fence race，必须有 stress testcase 与状态追踪证据。

## Known Follow-ups

M9 完成精确 `BufferViewDesc`；后续 Device Memory allocator 不在本轮。

## Outcomes

2026-11-01 **M8 PASSED**，实现 `b4c540ff`。T8.1–T8.4与BUF-01..10关键正确性闭环；CpuUpload command-local版本、显式Readback lease、Constant frame-slot Fence、DrawIndexed ABI及动态重建均有实际GPU证据。
最终审查修复pending Index Resize容量越界（暂存区分配完整新容量），对应delta-dynamic-gbv49项；最终完整Debug/Player、单次Editor/M0黄金图与恢复通过。原九项矩阵与最终一行生产delta版本边界由严格汇总器验证，不重标旧证据。
性能仍按D036/D061延期。回退生产实现时revert本提交并保留验收记录和F盘证据；本轮不进入M9，详细结果、限制和恢复入口见progress。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T8.x。所有 Acceptance Criteria 满足后将 M8 标记 PASSED，才允许进入 M9。
