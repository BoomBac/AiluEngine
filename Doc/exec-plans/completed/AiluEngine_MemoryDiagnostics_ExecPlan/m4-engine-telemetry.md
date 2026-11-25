# M4 — Engine Telemetry & Semantic Inventory

## Purpose / Scope

让外部诊断获得 OS/Heap/ETW 无法直接表达的业务语义：哪个资源、哪个 owner、真实容量/使用量、当前生命周期。以最少代码改动补齐 Engine read-only telemetry；不修改分配/同步策略，不在本阶段开发复杂 UI。

## Architecture Constraints

- 复用现有 `MemoryDebugService`、`Allocator`、`GpuResourceRegistry`、RHI/Pool stats、ResourceMgr 和已有 Automation；不创建新的资源 owner 或 native 对象映射生命周期系统。避免跨模块反向 include 依赖。
- Windows/DX12 API 统计在既有平台/RHI 实现中完成；公共统计结构不直接暴露 D3D12/DXGI 类型或要求上层访问 native device。
- L0 默认 1 Hz（可配置、限频），仅读取轻量计数器；L1 详细清单显式请求，按实际 owner 的线程/安全点采集；不每帧遍历全量资源/调用栈，不使用全局 new hook。
- 不额外持有 Ref/ComPtr 跨帧以延长资源生命周期；不从 Automation 主线程直接遍历正在修改的 render-thread 容器。不增加每次分配/释放的重锁或日志；先复用现有统计与只读安全点，必要新增 counter 必须明确线程归属和测量成本。

## Implementation

### T4.1 统计结构与最小聚合

在合适的公共/诊断位置新增普通 DTO（不强制文件名），字段口径单独文档化。示例：

```cpp
struct MemoryPoolStats
{
    u64 _used_bytes = 0u;
    u64 _cached_bytes = 0u;
    u64 _pending_release_bytes = 0u;
    u64 _capacity_bytes = 0u;
    u64 _peak_used_bytes = 0u;
    u32 _resource_count = 0u;
};
```

这是推荐字段，不要求所有池满足 `used + cached + pending = capacity`，只有确实互斥且覆盖完整时才声明恒等式。不可获得的字段使用 availability bit/optional 或外层 metadata 表达 null，默认初始化零不代表实际观测。分别记录 physical backing/committed/allocated/logical/used/peak 的含义。

- Process：复用 `Test/E2eFrameCapture` 的采样方法或平台实现，记录 WorkingSet、PrivateUsage；不要从 GPU metrics 推算进程私有提交。
- Allocator：复用 global Requested/Reserved、Page count、Arena/Tag（仅在支持时）、active count/peak。当前详细 `_allocations` 受 `_DEBUG` 控制，Release 缺详细记录必须标 unavailable，不能显示为 0 个 live。Reserved 的 CRT backing/元数据限制写明。
- DXGI：复用 D3DContext local/non-local CurrentUsage/Budget；记录 adapter LUID、node、时间。GPU logical resource bytes 不是 DXGI resident usage。
- `FrameAllocator` 复用 `TotalSize()/UsedSize()`，按 slot 及 allocator owner 统计；UploadBuffer 区分普通 Page Pool、Large Pages、Retire Pages、Readback，避免同一 shared Page 在多个容器中重复统计；RT/Frame Resource pool 区分 in-use、pending fence、cached。无现成字段则只读安全遍历或必要轻量 counter。

### T4.2 Resource Inventory

复用 `GpuResourceRegistry` 的 handle/generation 和现有 native version/owner 名称。优先从已有 descriptor、命名及资源所有者取值，必要新增少量 metadata；未标记 owner 记 unknown，不反向添加全局 ownership。

建议输出每个 resource（或明确聚合记录）：

