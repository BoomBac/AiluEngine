# 基础容器分配器适配层

## Purpose
为持久容器/共享指针提供带 Tag 的 HeapAllocator，为临时和帧内容器提供 Linear/Frame PMR 适配。

## Scope
独立适配头、MakeTaggedRef、ScratchScope::Resource、语义测试、简单性能对比及架构使用说明。

## Non-goals
不迁移业务容器，不改现有 Vector/Map/HashMap/MakeRef/MakeScope 默认行为，不接管全局 new/delete，不优化底层堆锁。

## Architecture Constraints
继续使用现有 Allocator/LinearAllocator/FrameAllocator；不增加全局状态。PMR 不拥有底层 allocator，不改变 frame-slot/fence 回收。
容器和所有 weak/shared 控制块须在 Allocator shutdown 前释放。临时容器先析构再 Rewind/Reset，资源对象活得比容器更久。

## Baseline
Vector/Map/HashMap/MakeRef 使用标准库默认分配器。Allocator.hpp 通过 CoreMinimal 包含 SmartPtr.h，存在反向包含循环风险。
LinearAllocator 和线程 scratch 已实现，FrameAllocator 持锁组合 LinearAllocator。工作区已有大量无关未提交更改，全部保留。

## Target Outcome
显式选择 Heap Tag 或 PMR 生命周期，无默认行为迁移，Debug 跟踪/优化构建基础统计正确，Engine/Editor/Player Debug 编译链接通过。

## Relevant Files
Engine/{Inc,Src}/Framework/Common/{MemoryTag,HeapAllocator,LinearMemoryResource,ScratchAllocator}；
Engine/Inc/Framework/Core/{SmartPtr.h,Containers/AllocatorContainers.h}；Engine/{Inc,Src}/Render/FrameMemoryResource；Test/AllocatorAdapters*。

## Milestones
M1（单个验收单元）：接口实现、独立 CPU Debug/优化配置正确性测试、性能对比、完整 build-debug、DLL 消费测试、文档和 diff 审核。

## Current Milestone
M1 已完成；Debug 编译和正确性验收通过，Release 实际切片诊断由用户后续指定。

## Progress
- 已读取用户附件、当前架构入口及 allocator/容器/智能指针/测试构建源码。
- 轻量 MemoryTag/HeapAllocator、五类 Heap/PMR 别名、MakeTaggedRef、两类 PMR resource 和 ScratchScope::Resource 已实现。
- 独立 CPU Debug 1711 检查、优化配置 1675 检查、ASAN 1675 检查均通过，零失败。
- C++17 独立适配头编译通过；编译期检查禁止引入 Allocator.hpp/CoreMinimal。MemoryTag 枚举顺序及名称映射与原实现一致。
- build-debug 完成 Engine/Editor 编译链接；显式补编 Player 及 Debug smoke 目标通过。
- 最终 CMake Debug 独立适配层 1711 检查、真实 Engine DLL 1710 检查、原有 LinearAllocator 11075 检查全部通过。
- 完成新增 C++/脚本的 160 列及 trailing whitespace 检查、相关 tracked diff --check 和源码审查；未迁移业务代码。

## Decision Log
- 2026-11-30 用户追加：先完成 Debug 编译，暂不采集全量性能数据；Release 效率诊断等用户选定切片后单独执行。已完成的小型 CPU 微基准仅保留作基础参考。
- 轻量 MemoryTag.h + 两个 DLL 转发函数避免 SmartPtr -> Allocator.hpp 循环依赖；转发无独立内存管理状态。
- FrameMemoryResource 放在 Render 层，Framework 不反向依赖 Render。
- PMR 资源按对象身份相等，禁止复制/移动。ScratchScope 持有独立资源身份。
- HeapAllocator 为无状态、同 Tag 可互换；跨 Tag 比较不相等。内存只分配不构造，失败转换为标准分配异常。

## Surprises & Discoveries
- 仓库引用的 Doc/exec-plans/TEMPLATE.md 不存在，按要求直接维护本文件。
- 底层 Allocator 的 alignment 元数据为 u16；适配层须在进入断言前拒绝不支持的 alignment，并记录限制。
- DLL smoke 首次宿主遗漏 LogMgr 初始化，并错误要求 Engine 模块存量分配为零；关闭 Allocator 时进入未初始化 logger 导致异常退出。
  重试确认 DLL 进入前已有 ObjectRegister（Object.cpp，344 bytes/1 allocation）。宿主补齐日志生命周期，并对照原始地址/尺寸集合和统计增量验证，
  最终完全回到同一基线。最小 DLL consumer 不拥有 Engine 全局 allocator 生命周期，不强行销毁该 registry；完整 allocator shutdown/无泄漏由独立 CPU fixture 验证。
  本项仅修正测试宿主，未修改生产代码。首次失败日志保留为 cmake-debug/AllocatorAdaptersDllSmoke-initial-failure.log。

