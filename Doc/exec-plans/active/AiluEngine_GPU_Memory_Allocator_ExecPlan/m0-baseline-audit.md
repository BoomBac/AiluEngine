# M0 — Baseline & Allocation / Lifetime Audit

**目标**：建立可执行的基线、资源创建覆盖矩阵与真实生命周期地图，避免在实现过程中猜测所有权。此阶段不改变生产分配或渲染逻辑。

**前置**：README 全部 Architecture Constraints。当前 HEAD 可能晚于计划审计快照，需记录差异。

## Tasks

### T0.1 冻结工作区和测试环境

- [x] 记录 HEAD、branch、未提交变更、构建 preset、SDK、Agility/Debug Layer/GBV 支持、adapter 名称/LUID/驱动、RHI heap tier、UMA、预算采样方式；不得回滚用户改动。
- [x] 检查 `Test/RhiValidation.cpp`、`Test/RunRhiValidation.ps1`、CMake 测试 target、已有 Automation 内存命令；记录可执行的准确命令。
- [x] 创建 fresh `TestArtifacts/GpuMemoryAllocator/<run-id>/M0/`（可按仓库惯例设外部路径），保存环境和日志。固定基线场景、分辨率、编辑器/Player 配置、帧数、随机 seed、线程模式；之后 A/B 使用相同环境。

### T0.2 资源创建路径矩阵

审计 `CreateCommittedResource`、`CreatePlacedResource`、`CreateReservedResource`、`CreateHeap`、`CreateCommittedBuffer/Texture`、`GetBuffer`、外部/第三方资源导入、RHI 与 legacy wrapper、直接 COM 输出地址等调用。排除第三方库内部源码时，仍注明实际 interop 边界。

输出 `creation-coverage.md`，每条包含：调用点、资源/Native 子对象类型、heap type/flags、初态、是否可映射、optimized clear、owner、记录/提交路径、是否纳入 M4、排除原因、现有测试。至少覆盖：

| 路径 | 预期处理 |
|---|---|
| 普通 GPU-only Buffer：storage、vertex、index、indirect、counter | M4 纳入；验证每个 native 对象的独立身份 |
| 2D/3D/Cube/array 普通 Texture 与 `D3DDeviceTexture` | M4 纳入；保留完整描述符与上传/视图语义 |
| 普通 RG transient Buffer/非 RTDS Texture | Factory 间接受益，保持原 Pool lease |
| RTDS、MSAA | Native fixture M3；生产 Committed，明确原因 |
| `GpuResourceManager` / `D3DConstantBuffer` | M2：UPLOAD 大 buffer 的逻辑切片，而非 `CreatePlacedResource` |
| `UploadBuffer::Page`、CPU upload version、readback | 不迁移，只回归 |
| DXR AS/scratch 特殊直接分配、swapchain、OIDN shared、FSR/Streamline external | 保持原有策略，列明 owner/同步协议 |
| 原生工具/测试 fixture 的 committed 函数 | 保留真实对照；不因覆盖率强行迁移 |

检查新增资源是否有独立 `StateId`；同一 wrapper 的多 native/重建版本分别记录。不得以高层 `GpuResource` 数量代替实际 native allocation 数量。

### T0.3 生命周期与调用链审计

输出 `lifetime-audit.md`，画出三条链：

1. 旧 CB slice：创建 → CPU 写入 → 记录 GPU VA → pending recording → submit → fence completion → owner 销毁 → range 归还。逐一检查 `D3DConstantBuffer` / `ConstBufferPool` / frame slot / root CBV / Registry。父 `ID3D12Resource` 存活不能证明其中的某个 CB slice 可安全复用。找出现有 lease/owner 或所缺的最小接缝。
2. 新 Placed Native Resource：创建/失败 → publication → recording references → submission → destruction callback → retire → completed fence → range 归还。审计所有复制、move、reset、GetAddressOf、裸 COM retain、view/cache、bindless/ImGui、callback/readback、资源版本重建及 shutdown 路径。
3. 首次 GPU 使用：追踪 `D3DResourceStateTracker`、`D3DQueueResourceStateTracker::ResolveInitialBarriers`、`D3DContext::SubmitCommandBuffersImpl`、`RetainResource`、raw native callback。明确哪些路径保证出现在状态表，哪些只出现在 COM retention 或需显式声明。不得假设每个资源都走 `RequireState`。

