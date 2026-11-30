# M2 — Legacy Upload Page Migration

**目标**：让旧 `GpuResourceManager` / `GPUResourcePage` 使用 M1 算法，保留 ConstantBuffer 现有行为，并解决该分配路径中已确认的基本区间问题。不要在此阶段接入 GPU Heap。

**依赖**：M1 PASS + M0 `lifetime-audit.md`。关注 `Page.*`、`GPUResourceManager.*`、`D3DBuffer.cpp` 末尾的 `D3DConstantBuffer`、ConstantBuffer pool、实际 command ownership、`D3DContext::EndFrameImpl`。

## Implementation

### T2.1 消除算法重复

当前旧 `Page` 持有 `_id`, `_size`, `_available_num`, 两张 free map 与 `_stale_blocks`。迁移后以 `FreeRangeAllocator _ranges` 作为唯一 range source of truth；Page ID、native page storage、CPU/GPU mapped base、retirement 属于调用者。

优先 composition：若 M0 证明没有其他真实 `Page` 调用者，删除空壳 `Page` 文件/编译项，将必要兼容方法落在 `GPUResourcePage`；若仍有调用者，保留极薄 adapter（不保留独立 map 算法）。不强制迁移 `DescriptorPage`，不改 `UploadBuffer::Page` 的 linear allocator。

- 256 B CBV 对齐由调用方显式请求，不仅依赖全部 allocation size 恰好为 256 B 倍数。`size` 为原逻辑/物理约定，range capacity 与实际 native buffer width 一致。checked round-up，避免 `_size` 在 Page 构造后独立调整造成统计不一致。
- 修复旧 page pool 根据 `_available_num` 查找但遇碎片只尝试一次的问题。先过滤 compatible page，再用 `CanAllocate(size, alignment)` 验证连续空间并尝试其他 page，最后按需新建。少量 page 简单遍历即可，不需要复用旧多重 LUT；若保留 LUT，索引必须随 allocate/retire 更新，不能将 total free 当作 largest contiguous。
- 默认保留 2 MiB page 容量；超过默认容量的合法请求明确创建足够大、对齐后的 page 或按既有上层合法性限制返回清晰错误；不可创建无用 page 后再失败，不能循环创建。
- 不支持的 heap type 在分配前拒绝；不允许留下没有实际 backing 的 page。Native 创建、Map、metadata 插入任何失败均回滚。
- 所有 byte 计数使用 u64（修正 `ReleaseAllStaleBlock`/`ReleaseSpace` 的 u16/u32 截断）；`page_id` 若沿用窄类型须先检查耗尽，不允许 wrap。推荐稳定 heap/page ID 或稳定对象地址；禁止依赖 `_pages.reserve(10)` 保证永久地址稳定。
- Allocation handle 应是不可误重复归还的 ownership token，带真实 page/唯一 identity；move 后无效，失败为空。检查 CPU/GPU address offset、Map/Unmap 与 shutdown 顺序。
- 先检查实际并发入口；必要时在 page pool 的 mutation 边界加普通 mutex。不要新增到每次 CB bind 的分配器全局查询锁。

### T2.2 把区间归还与 GPU 安全点分开

这是旧 Page 的迁移，不是全面 ConstantBuffer 系统重写。保持现有数据版本/写入/FrameResource 策略；不要改变 `SetData` 调用方式。

`FreeRangeAllocator::Free` 只允许在 range 已证明可复用时调用。根据 M0 结果选择最小正确方案：

- 如果现有 CB owner（registry/frame slot/pool）已保证所有录制引用和实际 GPU 提交均安全完成，复用该边界并以真实 Fence 证据证明；可在该安全点直接归还 range。
- 若没有此保证，修复此路径：CB slice lease 必须随真实录制/packet/command owner 保活，提交成功后由既有 command completion 解除；取消/提交失败区分执行前与执行后。CPU owner 销毁与最后命令 owner 释放后才可归还。可复用已有 command retention 设施，并为 slice 添加精确 token；仅保活整个 mapped upload page 或裸 GPU VA 不足。
- 若使用 retire collection，必须以真实 completed/submitted Fence 判定；不能用 `Application::GetFrameCount` 或固定延迟 N 帧推断安全。不得仅给 `Free` 调用时读取 CPU fence 就认为未提交记录也安全。不得通过 FIFO 假定 retire fence 单调。
- Callback/destructor 不执行新的 GPU wait、不在持锁时释放可能回调的 native；失败路径不能把仍在执行的 slice 立即交回。Shutdown 先 quiesce，沿现有 drain，后释放 page；device removed 不当作 completed。