## Validation
已通过：溢出/过对齐（256/8192）、五类 Heap 容器和 Tag/rebind、PMR 嵌套传播/复制移动/回收、shared/weak 控制块与构造异常、暖态无子分配堆记录、并发 Frame 入口。
Debug 记录验证和优化配置基础统计/Tag 事件验证均通过；1000 轮暖态嵌套 Scratch 容器无新增通用分配记录、无页增长，退出后回到 marker。
CPU 测试与 benchmark 产物写入 F:/AiluEngine/TestArtifacts/AllocatorAdapters_20261130/。

- 工程：`cmake --build --preset build-debug -- /m:4 /p:LinkIncremental=false`，退出 0，Engine/Editor 链接通过。
- 补编：`cmake --build --preset build-debug --target Player AllocatorAdaptersSmoke AllocatorAdaptersDllSmoke LinearAllocatorSmoke -- /m:4 /p:LinkIncremental=false`。
  Player 链接通过；宿主修正后仅重编两个适配层 smoke，均通过，原有 LinearAllocator 回归亦通过。未再次全量编译。
- 最终运行日志：`cmake-debug/AllocatorAdaptersSmoke.log`（1711/0）、`AllocatorAdaptersDllSmoke.log`（1710/0）、`LinearAllocatorSmoke.log`（11075/0）。
- 构建日志：build-debug.log、build-debug-smokes.log、build-debug-smokes-retry.log；C++17 检查：headers-cxx17/build.log。
- ASAN/优化配置正确性测试在用户追加 Debug 优先指示之前完成；之后仅运行 Debug 验证，未新增 Release 性能数据。

## Known Follow-ups
业务热点迁移留给独立任务；HeapAllocator 不承诺比 CRT 更快。PMR 元素若使用普通 std::string/vector，其内部存储不自动改用 PMR。
Release 切片选择与实际效率诊断由用户后续指定，本任务不扩展全量性能采样。

## Outcomes
接口及生命周期契约见 [memory-allocation.md](../../architecture/memory-allocation.md)。现有容器默认分配器和 MakeRef/MakeScope 未修改，业务迁移未启动。

### Optimized CPU microbenchmark
生产 allocator 源码直接编译，MSVC 14.50，`/O2 /MD /DNDEBUG`，无 Engine DLL/Profiler。七个样本，轮换六条路径的执行顺序；
每条路径预热 100 批。vector 每样本 4000 批，每批 reserve 后写入/读取 256 个 u64；hash 每样本 1000 批，每批 reserve、插入和查询 64 个 u32 键值。
每批都创建和销毁容器；Scratch 每批一个 scope，256 KiB 保留页。结果校验 checksum，统计采样与 CSV 输出在计时区间外。

| Path | Median ns/batch | Min–max ns/batch | 7 样本内通用 Allocator 分配次数 |
| --- | ---: | ---: | ---: |
| vector CRT | 590.150 | 530.925–784.375 | 不跟踪 CRT |
| vector HeapAllocator | 807.675 | 589.500–844.700 | 28000 |
| vector Scratch PMR | 517.000 | 458.350–544.500 | 0 |
| hash CRT | 6733.600 | 4424.300–7939.600 | 不跟踪 CRT |
| hash HeapAllocator | 15003.900 | 13758.100–18469.400 | 469000 |
| hash Scratch PMR | 842.900 | 794.900–1391.400 | 0 |

Scratch 两类暖态均无新增通用分配或页增长。vector 区间有重叠，不据小差异宣称稳定收益；hash 本例明显受益于批量回收。
HeapAllocator 保留全局锁、元数据和事件记录，本例慢于 CRT，符合覆盖率和归因目标。以上只代表固定小负载的 CPU 微基准，不能换算成 Editor 帧率。
CSV 的 CRT engine-allocation=0 表示未进入引擎分配器，绝非没有 CRT 分配；scratch_reserved_bytes 为共享测试 scratch 的保留容量，不是 CRT/Heap 内存占用。
原始七次结果见 `F:/AiluEngine/TestArtifacts/AllocatorAdapters_20261130/optimized/benchmark.csv`；构建、Debug/优化配置/ASAN 日志与其同目录树保存。
Debug 工程与 DLL 验证已通过。微基准仅为基础参考；按用户追加指示不扩展全量性能数据，也不宣称业务帧时间收益。

## Resume Protocol
M1 已完成并归档。读取本记录、Doc/architecture/memory-allocation.md 及当前源码；仅在用户指定后执行 Release 切片诊断或业务迁移。
