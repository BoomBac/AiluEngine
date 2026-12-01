# AiluEngine — Free Range & GPU Physical Memory Allocator

> ExecPlan v1.1 · 2026-12-01 · M0–M5 COMPLETE — supported scope，见 validation-report.md / progress.md
> 交付方式：Codex 主代理依次实施 M0–M5；每个 Milestone 独立验收，禁止跳阶段。
> 本目录保留设计契约、各阶段证据及最终验收；当前实现以源码与 Doc/architecture 为准。

## Purpose

复用 AiluEngine 已有的双索引空闲区间算法，形成 API 无关的 `FreeRangeAllocator`，消除旧 Upload Page 的算法耦合；建立 DX12 GPU-only 资源的物理 Heap 分配基础设施。通过 `CreateHeap` + `CreatePlacedResource` 将兼容资源放入同一 Heap 的不同区间，并使区间的回收严格服从 Native Resource 与 GPU 提交的生命周期。

核心目标是获得可维护、可诊断、可扩展的基础设施，而不是追求某个场景的单次显存下降。实现全部委托 Agent；用户只需要掌握架构边界、所有权、分配/退役协议及验收结果。

## Scope

- 提取 `Page` 的 Best Fit、Offset/Size 双索引和相邻块合并，增加对齐、安全算术、分配合法性和统计。
- 迁移旧 `GPUResourcePage` / `GpuResourceManager` 的 ConstantBuffer 子分配路径，不改变其上传内存的数据模型；修复本次覆盖到的区间选择、截断和复用安全问题。
- DX12 Backend 内实现 GPU Heap Block、兼容类别、子分配、Dedicated/Committed 路径、空 Heap 缓存和预算感知策略。
- 接入普通 `EMemoryUsage::kGpuOnly` Buffer、非 RT/DS 普通 Texture 的生产创建路径（含 RHI Device 与对应 legacy wrappers）。现有临时资源池通过相同 Factory 间接受益；不改变池的 lease 协议。
- 验证 RT/DS Heap Class 的独立 Native fixture（含合法初始化），首版生产 RT/DS 与 MSAA 保持 Committed；不改变现有 Pass Load/Store/Clear 语义。
- 接入已有 Memory Diagnostics，覆盖 Heap、Allocation、Dedicated、retire、碎片及预算，交付真实 GPU 数值与压力测试。

## Non-goals

- 不实现 RenderGraph Lifetime Planner / Transient Aliasing、跨活跃资源共享 offset、内存搬迁或 Defragmentation。
- 不重构 Renderer、RenderPath、RenderGraph DAG、资源 Registry、DescriptorLifetime、Queue scheduler 或 public RHI Device API。
- 不将 `UploadBuffer::Page` 的线性分配替换为 Free List；不强制迁移 `DescriptorPage`；不改 ReadbackBufferPool、帧槽上传、DXR AS、OIDN/FSR/Streamline 等特殊资源策略。
- 不实现 Residency Manager、Evict/MakeResident、Sparse/Tiled Resource、Multi-GPU/Multi-queue 后端、Vulkan 后端或 D3D12MA 集成。
- 不把常量缓冲的持久化、材质跨帧复用、一般 CPU Allocator 改造混进本任务。

## Architecture Constraints

### 责任边界

```text
Render / Asset / RenderGraph
  └─ existing RHIDevice + wrappers + transient resource pools
      └─ DX12 Buffer / Texture Factory (validate native desc, preserve semantics)
          └─ D3DGpuMemoryAllocator (device-scoped, owned by D3DContext)
              ├─ compatible Heap Blocks (ID3D12Heap)
              │    └─ FreeRangeAllocator (integer range arithmetic only)
              ├─ allocation records / dedicated policy
              └─ retirement collector + telemetry

Legacy GpuResourceManager (upload buffer slices)
  └─ GPUResourcePage -> FreeRangeAllocator

Existing submission / recording retention / resource state tracker
  └─ native lifetime event + completed fence -> allocator retirement
```