将每个引用持有路径列为表格：持有者、实际 native / slice identity、建立时机、取消/提交失败/成功/完成时机、释放时机、现有保护、M2/M4 改动建议。参考现有 `state-lifetime-audit.md` 与 `QueueGate` fixtures。

标出锁顺序（submit mutex、descriptor mutex、allocator mutex、callback inbox），确认不会产生 allocator lock → submit lock 与 submit lock → allocator lock 的环。明确 execute 后 Signal 失败时当前提交器的 fail-stop 与保活行为；`GetCompletedValue()==UINT64_MAX` 属于 device removed，不是所有 fence 完成。

### T0.4 运行基线与 RED 证据

- [x] 构建现有 Debug/Release（如仓库使用 `build-debug` / `build-release`，先确认）。记录失败，不通过修改无关代码掩盖。
- [x] 优先运行现有 RHI smoke + `BUFFER-POOL`, `BUFFER-DYNAMIC`, `BUFFER-READBACK`, `TEXTURE-POOL`, `VIEW-INTEGRATION`, `STATE-CORRECTNESS`, `STATE-LIFETIME`, `STATE-SUBMIT-FAILURE`, `DESC-BINDLESS`, `RG-CONTRACT`, `RG-STATIC`, `CMD-RESIZE-STOP` 等实际存在且与修改相关的 case。记录具体 iterations、GBV 模式、返回码、数值 oracle、debug log。
- [x] 对旧 Page 的 exact fit、`u16` 回收字节截断、总空闲充足但连续空闲不足、大于默认 page 的请求，建立可运行 RED fixture 或可重复的源码级断言。不得称源码怀疑为已复现 GPU bug。
- [x] 冻结场景基线：至少一个普通 3D 场景及一个确定性 allocation churn fixture（若无，定义工作负载，M5 用同版本编译 committed 对照）。记录稳定帧、资源创建/销毁次数、逻辑/native bytes、DXGI local/non-local budget/usage、CPU create/submit/frame p50/p95、GPU frame p50/p95、GPU 数值/黄金图。至少 3 次可重复运行；不能用 Debug GPU Validation 性能代替 Release benchmark。
- [x] 区分真实 GPU 数据与 MemoryTelemetry 估算；当前 `_unique_native_backing_bytes` 不是可靠的物理驻留显存指标。

## Deliverables

- `baseline.md`：环境、HEAD、基线测试及 A/B 工作负载、测量规则。
- `creation-coverage.md`、`lifetime-audit.md`、基线日志/JSON/读回证据。
- 更新 `progress.md` 的 baseline、已确认缺陷、待解决风险、下一步。

## Acceptance Criteria (Gate M0)

- [x] 所有生产 Native 创建/特殊资源路径均有明确归属；未知路径列出并阻塞迁移，不允许猜测。
- [x] 旧 CB slice 与新 Native 生命周期分别追溯到实际 recording/submit/completion；区分 raw COM 与 wrapper。
- [x] 已验证测试入口、环境、基线证据和性能工作负载，基线关键功能通过或用户明确批准的限制已记录。
- [x] 无生产分配逻辑改动；无无关文件修改。进入 M1 前冻结上述文档和 checkpoint。

## Gate M0 actual outcome

**PASS (2026-11-30)**. See [m0-validation-report.md](m0-validation-report.md), [baseline.md](baseline.md), [creation-coverage.md](creation-coverage.md) and [lifetime-audit.md](lifetime-audit.md).

13 normal native cases +4 fresh GBV +scene generation, four CPU RED, independent Debug reference +3 optimized frame/create-probe processes, and3 complete static-memory inventory processes passed their scoped oracles. Actual GPU LUID0xFA10, native payload/Fence assertions and teardown evidence are retained. Exact image equivalence is not claimed across builds; existing diagnostic-only comparison and geometry/image-integrity policies are documented. Full churn A/B is defined here for M5 as permitted above. No production allocation strategy changed; only test tooling and an opt-in Editor test entry were added. Final explicit-file checkpoint is required before M1 implementation.