验收中如果确实发现需要超出本次 scope 的 ConstantBuffer 数据版本重构，先记 BLOCKED 和最小复现，不擅自重写材质/常量缓冲架构。

### T2.3 保持旧行为与观测

既有 `D3DConstantBuffer::_alloc`、`NativeResource()`、`BindImpl`、`Reset()` 的用户可见语义不变；Legacy `ConstBufferPool`、根 CBV 地址与逻辑大小不变。修正错误统计不改变真实业务容量。日志采用聚合或 Debug 级别，不每次分配输出日志。

## Validation

| Case | 验收 |
|---|---|
| PAGE-01 | 多个 CB allocation 在同一 UPLOAD resource，GPU VA/CPU address/offset 正确，256 B 对齐，互不覆盖 |
| PAGE-02 | 制造碎片：某 page total free 足够但 largest range 不足，能选第二 page 或新 page；无异常失败 |
| PAGE-03 | exact fit、完整回收、超过 64 KiB 的回收统计、合法大请求、错误 heap type/OOM 不泄漏 |
| PAGE-04 | 反复新建/销毁 CB 与随机大小，页数受实际活跃上限约束；读写 guard bytes 验证邻居未污染 |
| PAGE-05 | 真实 QueueGate 阻塞 DIRECT：旧 slice 仍引用时请求同尺寸新 slice，不得复用；解除 gate、completion + owner release 后可复用；读回旧/新不同 sentinel |
| PAGE-06 | 先录 A 后销毁 CPU owner，之后才提交 A；另测取消不提交、逆序提交、失败前/后执行。有效旧记录数据不被篡改；实际复用安全 |
| PAGE-07 | 并发创建/回收（仅实际支持的线程模型），完整 shutdown/init；无 race、double-free、heap/live-range 泄漏 |

复用 `BUFFER-POOL`、`BUFFER-DYNAMIC`、`BUFFER-READBACK`、`CMD-WORKER`、`STATE-SUBMIT-FAILURE` 等 M0 已确认相关 case，真实 GPU 数值 oracle + Debug Layer，适用处 GBV。测试 hook 只用于验证，不能改变生产 fence 行为。若已有 CB slice 保护足够，PAGE-05/06 仍需运行。

## Acceptance Criteria (Gate M2)

- [x] 旧 Page 算法只存在于 FreeRangeAllocator，所有实际 Page 调用点已迁移；DescriptorPage 独立留待 follow-up。
- [x] 旧 CB 路径错误输入/碎片/大请求/宽计数修复，existing buffer 与 frame pool tests PASS。
- [x] 真实 QueueGate 与延迟提交用例证明 slice 只在安全点复用；没有新增按 frame 猜测 GPU 完成的路径。
- [x] 未改变 UploadBuffer linear allocator、RenderGraph、普通 Committed Factory、材质/CB 数据模型。
- [x] Debug 构建及适用 GPU validation PASS（按用户 Debug-only 指令，不再要求 Release）；记录证据和 checkpoint 后进入 M3。

## Actual outcome

**PASS (2026-12-01, authorized Debug-only configuration)**. See [m2-validation-report.md](m2-validation-report.md) and external M2/acceptance.json. Seven fresh native processes pass, including UPLOAD-PAGE normal+GBV, two independent384-word root-CBV oracles, real QueueGate/recording/submit-failure/shutdown lease checks and related buffer/worker regressions. No M3 Heap creation or production factory migration has started. Stage checkpoint is maintained in progress.md.