- 公共 RHI `TextureDesc` / `BufferDesc`、资源 handle/generation、View/Descriptor、Bindless 发布、ResourceStateId 的语义不改变；DX12 SDK 类型不得进入公共 Core/RenderGraph API。
- `FreeRangeAllocator` 不知道 Page ID、CPU/GPU 指针、Heap 类型、Fence、frame、锁、资源对象；它仅管理 `[0, capacity)` 的半开区间。由调用方串行化访问。
- Backend Allocator 由 `D3DContext` 持有，设备初始化之后、普通资源创建之前可用，正常 shutdown 时在录制/提交和所有自有资源按现有协议 drain 后销毁；不另设全局单例。旧 `GpuResourceManager` 的现有单例仅作为兼容路径保留。
- 不允许资源状态或描述符强引用路径绕过 Allocation 安全性。一个逻辑 `GpuResource` 可能对应多个 Native Resource；分配身份必须跟随实际 Native 对象及其版本（例如 counter、多个 vertex stream、resize replacement），不可仅挂在逻辑 wrapper 上。
- 复用现有 DIRECT Queue、提交锁、提交成功后的 fence、`ID3DDestructionNotifier` 模式。Callback 不访问正在销毁的 native 对象，不访问裸 Context，不做 GPU 调用/等待、不释放 Heap、不分配内存；只发布预先分配的退役事件。
- Fence 完成只说明执行完成，不说明尚未提交的录制已经取消或所有 CPU 持有者都退出；回收必须同时满足 Native 对象无合法未来引用与实际已提交工作完成。不可将 frame index、CPU Ref 归零、PostSubmit、CommandList Close、Present 等同于 GPU completion。
- 首版采用 DX12 simple aliasing model：任何新 Placed Resource 在第一次 GPU 使用前正确激活；不能因为没有活跃区间重叠或旧资源 Fence 已完成就省略激活。RG 跨逻辑资源 aliasing 不是本任务。
- GPU 热路径不得新增每次 Draw/Dispatch 的 Heap 搜索、全局 Heap 锁或全局容器扫描；资源创建/退役可使用普通 mutex 和 map。不得通过每次分配/释放时 `WaitForGpu()` 获得正确性。

## Baseline

以下为 2026-11-30 通过 GitHub master 阅读到的源码情况（搜索索引快照 `34fc58931e60c8319943f78ff38a4d0e016ff35b`；执行时以工作区实际 HEAD 为准，M0 重新核对）：

- `Page` 使用 `std::map<u64, FreeBlockInfo>` 和 `std::multimap<u64, offset_iterator>`，已有 Best Fit、拆分与 Coalescing；没有 Alignment；exact fit 插入零长度 free node；`ReleaseAllStaleBlock()` 用 `u16` 累计字节数；释放缺乏完整验证。
- `GPUResourcePage : Page` 只实际创建 UPLOAD `ID3D12Resource`，由 `GpuResourceManager` 提供 2 MiB page 内部切片。`D3DConstantBuffer` 将尺寸向上对齐 256 B；旧 Page Pool 按 total free bytes 选择，未确保最大连续区间满足要求，也没有可靠的大请求/失败路径。回收使用应用帧数；外层是否已足够安全须审计并验证，不能直接移植到 GPU Heap。
- `DescriptorPage` 重复相同双索引算法，但其 descriptor generation 和生命周期规则已独立存在；本次不强制迁移。
- `CreateCommittedTexture` / `CreateCommittedBuffer` 是当前共用 Native Factory；`BuildTextureResourceDesc`、`BuildBufferResourceDesc` 已将描述符验证与转换独立。保持这些校验与错误语义。
- `D3DResource` 当前持有 COM + StateId；命令 `_barrier_resources`、`RetainResource(ID3D12Resource*)`、Texture View、readback/native callback 等可能只保留裸 COM 强引用。仅给 wrapper 增加 allocation member 不足以保证安全。
- `D3DQueueResourceStateTracker` 已用 `ID3DDestructionNotifier` + shared inbox + `CollectRetiredStates(completed, submitted)`，`D3DQueue.cpp` 已有逐列表 prelude 和成功 Signal 后 commit 的 overlay 协议。
- `FrameResourceManager`/RG 使用按描述匹配的池、帧槽与 Fence；现有 `MemoryTelemetryTypes` 已包含 `kPlaced`、`shared_backing_id`、DXGI local/non-local budget；`QueryNativeResourceBackingInfo` 目前以 native resource 指针作为 backing ID，不能正确解释共享 Heap 容量。

以上为计划编写时的源码快照；实际 M0 环境、测试、性能与限制见 baseline.md、m0-validation-report.md 和 progress.md。M0 是强制门槛。

## Target Outcome

1. 一份 Core 区间算法，被现有 Upload Page 与新 GPU Heap 共同使用；无需复制实现。
2. 相同设备、相同 compatible Heap Class 的普通 GPU-only 资源默认使用 Placed Resource（符合资格时）；独立路径明确可统计、可回归、可关闭。
3. 任何合法 live allocation 互不重叠、offset 对齐、Heap 容量守恒；销毁/替换/取消/早录晚提交/真实 GPU 阻塞期间无过早复用；所有失败路径回滚或显式 fail-stop。
4. 数值结果、资源描述、状态、View/Bindless、RG 输出与原基线一致；无 D3D12 Debug Layer ERROR/CORRUPTION、无新增 GBV 错误；清理后 allocation/block 数量有界。
5. 能由现有 memory.stats / memory.snapshot / editor 面板定位 Heap、range、owner、retiring、budget 和 fragmentation；有可核对的 A/B 数据而非主观性能判断。
6. 最终一份短架构说明（建议 2–4 页 Markdown）和可追溯验收报告；用户不必通读实现即可了解全部行为和已知限制。