| 字段 | 语义 |
|---|---|
| resource_id + generation/native_version | 同进程内身份；重建、复用区分；跨运行 diff 用稳定语义 key 而非地址 |
| name/type/owner/asset_key | 业务语义；owner 不确定时 unknown |
| descriptor | buffer size/element count/stride、texture dims/format/mips/array/sample、usage/memory type |
| logical_bytes / native_allocation_bytes / used_bytes | 分开记录，可用性明确；不假设 logical=实际 heap backing |
| create_frame / last_used_frame / retire_fence / state | 可取得才记录，不为了诊断改变使用路径 |
| shared_backing_id / ownership | 区分 placed/shared/alias/external/imported/swapchain，防止 native 重复统计 |
| sample_frame / timestamp / evidence | 来源与时间边界 |

- 对 Buffer、Texture、RenderTarget、Upload/Readback 先覆盖主要路径；逻辑字节包含真实 mip、array/cube face、format block、sample（按实际 desc）。native allocation size 只使用已知 backend allocation info 或标 unavailable，不把估算值当真实 committed/resident。
- 优先记录资产 CPU Payload 的已知容器 `size/capacity`、纹理/Mesh/Shader CPU 副本及 owner；不要求为所有资产类型新增统计设施，不强制启用 CPU 副本。报告覆盖类型与未支持项。
- 按需要的安全点复制纯 DTO，尽快解除锁；大清单支持文件导出/分页、有限容量；不在持锁时序列化、写文件、符号化或跨线程阻塞。标记 `non_atomic` / frame alignment 范围，不承诺多线程世界的原子快照。

### T4.3 Lifetime markers / bounded telemetry

- 复用 Profiler/已有事件或 Automation case 的实际完成标记：engine ready、scene load/unload complete、asset import、shader compile、play/stop、resize、GPU fence/idle。只在诊断需要的路径记录，时间和 frame 真实可追溯；不增加通用 event bus。
- 审计现有 `MemoryDebugService` 的 `_saved_snapshots`（无界 push）及默认 0.2s/active allocation 采集；对本期新增/实际使用的诊断路径设置明确容量/刷新/按需详细模式，保存快照导出后不无限驻留。默认监控不复制所有 live allocations；保留原 AllocatorDebugPanel 功能，若需调整其行为仅限诊断开销与命名正确性（Live Allocations 非 Leaks）。
- 历史 ring buffer 有固定上限、可配置但限制范围；暂停/禁用/关闭时无后台全量采集。标记采集自身的耗时和记录数量。

### T4.4 Export and integration

使用现有 Automation 主线程调度/权限，或最小只读导出接口（M7 完成正式 agent schema）。目标：L0 `status` 可用时附加 engine stats，L1 `capture` 可请求 inventory 文件；外部 CLI 无连接时退回 OS-only 并标记 availability。记录 engine dump 与 VMMap 的真实采样区间；异步采集不能标 exact reconciliation。

## Validation / Acceptance Criteria

- [ ] 编译 Debug 和 Release/RelWithDebInfo（现有支持配置）；正常 Editor/E2E fixture 与既有 AllocatorDebugPanel 工作，未引入 RHI 类型泄漏或所有权变更。
- [ ] 真实空场景和小场景输出 Process/Allocator/DXGI/Pool/主要 Resource inventory；每个字段定义、统计域、可用性、时间和 evidence 清楚；普通 STL 分配未被错误宣称全覆盖。
- [ ] 选至少一个已知 Buffer（含 generation 更新）和 Texture（mip/array 或 cube），验证逻辑容量与 descriptor 一致；shared/imported 资源无重复 backing；一个 frame pool 的 Used/Capacity、pending fence 状态与既有 owner 可核验。
- [ ] 场景卸载/资源重建/resize/多帧 pending 状态测试无 D3D12 validation errors，诊断快照不会延长资源生命周期或改变同步路径；未完成 Fence 的资源不得冒充已释放。
- [ ] L0 历史和保存快照有上限，频繁采集/开关面板后无诊断自身无界增长；证明 L0 无全量遍历，L1 不在热路径做符号/序列化；开销实测留 M6 最终门禁。
- [ ] 不连接 Engine 时 L0/L1 外部功能仍能工作；Release 缺失详细项为 null + reason；M1–M3 测试继续 PASS。

交付：小型 DTO/采集接口、必要 counters/导出、统计口径说明、实际 inventory evidence、验证报告。所有发现的内存优化机会独立记录，不在本阶段实现。