## Relevant Files

| 路径（仓库相对） | 职责 / 操作 |
|---|---|
| `Engine/Inc/RHI/DX12/Page.h`, `Engine/Src/RHI/DX12/Page.cpp` | 提取纯区间算法，旧 Page 仅保留必要适配或删除无用层 |
| `Engine/Inc/RHI/DX12/GPUResourceManager.h`, `Engine/Src/RHI/DX12/GPUResourceManager.cpp` | 旧 UPLOAD page pool；M2 迁移与回收 |
| `Engine/Inc/Framework/Common/FreeRangeAllocator.h`, `Engine/Src/Framework/Common/FreeRangeAllocator.cpp` | 建议新增位置；若当前 Core 已有 Memory 目录，按现有组织调整，不引入新 subsystem |
| `Engine/Inc/RHI/DX12/DescriptorManager.h`, `Engine/Src/RHI/DX12/DescriptorManager.cpp`, `DescriptorLifetime.h` | 参考，不大改 |
| `Engine/Inc/RHI/DX12/D3DGpuMemoryAllocator.h`, `Engine/Src/RHI/DX12/D3DGpuMemoryAllocator.cpp` | 建议新增核心 Backend 文件；少拆文件 |
| `Engine/Src/RHI/DX12/D3D{Texture,Buffer}Factory.cpp` 及对应头文件 | 校验/desc/创建接缝 |
| `Engine/Src/RHI/DX12/D3DTexture.cpp`, `D3DDeviceTexture.cpp`, `D3DBuffer.cpp` | wrappers、版本、counter、legacy、D3DConstantBuffer |
| `Engine/Inc/RHI/DX12/D3DResource.h`, `D3DCommandBuffer.h`, `D3DResourceStateTracker.h`; 对应 cpp | 精确 native 身份、录制引用、激活与释放接缝 |
| `Engine/Src/RHI/DX12/D3DQueue.cpp`, `D3DQueueResourceStateTracker.cpp`, `D3DContext.cpp` 及对应头 | submission prelude、退役、Context 生命周期 |
| `Engine/Inc/Render/GpuResource.h`, `Engine/Src/Render/GpuResource.cpp`, `FrameResource.cpp`, `Engine/Inc/Render/ResourcePool.h` | 既有上层协议；尽量不改 |
| `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`, `Engine/Src/Framework/Common/MemoryDebugService.cpp`, `Editor/Src/Widgets/AllocatorDebugPanel.cpp` | 复用诊断设施 |
| `Test/RhiValidation.cpp`, `Test/RunRhiValidation.ps1`, `Test/RhiFramePoolValidation.h`, `Test/RhiStateLifetimeValidation.h`, `Test/RhiBufferDynamicValidation.h` 等 | 复用 QueueGate、fixtures、runner，注册新增 case |
| `Doc/architecture/rhi-dx12.md`, `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/state-lifetime-audit.md`, `.../evidence/M14/rg-contract.md` | 现有架构契约，新增说明不得与其冲突 |

路径以 M0 的实际仓库核对为准。旧测试 runner 与 CMake preset 先验证再使用；不虚构命令或测试结果。

## Milestones

| 阶段 | 文件 | 独立交付 / Gate |
|---|---|---|
| M0 | `m0-baseline-audit.md` | 调用点矩阵、生命周期审计、冻结基线；无生产逻辑改动 |
| M1 | `m1-free-range-allocator.md` | 纯 CPU Range Allocator + 随机 oracle，现有生产代码尚未迁移 |
| M2 | `m2-page-migration.md` | 旧 Upload Page 复用新算法，ConstantBuffer 测试及安全复用 |
| M3 | `m3-gpu-heap-allocator.md` | 独立 DX12 Heap allocator + GPU fixtures；生产仍走 Committed |
| M4 | `m4-rhi-integration-lifetime.md` | 先证明 Native lifetime/activation，再迁移 production Buffer/Texture，端到端数值测试 |
| M5 | `m5-diagnostics-stress.md` | 统计、预算、可视化、性能/压力、最终报告及架构说明 |

## Global Rules

**验证配置调整（用户 2026-11-30 指令）**：从 M2 当前工作起，本计划后续全程只使用 Debug；各 milestone 中原有 Release 构建/benchmark 要求由此规则覆盖。已完成的 M0/M1 Release 证据保留为历史实测，不重复执行。M5 性能采用同版本、同 Debug 配置的 committed/placed A/B，明确报告 Debug/validation 开销，不能据此声称优化构建吞吐收益。其他数值、生命周期、GBV、压力与阶段 Gate 不变。

- 每次只实施当前 Milestone；M0 → M1 → M2 → M3 → M4 → M5。只有全部硬性 Acceptance Criteria PASS 才能推进。Codex 可以自行推进，无需逐阶段等待用户批准；阻塞时停止阶段推进，保留证据。
- 不借机重写已有正确模块；所有额外架构决策先记 Decision Log。需扩大 Non-goals 时停止并提出方案；不要默认兼容多套旧实现。仅保留有真实调用者/测试价值的 Committed API。
- C++ 命名：局部变量小写下划线，成员 `_snake_case`，静态变量 `s_...`，常量 `kCamelCase`，类/结构体/函数 PascalCase；160 列格式，遵循仓库既有约束。避免无意义的模板、继承、manager 单例和层级。
- 新测试应独立复现问题并具备数值 oracle；先 RED 后 GREEN 的修复保留失败证据。不能仅凭成功创建资源、无崩溃、截图或 Debug Layer 无报错宣称 correctness。
- 实际 DX12 GPU 验收使用独立 runtime 和 fresh artifacts，保留命令、seed、设备/驱动、配置、commit、binary hash、日志、JSON、读回值；Debug Layer 贯穿 teardown。适用的 GBV 用例单独执行。GPU 不可用、基线失败或能力缺失明确 BLOCKED/NOT RUN，不能当 PASS。
- 不改全局测试阈值、不关闭 validation、不插入生产 WaitIdle、不扩大 resource usage、不隐藏 fallback、不吞 Device Removed。已知历史 GBV/驱动异常必须以独立原生对照复核；无法证明时保持阻塞或显式未验证，不把失败改成通过。
- 性能指标要求如实测量并记录；一般性能回退先分析并记录 follow-up，不以主观收益为验收。若出现无界增长、热路径新增全局锁/全量扫描、隐式等待、内存/生命周期失效，则属于硬性阻塞。
- 每阶段更新 `progress.md`、保存独立 commit/checkpoint（遵循本地仓库工作树规则，不覆盖他人改动），禁止自动推送或修改不相关文件。
- 在文档中区分 measured / expected / unsupported；只列真实实现覆盖率。最终不要求用户逐行 Review，必须提供可读的所有权与失败流程图、关键契约、风险和测试索引。

## Known Follow-ups

- 生产 RT/DS、MSAA、DXR、external/SDK 资源的扩展（由各自初始化/所有权契约决定）。
- DescriptorPage 复用 `FreeRangeAllocator`（须独立验证 generation/retire，不是本任务门槛）。
- RenderGraph Transient Aliasing Planner（跨生命周期共享物理区间）、Vulkan Backend、Defrag、Residency；不得提前实现。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes

动态状态统一维护在 [`progress.md`](progress.md)，各阶段细节只维护在对应 milestone 文件。不要复制大段实施细节到 progress。

## Resume Protocol

1. 恢复会话只读 `README.md` + `progress.md`，定位唯一 Current Milestone；只加载当前 `mX-*.md` 及所列源码。
2. 检查 HEAD、工作区状态、上一 Gate 和证据路径；若实际源码与计划快照有偏差，记录并以契约为准，不盲目覆盖。
3. 先复现现有问题/未完成测试，再继续 Next Step。每个有意义的子步骤更新 progress，确保 context compaction 后能恢复。
4. Gate 全部 PASS，写阶段 outcomes、commit 与证据链接；再将 Current Milestone 指向下一阶段。若 BLOCKED，记录可复现步骤、最小修复建议，不继续后续工作。
5. 最终阶段将 Outcomes 更新为完整摘要，附实现覆盖、未验证内容、已知限制、最终验收报告及短架构说明。不得把未实施任务标记完成。

## References

- [Microsoft: CreatePlacedResource（含 activation / initialization）](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-createplacedresource)
- [Microsoft: Memory Aliasing and Data Inheritance](https://learn.microsoft.com/en-us/windows/win32/direct3d12/memory-aliasing-and-data-inheritance)
- [Microsoft: GetResourceAllocationInfo](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getresourceallocationinfo%28uint_uint_constd3d12_resource_desc%29)
- [Microsoft: D3D12_HEAP_DESC](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_heap_desc)
- [Microsoft: ID3DDestructionNotifier](https://learn.microsoft.com/en-us/windows/win32/api/d3dcommon/nn-d3dcommon-id3ddestructionotifier)
- [Microsoft: Residency](https://learn.microsoft.com/en-us/windows/win32/direct3d12/residency)
