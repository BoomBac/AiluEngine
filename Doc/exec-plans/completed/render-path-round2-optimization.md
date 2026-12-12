# Render Path Round-2 CPU Optimization Spec (Points 1–5)

> **定位说明**：本文档既是 `Doc/exec-plans/active/` 下的执行计划，也是**面向执行模型/轻量模型的严格实施规范**。每个 Milestone 都写明了准确的文件范围、结构体与函数签名、并发/所有权不变量、**禁止自由发挥的边界**，以及独立编译与测试验收命令。**必须按 M1 → M2 → M3 → M4 → M5 顺序逐项实施、逐项验证通过后再进入下一项。**

## Purpose

基于 `Editor.exe`（`Highcourt.almap`，`Release + AILU_ENABLE_PROFILING_SYMBOLS=ON` 实测 [report.md](file:///F:/AiluEngine/TestArtifacts/VSProfiler_Highcourt_20261211_2115/capture_release/analysis/report.md)）第二轮 CPU 剖析结果，系统性消除渲染路径剩余 5 块主要瓶颈：

1. **RHI Queue 提交与全局状态跟踪残留堆分配**（`SubmitCommandBuffersImpl` 临时 `std::unordered_set`、`D3DQueueResourceStateTracker` `std::unordered_map` 及 `D3DResourceStateTracker` `ComPtr` 拷贝）
2. **PSO 全局双锁与 25 次独立哈希**（`RuntimePsoKeyHash` + `FindRuntimeRequest` / `TryAcquireReady` 双重锁定查找）
3. **命令录制线程池锁、全局 `FrameAllocator` 锁与 `D3DTextureViewCache` 互斥锁**（`CommandPool` / `ParallelQueue` / `FrameAllocator` / `D3DTextureViewCache`）
4. **渲染前端绘制提交拷贝与引用计数抖动**（`Material::CaptureDrawState`、`PushMaterialState` 对 `_command_resources` / `_binding_owners` 的每 Draw 改写、`EmitQueuedDraws` `QueuedDrawBatch` 拷贝与 `GeometryBindingCache`）
5. **场景更新与视图准备中的静态物体重复计算与大块 `memcpy`**（`Scene::UpdateRenderTransforms` / `UpdateBounds`、`BuildScenePrimitives` 每帧 `MatrixInverse`、`PrepareViewLights` 全量 `CBufferPerSceneData` 拷贝）

## Global Rules & Forbidden Changes (严格边界)

执行模型必须遵守以下所有约束，**违反任一条即判失败**：

1. **默认构建与验证命令**：
   - 只能使用 `cmake --build --preset build-debug` 验证默认编译；**禁止使用** `cmake --build --preset build-develop`。
   - 临时测试日志、校验输出统一写入 `F:\AiluEngine\TestArtifacts\RenderRound2_<tag>\`，禁止污染仓库根目录或 `Editor\` 配置。
2. **禁止范围扩散**：
   - 禁止修改 `Engine/Ext/`。
   - 禁止修改 `*/generated/*.gen.h` / `*.gen.cpp`（如有头文件含反射标签，由正常 `build-debug` 触发 `AiluHeadTool` 自动生成）。
   - 禁止修改任何 `ASTRUCT()` / `APROPERTY()` 字段或 `.alasset` / `.almap` 序列化格式。
   - 禁止引入新的全局单例或隐式跨线程静态状态。
   - 禁止使用 `git reset` / `git checkout` 覆盖仓库已有无关改动。
3. **RHI 头文件隔离**：
   - 修改 `Engine/Inc/Render/*.h` 后必须运行 `python Test/CheckRhiPublicHeaders.py`，确保改动头文件不引入 `RHI/DX12/*` 或 `<d3d12.h>` 依赖（既有 `.cpp` 项 `RayTracingShader.cpp`、`Shader.cpp` 的 2 个 legacy error 外不得新增任何错误）。

## Relevant Files

- **M1 (DX12 Queue / StateTracker)**:
  - `Engine/Inc/RHI/DX12/D3DContext.h`
  - `Engine/Src/RHI/DX12/D3DQueue.cpp`
  - `Engine/Inc/RHI/DX12/D3DQueueResourceStateTracker.h`
  - `Engine/Src/RHI/DX12/D3DQueueResourceStateTracker.cpp`
- **M2 (PSO Lookup & Hashing)**:
  - `Engine/Inc/Render/GraphicsPipelineStateObject.h`
  - `Engine/Src/Render/GraphicsPipelineStateObject.cpp`
- **M3 (Command Recording Pool / FrameAllocator / TextureViewCache)**:
  - `Engine/Inc/Render/GfxCommand.h`
  - `Engine/Src/Render/GfxCommand.cpp`
  - `Engine/Inc/Render/FrameAllocator.h`
  - `Engine/Src/Render/FrameAllocator.cpp`
  - `Engine/Inc/RHI/DX12/D3DTextureView.h`
  - `Engine/Src/RHI/DX12/D3DTextureView.cpp`
- **M4 (DrawSubmission / CommandBuffer / Material Frontend)**:
  - `Engine/Src/Render/DrawSubmission.cpp`
  - `Engine/Inc/Render/Material.h`
  - `Engine/Src/Render/Material.cpp`
  - `Engine/Src/Render/CommandBuffer.cpp`
- **M5 (Scene Transforms / Bounds / SceneRenderPreparation)**:
  - `Engine/Inc/Scene/Component.h`
  - `Engine/Src/Scene/Scene.cpp`
  - `Engine/Src/Render/SceneRenderPreparation.cpp`

---

## Milestone 1: RHI Queue 提交与状态跟踪去堆分配

### 热点依据
- `D3DQueue.cpp:131` `SubmitCommandBuffersImpl` 每次提交创建临时 `std::unordered_set<ID3D12Resource*> seen_native_resources` -> `RtlpLowFragHeapAllocFromContext` `456` 样本 + `RtlFreeHeap` `260` 样本。
- `D3DQueueResourceStateTracker::GetOrCreateState` -> `std::unordered_map<ResourceStateId, ResourceState>` 节点分配 `387` 样本 + `xhash` `411` 样本，`ResolveInitialBarriers` 包含耗时 `2,242`（`4.2%`）。

### 精确改动规格

#### 1.1 `D3DCommandQueue` 复用提交期原生资源去重表
- **位置**：`Engine/Inc/RHI/DX12/D3DContext.h`（`D3DCommandQueue` 私有成员，紧邻 `_command_submit_mtx` / `_queue_state_tracker`）与 `Engine/Src/RHI/DX12/D3DQueue.cpp:131`。
- **实现方式**：
  1. 在 `D3DContext.h` 的 `D3DCommandQueue` 中增加私有成员（受已有 `_command_submit_mtx` 保护）：
     - 轻量容量保留开放定址指针集 `struct FlatNativeResourceSet`（参考 `Engine/Src/Render/CommandBuffer.cpp:54-132` 的 `FlatPointerSet`），或复用同构实现：
       - `Vector<ID3D12Resource *> _slots;`（初始空，首次使用分配 256 槽位，load factor > 65% 时 `2x` rehash）
       - `Vector<u32> _active_indices;` 或 epoch 标记数组（推荐 epoch 标记 `struct Slot { u32 _epoch = 0u; ID3D12Resource *_ptr = nullptr; };`，这样 `Reset()` 只需 `++_epoch`，只有 `_epoch == UINT32_MAX` 时才 `std::fill` 清零，达到 **O(1) 清空且零堆分配**）。
       - 哈希函数：`const u64 x = (reinterpret_cast<uintptr_t>(ptr) >> 4u) * 0x9E3779B97F4A7C15ull; return static_cast<size_t>(x ^ (x >> 32u));`
     - 成员变量：`FlatNativeResourceSet _submit_seen_native_resources;` 和 `Vector<GpuActivationUse> _submit_memory_uses;`。
  2. 在 `D3DQueue.cpp:128-148`：
     - 用 `_submit_memory_uses.clear()`（保留容量）和 `_submit_seen_native_resources.Reset()` 替代局部变量 `Vector<GpuActivationUse> memory_uses` 和 `std::unordered_set<ID3D12Resource *> seen_native_resources`。
     - 向 `_gpu_memory_allocator->PrepareActivationPlan(_submit_memory_uses, activation_plan)` 传参保持不变。

#### 1.2 `D3DQueueResourceStateTracker` 扁平化（替代 `std::unordered_map`）
- **位置**：`Engine/Inc/RHI/DX12/D3DQueueResourceStateTracker.h` & `Engine/Src/RHI/DX12/D3DQueueResourceStateTracker.cpp`。
- **实现方式**：
  1. **不改变外部调用接口签名（except `StateMap` 接口兼容封装）**：
     - 观察所有 `States()` 调用点（`D3DContext.h:138, 146` 和 `D3DQueue.cpp:264` 以及 `Test/` 中可能的 `D3DQueueResourceStateTracker` 测试）：主要调用 `.size()`, `.contains(id)`, `.find(id)`, `range-based for`（`for (const auto &[id, state] : tracker.States())`），以及 `#if defined(_DEBUG) void SetValidationStates(StateMap)`。
     - 先用 `Select-String -Path 'Test\*.cpp','Test\*.h','Engine\**\*.cpp','Engine\**\*.h' -Pattern 'QueueResourceStateTracker|SetValidationStates|\.States\(\)'` 检查全部调用点！
  2. 定义 `FlatQueueStateMap`（或作为 `D3DQueueResourceStateTracker::StateMap` 类型，替代 `std::unordered_map`）：
     - 内部存储：`Vector<Slot> _slots;` + `Vector<u32> _active_indices;` + `u32 _epoch = 1u;`（或 tombstone `_state_bits: kEmpty(0) / kOccupied(1) / kTombstone(2)` 因为 Queue 持久表支持 `CollectRetiredStates` 单项删除！**关键不变量：Queue 持久表有单独 `erase(id)`，必须使用 2-bit 状态标记 `Empty / Occupied / Tombstone` 并在 tombstone 过多时按需 rehash，不能只靠 epoch！**）。
     - `struct Slot { u8 _tag = 0u; u32 _active_pos = 0u; ResourceStateId _key{}; ResourceState _value; };`
     - `_active_indices` 存储当前活跃槽位下标（`erase` 时用 swap-with-back 更新被换过来槽位的 `_active_pos`，保证遍历与 `.size()` 严格 O(活跃数) 且仅访问活跃槽位）。
     - **Overlay 特别优化**：`CreateOverlay()` 返回的 Overlay 实例在每次 `SubmitCommandBuffersImpl` 期间短暂存活，可从 `D3DCommandQueue` 复用一个成员 Overlay（如增加 `void ResetAsOverlay(D3DQueueResourceStateTracker *base)`，使用 `_epoch` 清空，这样连每帧创建/销毁 Overlay 的堆分配都为零！）；若保留 `CreateOverlay()` 返回值形式，至少保证 Overlay 初始不预分配巨大容量（按 `64u` 起步），且 `PrepareCommit()` + `CommitPrepared()` 先按 `_base->_states.Reserve(_base->Size() + _new_state_count)` 扩容后再零分配 `noexcept` 移动合并，**严格保持原有“异常安全 + `CommitPrepared() noexcept`”契约**！
     - 为 `FlatQueueStateMap` 提供与 `D3DResourceStateTracker::StateView` 相同的轻量只读迭代器（`.begin()/.end()` 返回 `{key, value}` 引用结构体），以及 `.size()`, `.empty()`, `.contains(id)`, `.find(id)`（返回迭代器的兼容对象或 `StateEntry*`）。
  3. **`StateRetirementQueue::_registered`**：在 `D3DQueueResourceStateTracker.cpp:21` 中，`_registered` 只在资源首次注册/析构回调回收时触及，频率低，可保持 `std::unordered_set` 或同样改用带 tombstone 的扁平集；**禁止修改 `StateRetirementQueue::OnDestroyed` 的无锁/无 `ComPtr`/无 `submit_lock` 回调约束**（`D3DQueueResourceStateTracker.cpp:37`）。

### M1 禁止自由发挥边界
- 禁止更改 `NeedsBoundaryTransition` 注释里的完整状态转移语义（`D3DQueueResourceStateTracker.cpp:153-157`）。
- 禁止在 `CommitPrepared() noexcept` 内执行任何可能抛异常的内存分配；扩容/rehash 必须在 `PrepareCommit()` 内完成（允许 `PrepareCommit` 预留 `size + new_count` 使负载因子 < 0.7）。
- 禁止把 `_submit_seen_native_resources` 改为 `thread_local`（不同队列线程/调试验证可能同线程交叉调用）。

### M1 独立验收命令
```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation
python Test/CheckRhiPublicHeaders.py
F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiStateMappingSmoke.exe
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M1\STATE-CORRECTNESS -Case STATE-CORRECTNESS -Iterations 2 -Warmup 1
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M1\QUEUED-OWNERS -Case QUEUED-OWNERS -Iterations 2 -Warmup 1
```
（还需用 `Select-String` 检查并运行任何直接测 `QueueResourceStateTracker` 的 smoke 测试如 `RhiResourcePoolSmoke` 或其他 `*Smoke.exe`。）

---

## Milestone 2: PSO 查表双锁消除与 `RuntimePsoKeyHash` 紧凑化

### 热点依据
- `GraphicsPipelineStateObject.cpp:1089, 1109` 每次 PSO dirty 连续两次加锁 `GraphicsPipelineStateMgr::_pso_lock`（`FindRuntimeRequest` + `TryAcquireReady`），引发 `xhash:1137`（`500` 样本）、`std::shared_ptr<GraphicsPsoRequest>` 构造/析构（`212 + 99` 样本）与 `_pso_lock` 争用。
- `GraphicsPipelineStateObject.cpp:257-279` `RuntimePsoKeyHash::operator()` 对 25 个 `u64` 临时数组逐项做 `std::hash<u64>`。

### 精确改动规格

#### 2.1 `RuntimePsoKeyHash::operator()` 紧凑打包与单次 FNV-1a / WyHash 混洗
- **位置**：`Engine/Src/Render/GraphicsPipelineStateObject.cpp:257-279`。
- **实现方式**：
  1. 不要构造 `std::initializer_list<u64>`（`for (u64 value : {...})`）并调用 25 次 `std::hash<u64>{}(value)`。
  2. 将小整数与枚举位打包为几个 `u64`（确保全字段覆盖与 `RuntimePsoKey::operator==` 的全部比较字段一一对应，不能漏字段！）：
     - `word0 = key._snapshot_id`
     - `word1 = (u64(key._variant_hash) << 32) | (u64(key._pass_index) << 16) | (u64(static_cast<u8>(key._topology)) & 0xFFu)`
     - `word2`: 打包 `blend` 的 `_b_enable`、`_dst_alpha`、`_dst_color`、`_src_alpha`、`_src_color`、`_color_op`、`_alpha_op`、`_color_mask`（每个字段位宽先在头文件 `CoreType.h` 确认其枚举最大值，用移位打包，溢出高位另放一 word 或用 `u64` 分组）
     - `word3`: 打包 `raster` 与 `depth` 各小字段
     - `word4`: `u64(key._rt_state._color_rt_num) | (u64(key._rt_state._depth_rt) << 32)` + 循环 `_rt_state._color_rt[0.._color_rt_num-1]`（注意最多 `< 8u`）。
  3. 使用 inline `HashMix64`（SplitMix64 / Murmur3 finalizer：`x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL; x ^= x >> 27; x *= 0x94d049bb133111ebULL; x ^= x >> 31;`）逐 word 混洗，避免 `std::hash<u64>` 字节循环。
  4. 同时检查 `PsoKeyHash` 实现（同一文件中搜索 `PsoKeyHash`），若也用逐字节或 `initializer_list`，一并改用同款打包混洗。

#### 2.2 新增单锁 `TryAcquireRuntimePso` 联合 API + `CommandRecordingContext` Worker 本地缓存
- **位置**：`Engine/Inc/Render/GraphicsPipelineStateObject.h` & `Engine/Src/Render/GraphicsPipelineStateObject.cpp:281-288, 1085-1115`。
- **实现方式**：
  1. 保留现有 `FindRuntimeRequest` 与 `TryAcquireReady` 公共签名不动（确保外部测试与调用方兼容）。
  2. 在 `GraphicsPipelineStateMgr`（`friend class CommandRecordingContext;` 或 `public`）新增方法：
     ```cpp
     bool TryAcquireRuntimeReady(const RuntimePsoKey &key,
                                 Ref<const GraphicsPsoRequest> &out_request,
                                 Ref<GraphicsPipelineStateObject> &out_pso,
                                 PsoKey &out_pso_key);
     ```
     - 实现逻辑：**单次获取 `_pso_lock`**：
       1. 若 `_shutting_down`，清零输出并返回 `false`。
       2. 在 `_runtime_library.find(key)` 命中 `entry = it->second`：
          - `out_request = entry->_request; out_pso_key = entry->_key;`
          - 若 `entry->_status == EPsoStatus::kReady`：直接设 `out_pso = entry->_pso; return true;`（**仅 1 次锁，跳过 `_pso_library` 二次查找与 `CompleteEntry`!**）。
          - 若 `entry->_status == EPsoStatus::kPending` 且 `entry->_pso != nullptr`：先记下局部 `Ref<GraphicsPipelineStateObject> pending_pso = entry->_pso;` 释放锁，检查 `pending_pso->IsCompilationComplete()`；未完成返回 `false`；已完成则只调 `CompleteEntry(entry, false)` 并在之后再读。
       3. 未命中返回 `false`（走原有 `BuildRequest` + `RegisterRuntimeRequest` + `CreatePSO` 慢路径）。
  3. **Recording-local 二级缓存（仅在当前 `CommandRecordingContext` 实例内有效，跨线程零共享、无锁）**：
     - 每个 `CommandRecordingContext` 生命周期绑定到单个录制 CommandList / Worker 任务（先检查 `CommandRecordingContext` 线程模型和生命周期）。
     - 在 `CommandRecordingContext` 内增加轻量开链/直接映射本地缓存 `Array<RuntimePsoCacheSlot, 64u> _local_runtime_pso_cache;`：
       - `struct RuntimePsoCacheSlot { u64 _hash = 0u; u64 _shader_revision = 0u; RuntimePsoKey _key{}; Ref<const GraphicsPsoRequest> _request; Ref<GraphicsPipelineStateObject> _pso; PsoKey _pso_key{}; bool _valid = false; };`
       - 命中时（`_valid && _hash == key_hash && _shader_revision == revision && _key == runtime_key && _pso && _pso->IsReady()`）：**零锁、零全局表查找、零新 `CreatePSO`**，直接引用 `_slot._pso`（甚至不需要先 reset 再拷贝，若 `_current_pso.get() == slot._pso.get()` 可直接跳过 `Ref` 赋值）。
       - **失效安全不变量**：`CommandRecordingContext::Reset()` 时清空 `_local_runtime_pso_cache`（防止持有已销毁全局管理器的对象过久），且 `_shader_revision` 必须匹配当前 `snapshot->_revision`，`_pso->IsReady()` 必须为真；对于 failed/pending 的 PSO 不写入本地缓存。

### M2 禁止自由发挥边界
- 禁止绕过 `EPsoStatus` 状态机、跳过 `ValidatePsoHit`（在慢路径仍保留）、或延长 `GraphicsPipelineStateObject` 生命周期超过 `CommandRecordingContext` 单次帧/Reset 边界。
- 禁止将 `_local_runtime_pso_cache` 设为 `static` 或 `thread_local`（防止引擎关闭 `GraphicsPipelineStateMgr::Shutdown()` 后 TLS 析构顺序崩溃或跨场景残留失效句柄）。

### M2 独立验收命令
```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation
python Test/CheckRhiPublicHeaders.py
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M2\BIND-NULL -Case BIND-NULL -Iterations 2 -Warmup 1
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M2\DRAW-CAPTURE -Case DRAW-CAPTURE-PROTOTYPE -Iterations 2 -Warmup 1
```

---

## Milestone 3: 命令池/帧分配器锁拆分与 `D3DTextureViewCache` 无争用化

### 热点依据
- `ParallelQueue<CommandPayload*>`（`Pop` `216` + `Push` `163`）、`CommandPool::AcquirePayload` / `DeAlloc`（`93+44` + `56+50` SRWLock 样本）与 `DestroyCommand`（`224`）。
- `FrameAllocator::Allocate`（`80` SRWLock 样本）。
- `D3DTextureViewCache::Bind` / `Find`（`_mutex` `71 + 49` 样本 + `std::unordered_map` 查找）。

### 精确改动规格

#### 3.1 `CommandPool` 增加批次释放（Bulk Release）与无锁静态分片缓冲
> 先保留 `CommandPool::Alloc<T>()` / `DeAlloc(GfxCommand*)` 对外语义和 `_DEBUG` 统计精确性，**不直接重写全部 `GfxCommand` 子类虚析构布局**，以免大幅改动 `D3DContext::ProcessGpuCommand` 和 `RhiCommandTypesSmoke`。按下面两步低风险高收益拆分：
- **位置**：`Engine/Inc/Render/GfxCommand.h`、`Engine/Src/Render/GfxCommand.cpp`、`Engine/Src/Render/CommandBuffer.cpp`（析构/Clear）、`Engine/Src/Render/GpuCommandWorker.cpp`（`ReleaseOwnedResources` / 批量回收点——修改前先用 `Select-String` 检查所有 `CommandPool::Get().DeAlloc(` 与 `CommandPool::Get().Alloc<` 调用点！）。
- **实现方式**：
  1. **Bulk Push / Bulk Pop on `ParallelQueue`（或线程本地缓存批）**：
     - 在 `CommandPool` 内维护 `thread_local` 小批量回收箱 `struct ThreadPayloadCache`（上限例如 `64u` 个空闲 `CommandPayload*`，注册在 `CommandPool` 的析构注销链表中或在引擎线程安全退出时刷回全局 `_payload_pool`）：
       - **严重生命周期陷阱规避**：`JobSystem` / `GpuCommandWorker` 工作线程在 `CommandPool::Shutdown()` 前必须先回收或仅由线程退出析构归还；**若使用 TLS，必须保证**：`CommandPool` 持有一把 `_tls_caches_mutex` 与 `Vector<ThreadPayloadCache*> _tls_caches`，且在 `CommandPool::Shutdown()`（此时所有工作线程已 join，见 `GfxCommand.cpp:193` 注释：`Owner-thread teardown only, after worker join`）清空并回收全部 `_tls_caches` 中尚未销毁的元素并把它们的指针置空；同时 TLS cache 对象用 `std::weak_ptr` / 原子 generation token 校验全局 pool 是否仍存活，防止进程退出顺序问题！
       - 更简单稳妥的零生命周期风险方案：**“批量归还接口 + Batch Pop”**：
         - `CommandPool::AllocBatch` / `ParallelQueue::PushBatch(std::span<T*>)` + `TryPopBatch(T** out, u32 max_count)`（1 次锁拿/还 16~32 个 payload 放入 `CommandBuffer::Impl` 的本地空闲 Vector，或 `GpuCommandWorker::CommandGroup` 析构时用 `CommandPool::DeAllocBatch(span<GfxCommand*>)` 一次获取锁批量Push全部 payload！）。
         - 同样，录制端 `CommandBuffer::Impl` 可按需批量 `AcquirePayloadBatch(out, 16)` 放入自身实例私有空闲列表（在 `~Impl()` 时一次性 `ReleasePayloadBatch` 还给池）。这样 **没有任何 `thread_local` 析构顺序风险**，直接把池互斥锁次数降低 **16x~32x**！
  2. **`CommandPayload` 平凡析构快速路径**：
     - 对不含 `Ref`/堆容器的平凡命令类型（编译期检查 `std::is_trivially_destructible_v<T>`），在 `DestroyCommand(GfxCommand*)` 中对应 `case` 可直接 `break` 注释标明 trivial dtor；并确认 `CommandDraw` 成员中哪些需要析构（见 M4）。

#### 3.2 `FrameAllocator` 支持线程本地 Sub-Arena 分片（免互斥锁快速路径）
- **位置**：`Engine/Inc/Render/FrameAllocator.h` & `Engine/Src/Render/FrameAllocator.cpp`。
- **前序核查**：先用 `Select-String -Path 'Engine\**\*.cpp','Engine\**\*.h' -Pattern 'FrameAllocator'` 确认全仓库所有实例化与 `NewFrame`/`Reset`/`CaptureStats` 调用点。
- **实现方式**：
  1. 保持 `FrameAllocator` 原有外部接口完全不变（`Allocate`, `NewFrame`, `Reset`, `CaptureStats`, `UsedSize` 等）。
  2. 在 `FrameAllocator` 内部：保留 `_allocator`（主 Page 仓库，受 `_mutex` 保护），新增一个固定大小无锁/细粒度 **Per-Thread Bump Cache**（只在与当前 `FrameAllocator` 的 `_instance_id` 和当前 `_frame_epoch` 匹配时有效）：
     - 每个 `FrameAllocator` 实例有单调递增 `u64 _instance_id` 和 `std::atomic<u64> _reset_epoch{1}`。
     - 当调用 `FrameAllocator::Allocate(size, align)` 且 `size <= kSubArenaBlockSize / 2`（例如块大小 `64 KB`，阈值 `32 KB`）：
       - 先查当前线程的 `thread_local` 槽位（仅记录 `{FrameAllocator *owner; u64 owner_id; u64 epoch; u8 *cursor; u8 *end;}`，**不持有所有权、无需析构回写**，因为整块内存仍完全归属于 `FrameAllocator::_allocator` 内部页！）：
       - **安全关键**：如果 `FrameAllocator` 在 `owner_id` 地址被销毁并立刻同地址新建，因 `_instance_id` 单调唯一，旧 TLS 块不会误匹配新对象；当 `NewFrame()` / `Reset()` 被调用时，`++_reset_epoch`（在锁内重置 `_allocator` 并递增 `_reset_epoch`），所有线程的旧 `[cursor, end)` 立即失效！
       - 若 TLS `[cursor, end)` 对齐后足够分配 `size`：直接无锁指针递增返回！
       - 若不足：加 `_mutex` 一次从 `_allocator.Allocate(64 * 1024, 16)` 批发 `64 KB` 块回填给该线程 `[cursor, end)`；超过 `32 KB` 的大请求直接走 `_mutex` 分配。
     - `UsedSize()` / `ConsumedSize()` / `CaptureStats()` 仍读取 `_allocator` 已批发的页/字节，保证统计不崩。

#### 3.3 `D3DTextureViewCache` 热路径查找消除红黑树与降低锁粒度
- **位置**：`Engine/Inc/RHI/DX12/D3DTextureView.h` & `Engine/Src/RHI/DX12/D3DTextureView.cpp`。
- **前序核查**：先核查 `Engine/` 中为什么报告出现 `std::map<u16, D3DTextureViewInfo*>`（用 `Select-String -Path 'Engine\**\*.h','Engine\**\*.cpp' -Pattern 'D3DTextureViewInfo'` 查明具体容器）。
- **实现方式**：
  1. 在 `D3DTextureViewCache` 中，将 `_views_by_index`（目前 `std::unordered_map<std::uint32_t, D3DTextureViewInfo *>`, `D3DTextureView.h:60`）替换为 **紧凑索引表 `Vector<D3DTextureViewInfo *> _views_by_slot;`**：
     - 如果 `ViewHandle::_view_index` 是从 `0` 或 `1` 递增的（先阅读 `D3DTextureView.cpp:1-150` 确认 `_view_index` 分配规则！），直接用 `_views_by_slot[view_index]` **O(1) 数组下标访问**替代哈希表！如果 `view_index` 非连续小整数（比如哈希），改用开地址扁平表或直接复用 `Vector` 线性扫描（若典型纹理视图数 `<= 8`）。
  2. 将 `mutable std::mutex _mutex;` 改为 **`mutable std::shared_mutex _mutex;`**：
     - 写路径 `GetOrCreate` / `Clear` 使用 `std::unique_lock`；
     - 高频只读路径 `Find` / `Bind` / `TargetCPUHandle` / `Size` 使用 **`std::shared_lock`**，允许多个 CommandWorker 并行查询同一张纹理视图（如 ShadowMap / Shared Texture）零互斥阻塞！
  3. 对已通过 `Find` 查出的 `D3DTextureViewInfo` 在 `Bind`/`TargetCPUHandle` 中的子资源循环（`D3DTextureView.cpp:237-240`）：当 `access._texture_range` 覆盖整张纹理全部 mips/layers/planes 时（常见整图 SRV），直接调用 1 次 `cmd->RequireState(resource, state, Render::kTotalSubRes)` 替代三层嵌套循环逐个 subresource 调用！

### M3 禁止自由发挥边界
- 禁止更改 `CommandPool` 的异常安全保证（`UnsubmittedCommand` / `Alloc` 异常回滚必须保持）。
- 禁止让 `FrameAllocator` 的 TLS sub-arena 在未经 `_reset_epoch` 校验的情况下跨越 `NewFrame` / `Reset` 边界。
- 禁止让 `D3DTextureViewCache::Bind` 或 `GetOrCreate` 在持有 `shared_lock` 时修改 `_entries` 或触发扩容。

### M3 独立验收命令
```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation RenderPathContractSmoke RhiCommandTypesSmoke
F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiCommandTypesSmoke.exe
F:\AiluEngine\artifacts\out\test\bin\x64\debug\RenderPathContractSmoke.exe
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M3\CMD-WORKER -Case CMD-WORKER -Iterations 2 -Warmup 1
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M3\STATE-CORRECTNESS -Case STATE-CORRECTNESS -Iterations 2 -Warmup 1
```
（同时查找并运行 `TextureView` / `Descriptor` 相关 `RhiValidation` case，如 `VIEW-INTEGRATION`、`DESC-WORKER`。）

---

## Milestone 4: 渲染前端 `CaptureDrawState` / `PushMaterialState` / `EmitQueuedDraws` 减重

### 热点依据
- `CommandBuffer.cpp:568-590` `PushMaterialState` 每次 `DrawIndexed` / `DrawIndexedInstanced` 带 `per_obj_cb` 都会写 `_binding_owners[per_obj_id]`（触发 `SharedFromThis`）并递增 `_command_resources_version`，导致每个 Draw 重建 `ResolveCommandBindings`。
- `Material.cpp:597-644` `CaptureDrawState`（`802` 自耗 / `1,076` 文件总计）即使材质未变化，仍每次重算 `RasterizerState` 哈希并逐槽遍历调用 `GpuResource::IsReady()`（`306` 样本）。
- `DrawSubmission.cpp:100-219` `EmitQueuedDraws` 的 `QueuedDrawBatch` 每项拷贝整个 `CBufferPrimitiveDrawData`（`vector:927` `483` 样本）。
- `CommandBuffer.cpp:152-186, 407-415` `GeometryBindingCache::Capture` 返回 `Ref` 拷贝，`RequireResourceOwner` 每次触发 `SharedFromThis`（`memory:1408/1391/3228`）。

### 精确改动规格

#### 4.1 `DrawSubmission.cpp` 瘦身 `QueuedDrawBatch`
- **位置**：`Engine/Src/Render/DrawSubmission.cpp:100-270`（覆盖排序与非排序两条分支）。
- **实现方式**：
  1. 将 `QueuedDrawBatch`（局部结构体，无外部暴露）从存整个 `CBufferPrimitiveDrawData` 改为仅存索引与合批实例参数：
     ```cpp
     struct QueuedDrawBatch
     {
         u32 _item_index = 0u;
         u32 _instance_count = 0u;
         i32 _instance_index_offset = 0; // <0 表示保持原始连续模式
         bool _use_instance_index = false;
     };
     ```
  2. 只在最后真正调用 `cmd->DrawSceneMesh(...)`（`DrawSubmission.cpp:210-219` 及非排序路径同结构位置）时，按需构造/修改栈上的 `CBufferPrimitiveDrawData draw_data = items[batch._item_index]._primitive_draw_data;`（仅非连续多实例时覆写 `_instance_index_offset` 和 `_flags |= kPrimitiveDrawUseInstanceIndex`）。
  3. 同时检查 `CommonPasses.cpp` 到 `EmitQueuedDraws` 的非排序分支（`DrawSubmission.cpp:224-300`），同样使用该精简 `QueuedDrawBatch`。

#### 4.2 `PushMaterialState` 避免 `per_obj_cb` 污染 `_command_resources` 与 `_binding_owners`
- **位置**：`Engine/Src/Render/CommandBuffer.cpp:553-601` & `Engine/Inc/Render/Material.h:224-238` & `Engine/Src/Render/Material.cpp:540-665`。
- **实现方式**：
  1. 在 `Material::CaptureDrawState(...)` 中增加一个可选轻量尾参（带默认值保持现有调用完全兼容）：
     `const GpuResource *direct_per_obj_cb = nullptr, i16 direct_per_obj_slot = -1`（或将 4 个参数封装为一个 `const ResolvedCommandBinding *direct_per_obj_override = nullptr`！**推荐后者**：零新概念，逻辑与 `command_overrides[slot]` 完全统一！）。
  2. 在 `CommandBuffer.cpp:562-589`（`binding_layout != nullptr` 快速路径）：
     - 如果 `per_obj_slot != kInvalidSlot`：
       - **不要再调用 `SetBindingOwner(per_obj_id, per_obj_cb)`、不要修改 `_command_resources[per_obj_id]`、也不要递增 `_command_resources_version`！**
       - 若 `per_obj_cb != nullptr`：直接 `RetainResource(per_obj_cb)`（走我们已优化好的 `FlatPointerSet`，如果指针已存在 **连 `SharedFromThis` 都不会调**！），然后构造局部栈变量 `Material::ResolvedCommandBinding per_obj_override;` 传给 `CaptureDrawState`。
       - 若之前用户曾经通过 `SetGlobalBuffer("_PerObject", ...)` 写入过 `kConstBuffer` 到 `_command_resources`（极少数手工调用），只有 `_command_resources` 非空且可能存在时才做一次只读清理判断；常规 Scene Draw 路径完全不触发 `_command_resources_version++`，`ResolveCommandBindings(binding_layout)` 命中率提升到 **每 pass 只需 1 次**！
  3. **额外核查**：检查 `CommandBuffer.cpp:518-519` 的 `for (const auto &[property_id, texture] : mat->BoundTextures()) RetainResource(texture.get());`——`RetainResource` 虽然走了 `FlatPointerSet`，但如果同一材质连续多 Draw 且已完成 `RetainResource`，或者材质已在同一个 `CommandBuffer` 捕获过一次，在 `CommandBuffer::Impl` 中可加一个小容量材质指针缓存 `FlatMaterialCache`（记住上次已 retain 的 `const Material *` 与 `mat->ResourceBindingVersion()`），**同帧同材质连续绘制直接跳过遍历 `BoundTextures()`**！

#### 4.3 `Material::CaptureDrawState` 预烘焙 Base Snapshot 与 `RasterizerState` 哈希缓存
- **位置**：`Engine/Inc/Render/Material.h` & `Engine/Src/Render/Material.cpp:560-645`。
- **实现方式**：
  1. 在 `DrawSubmissionCacheEntry`（查找 `Material.h` / `Material.cpp` 中其准确定义位置）中增加缓存字段：
     - `u64 _cached_raster_state_hash = 0u;`
     - `ECullMode _cached_cull_mode = ECullMode::kBack;`
     - `u64 _cached_shader_version = 0u;`（或 `_cached_layout_version` / `_cached_pass_index`）
     - **当 `_cached_cull_mode == _cull_mode && _cached_layout_version == layout_version && _cached_raster_state_hash != 0u` 时，直接复用 `_cached_raster_state_hash`**，跳过 `RasterizerState` 值拷贝与 `RasterizerState::_s_hash_obj.GenHash`！
  2. **静态基础绑定模板缓存**（可选但高收益）：
     - 对仅依赖材质自身纹理/Buffer 且无全局/per-draw 频繁变更资源的基础 `BindState`，预存各有效槽位的 `{_slot, _priority, _resource_type, _addi_info, _resource_handle}` 紧密数组（`Array<u8, 32> _active_slots; u8 _active_slot_count = 0u;`），替代每次都从 `0` 到 `max_bind_slot` 扫描空槽位；写入 `entries` 时只遍历 `_active_slots` + `command_overrides` 覆盖槽位，同时对不含 persistent upload 的已知就绪纹理，避免对空槽位判断分支。

#### 4.4 `GeometryBindingCache::Capture` 避免每次 Draw 的 `Ref` 原子计数拷贝
- **位置**：`Engine/Src/Render/CommandBuffer.cpp:134-187, 494-505, 849-934`。
- **实现方式**：先检查 `CommandDraw::_vertex_bindings` / `_index_bindings` 类型及其在 `D3DContext.cpp` 的消费点（`D3DBuffer.cpp:638` `D3DVertexBuffer::BindSnapshot`）。
  - 注意：`CommandBuffer::Submit()` 后 `CommandDraw` 移交给 `GpuCommandWorker`，必须在 `CommandBuffer` 中保持一次对 `VertexBufferBindingSnapshot` / `IndexBufferBindingSnapshot` 的强引用（`_resource_owners` 或专有向量），或者允许 `GeometryBindingCache` 直接把每个 `(BufferHandle, revision)` 存入 `CommandBuffer::Impl::_retained_snapshots` 向量（去重），这样多个同 Mesh 的 `CommandDraw` 只保留 1 份强引用而不需要每次复制 `std::shared_ptr`。
  - **谨慎规则**：若不改动 `CommandDraw::_vertex_bindings` 字段类型（跨 `CommandTypes.h` / `D3DContext.cpp`），禁止破坏其异步生命周期所有权；可先保留 `Ref` 字段但将 `PushMaterialState` + `DrawSubmission` + `Material::CaptureDrawState` 的 4.1–4.3 全部先稳妥落地！

### M4 禁止自由发挥边界
- 禁止改变 `PipelineBindingSnapshotEntry` 的绑定顺序（材质属性 `property block` 必须仍在最后覆盖写入，见 `Material.cpp:565` 注释）。
- 禁止绕过 `Material.cpp:550-552` 对 `command_overrides` 合法性与类型兼容性的校验。
- `per_obj_cb` 通过 `direct_per_obj_override` 传入时，`CommandBuffer::Impl::PushMaterialState` 仍必须调用 `RetainResource(per_obj_cb)` 确保强所有权不丢失。

### M4 独立验收命令
```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation RenderPathContractSmoke
python Test/CheckRhiPublicHeaders.py
F:\AiluEngine\artifacts\out\test\bin\x64\debug\RenderPathContractSmoke.exe
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M4\QUEUED-OWNERS -Case QUEUED-OWNERS -Iterations 2 -Warmup 1
pwsh -NoProfile -File Test\RunRhiValidation.ps1 -Executable F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe -OutputDirectory F:\AiluEngine\TestArtifacts\RenderRound2_M4\BIND-NULL -Case BIND-NULL -Iterations 2 -Warmup 1
```

---

## Milestone 5: 场景 RenderTransform / Bounds 缓存与 `SceneRenderPreparation` 减负

### 热点依据
- `Scene::UpdateRenderTransforms`（`Scene.cpp:1797` 源码自带注释 `//这里是一个小热点`）和 `Scene::UpdateBounds`（`Scene.cpp:1869` `AABB::operator*` `524` 样本 / `1.0%`）。
- `SceneRenderPreparation::BuildScenePrimitives`（`SceneRenderPreparation.cpp:350` `MatrixInverse -> BuildIdentityMatrix` `311` 样本 / `0.6%`）。
- `SceneRenderPreparation::PrepareViewLights`（`SceneRenderPreparation.cpp:47` `view_scene_cbuf.SetData(..., sizeof(CBufferPerSceneData))` 导致的 `memcpy_avx_no_faststring_amd` `417+` 样本）。

### 精确改动规格

#### 5.1 `TransformComponent` 增加渲染矩阵变更版本号（跳过未移动物体的 `ToMatrix`、`AABB::operator*` 与 `MatrixInverse`）
- **位置**：`Engine/Inc/Scene/Component.h:162-295`、`Engine/Src/Scene/Scene.cpp:1792-1880`、`Engine/Src/Scene/TransformSystem.cpp`（先检索 `MarkWorldDirty` / `_reset_render_interpolation` / `_render_world_matrix` 全部写入点！）、`Engine/Src/Render/SceneRenderPreparation.cpp:348-365`。
- **精确状态机与不变量（严禁凭感觉修改状态转换）**：
  1. 在 `ECS::TransformComponent`（`Component.h:162-175`，无 `ASTRUCT`/`APROPERTY` 序列化标记）增加两个**非反射**运行期成员：
     - `u64 _render_world_version = 1u;`
     - `bool _render_world_settled = false;`
     - 对外只读访问器：`u64 GetRenderWorldVersion() const { AL_ASSERT(!_world_dirty); return _render_world_version; }`
  2. 在 `MarkLocalDirty()`（`Component.h:289`）及所有更新 `_world_version` / `_reset_render_interpolation` / `_prev_position` 的地方，保证设置 `_render_world_settled = false;`。
  3. 在 `Scene::UpdateRenderTransforms(f32 render_alpha)`（`Scene.cpp:1792-1822`）：
     - 先判断 `const bool has_history = transform._world_version > 1u;` 和 `const bool unchanged = ...;`。
     - 计算 `const bool is_static_now = (!has_history || transform._reset_render_interpolation || unchanged);`
     - **核心分支**：
       - **若 `is_static_now && transform._render_world_settled`**：
         - 本帧渲染矩阵与上帧完全相等且不会再插值：仅执行 `transform._prev_render_world_matrix = transform._render_world_matrix; transform._reset_render_interpolation = false;`（**跳过 `Transform::ToMatrix(...)`**，也**不递增 `_render_world_version`**！）。
       - **否则**：
         - 执行原有 `Transform::Mix` / `Transform::ToMatrix(render_transform, transform._render_world_matrix)`，维护 `_prev_render_world_matrix`；
         - 递增 `++transform._render_world_version;`；
         - 更新 `transform._render_world_settled = unchanged || !has_history || transform._reset_render_interpolation;`（注意：若 `!unchanged && has_history && !_reset_render_interpolation`，说明正在插值变化中，`_render_world_settled` 保持 `false`；待 `_prev_position == _position` 后再执行最后一帧静态赋值并置为 `true`；为彻底杜绝 `_world_version` 在 `_prev_*` 更新后失效，在 `TransformSystem` 或更新 `_world_matrix` 时也重置 `_render_world_settled = false`！）。
  4. 在 `Scene::UpdateBounds()`（`Scene.cpp:1824-1879`）：
     - 在 `StaticMeshComponent`（无 `ASTRUCT` 标记，`Component.h:527`）增加两个运行期缓存成员：
       - `const Mesh *_cached_bounds_mesh = nullptr;`
       - `u64 _cached_bounds_render_version = 0u;`
     - 每次遍历到 `component._p_mesh` 时：
       - 若 `component._cached_bounds_mesh == component._p_mesh.get() && component._cached_bounds_render_version == transform->GetRenderWorldVersion() && component._transformed_aabbs.size() == bound_box.size()`：
         - **直接跳过 `for (i = 0; i < bound_box.size(); ++i)` 的 `AABB::operator*` 循环！**（`_tlas_renderables` 校验逻辑仍照常运行。）
       - 否则重算 `_transformed_aabbs`，更新 `_cached_bounds_mesh = component._p_mesh.get();` 与 `_cached_bounds_render_version = transform->GetRenderWorldVersion();`。
  5. 在 `SceneRenderPreparation::BuildScenePrimitives`（`SceneRenderPreparation.cpp:348-365`）：
     - 利用已存在的 per-frame/per-scene 机制或为 `StaticMeshComponent`（非骨骼动画）缓存 `{u64 _cached_inv_render_version; Matrix4x4f _cached_world_to_local; Vector3f _cached_inv_scale;}`（或在 `SceneRenderPreparation` 中维护按 entity/chunk 只读的持久化线性缓存数组，注意 `build_jobs` 是多线程并行执行：**多线程写 `StaticMeshComponent` 自身字段会导致多个 Worker 同写或后续扩展竞争，除非 `StaticMeshComponent` 按 entity 严格划分给单个 chunk 且主线程不并发访问！事实上 `build_chunks` 就是按连续 `entity_index` 严格互不重叠切片的！**即便如此，为了线程卫生，最好在 `SceneRenderPreparation` 新增单线程预处理步骤，或先在进入 `build_jobs` 前仅对少数 `_cached_inv_render_version != transform->GetRenderWorldVersion()` 的脏组件重算并写回缓存，Worker 只读不写！）。
     - **零数据竞争方案**：在 `Scene::UpdateBounds()` 或 `BuildScenePrimitives` 派发 `build_jobs` 之前（或单 Worker 独占实体切片内写入并加静态注释约定），如果只在 `StaticMeshComponent` 的单线程准备阶段（如 `UpdateRenderTransforms` 或 `UpdateBounds` 同一脏判断内，仅对脏项）更新 `_cached_world_to_local` / `inv_scale`，`build_jobs` Worker 只读取 `const` 缓存！既零锁零竞争，又把几千个静止物体的 `MatrixInverse` 全部消掉！

#### 5.2 `SceneRenderPreparation::PrepareViewLights` 按需拷贝与避免整块无效光源数组重复拷贝
- **位置**：`Engine/Src/Render/SceneRenderPreparation.cpp:44-59`。
- **前序核查**：先阅读 `Engine/Inc/Render/RenderConstants.h` 或 `ConstantBuffer` / `CBufferPerSceneData` 定义，确定 `sizeof(CBufferPerSceneData)` 与 `view_scene_cbuf` 的底层缓冲语义（是每次新建还是按 `(scene, camera, frame_slot)` 持久化！）。
- **实现方式**：
  - 先用 `Select-String -Path 'Engine\Inc\**\*.h','Engine\Src\**\*.cpp' -Pattern 'struct CBufferPerSceneData|GetSceneCB'` 确认 `view_scene_cbuf` 与 `CBufferPerSceneData` 的确切大小和生命周期。
  - 若 `CBufferPerSceneData` 内末尾包含大量未激活光源槽（例如 `_DirectionalLights[MAX]` / `_PointLights[MAX]` / `_SpotLights[MAX]` 且实际 `_ActiveLightCount` 远小于上限），`PrepareViewLights` 无需拷贝未使用的光源尾部区间（仅在清零区域变化或按头部固定区 + 有效数量区间拷贝，或者保持仅复制 `sizeof(CBufferPerSceneData)` 当且仅当相机数 > 1 且有 ShadowSet 差异；若主/阴影共用只改 shadow 字段，需评估清晰度与安全性，**若结构布局尾部无大空闲数组则保留全量 `memcpy` 不做脆弱的偏移假设，仅消除不必要的 `auto view_area_lights = _raster_area_lights;` 堆 vector 拷贝！**）。
  - 注意：`SceneRenderPreparation.cpp:48` `auto view_area_lights = _raster_area_lights;` 在大多数无 AreaLight 场景下虽为空，但若有 AreaLight 会发生堆拷贝与 `view_area_lights` 析构；可用 `ScratchScope` + `ScratchVector` 复用或仅在 `!_raster_area_lights.empty()` 时拷贝。

### M5 禁止自由发挥边界
- **必须先检查 `_prev_render_world_matrix` 与编辑器 Inspector 拖动、播放模式插值（`render_alpha`）、`Teleport / ResetRenderInterpolation()` 以及 TLAS 脏标记（`_tlas_dirty`）的全部路径**：一旦发生位置/旋转/缩放修改、父节点变换或 `ResetRenderInterpolation()`，下一帧必须无条件更新 `_render_world_matrix`、`_transformed_aabbs` 与 `_world_to_local`。
- 若 `CBufferPerSceneData` 字段排列不满足“头部定长 + 尾部动态数组”，禁止强行做部分成员 `memcpy` 或 `offsetof` 截断拷贝（安全性第一，不能引入读取垃圾显存风险）。

### M5 独立验收命令
```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RenderPathContractSmoke VolumetricFogSmoke
F:\AiluEngine\artifacts\out\test\bin\x64\debug\RenderPathContractSmoke.exe
F:\AiluEngine\artifacts\out\test\bin\x64\debug\VolumetricFogSmoke.exe
```
（还需通过 `Select-String -Path 'Test\*.cpp' -Pattern 'Transform|Scene.*Smoke|Tlas'` 查找并运行场景/Transform/TLAS 相关测试。）

---

## Final Verification (M1–M5 全部完成后统一对比)

完成 M1–M5 后，执行隔离 `Release`（`AILU_ENABLE_PROFILING_SYMBOLS=ON`）编译与同参数 `Editor.exe` VS Profiler 采样复测（对照 `.agents/skills/ailu-performance-profiling/SKILL.md`）：
完成 M1–M5 后，已完成审阅修复、Debug 编译/冒烟/`RhiValidation` 回归及隔离 `Release`（`AILU_ENABLE_PROFILING_SYMBOLS=ON`）VS Profiler 复采对照：

## Review Findings & Fixes Applied

1. **Debug 编译修复**（[D3DQueue.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/RHI/DX12/D3DQueue.cpp#L261)）：`#if defined(_DEBUG)` 统计处残留未重命名的 `memory_uses.size()`，已改为 `_submit_memory_uses.size()`。
2. **光栅状态缓存失真修复**（[Material.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/Material.h#L370-L374), [Material.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/Material.cpp#L602-L618)）：Codex 原以 `layout_version` / `variant_hash` 充当键，无法捕获 `Shader::Compile` 或 `Shader::SetCullMode` 对 pass 光栅基态的改写；已改为按 `_cached_base_raster_hash`（Shader pass 原 `RasterizerState::Hash()`）+ `_cached_raster_shader_id` + `_cached_cull_mode` 校验，并在基态 CullMode 一致时直接复用基态哈希。
3. **未走 `UpdateBounds()` 路径的断言/脏数据修复**（[SceneRenderPreparation.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/SceneRenderPreparation.cpp#L354-L364)）：移除并行 Worker 内的 `AL_ASSERT(_cached_inv_render_version == transform->GetRenderWorldVersion())`，改为命中 `_cached_inv_render_version` 时直接复用缓存，否则安全回退即时求逆，避免未前置 `UpdateBounds()` 的单测崩溃或 `Release` 读取单位阵。
4. **`FrameAllocator` 统计口径与并发不变式修复**（[FrameAllocator.h](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Inc/Render/FrameAllocator.h#L40-L43), [FrameAllocator.cpp](file:///c:/Users/BoomBac/OneDrive/AiluEngine/Engine/Src/Render/FrameAllocator.cpp#L30-L135)）：TLS sub-arena 向 `_allocator` 批发 64 KB 块会导致 `UsedSize()` / `CaptureStats()` 虚高并使 `LinearAllocatorSmoke` 失败 2 项；新增 `_requested_bytes` / `_peak_requested_bytes` 原子计数，确保 `UsedSize()` 严格等于调用方实际请求字节且在 `Reset()`/`NewFrame()` 先于底层页重置清零。

## Verification Results (Latest)

- **Debug 默认编译**：`cmake --build --preset build-debug` -> exit `0`。
- **RHI 头文件检查**：`python Test/CheckRhiPublicHeaders.py` -> `roots=17 headers=19 native_seams=30 errors=2`（仅既有 `.cpp` 项 `RayTracingShader.cpp` 与 `Shader.cpp`；本次所有头文件零新增违规）。
- **Debug 冒烟测试（全部最新运行通过，failures=0）**：
  - `RhiStateMappingSmoke.exe` (`57520/0`)、`RhiCommandTypesSmoke.exe` (`165/0`)、`RenderPathContractSmoke.exe` (`6 cases PASS`)、`RhiResourcePoolSmoke.exe` (`buffer-pool` / `texture-pool` / `buffer-hash` 均 `PASS`)、`VolumetricFogSmoke.exe` (`PASS`)、`GfxCommandLifetimeSmoke.exe` (`construct=28478 destruct=28478 live=0 PASS`)、`AllocatorAdaptersSmoke.exe` (`1711/0`)、`LinearAllocatorSmoke.exe` (`11075/0`)、`MemoryTelemetrySmoke.exe` (`119/0`)、`RhiViewDx12Smoke.exe` (`73/0`, `debug_errors=0`, `GPU-cases=19`)、`PsoKeySmoke.exe` (`PASS`)、`PsoRuntimeLifecycleSmoke.exe` (`PASS`)、`LightTransportSceneSmoke.exe` (`9204/0`)。
- **Debug RHI 集成验证（`RunRhiValidation.ps1`）**：
  - 通过：`STATE-CORRECTNESS`、`STATE-LIFETIME`（`-Iterations 10000`）、`BIND-NULL`、`QUEUED-OWNERS`、`CMD-WORKER`、`DRAW-CAPTURE-PROTOTYPE`（均 `PASS errors=0`）。
  - 既有测试限制（与 M1–M5 无关）：`STATE-OVERLAY` 在 `large-256` 同时申请 >256 个 `RHICommandBuffer` 超出池上限报错；`VIEW-INTEGRATION` 中与本轮未改的 `GPUBuffer` 视图重创建测试 `VIEW-12 old buffer descriptor` 失败（`D3DTextureView` 纹理相关用例通过）。

## Release VS Profiler Comparison (`capture_release` vs `capture_release_r2`, `/O2`, `1 ms`, `25s warmup + 30s`)

- **R1 (`capture_release`, pid 48852)**：`target_cpu_seconds = 51.3125 s`（`170.902%` 单核），`53,623` 样本，`95%` 栈覆盖，`99%` 符号解析（`Engine.dll` `22,759` / `ntdll.dll` `9,104` / `nvwgf2um.dll` `11,034`）。
- **R2 (`capture_release_r2`, pid 34608)**：`target_cpu_seconds = 53.265625 s`（`177.491%` 单核），`57,090` 样本，`92%` 栈覆盖，`99%` 符号解析（`Engine.dll` `25,610` / `ntdll.dll` `7,812` / `nvwgf2um.dll` `12,237`）。
- **热点变化实测**：
  - `ntdll.dll` 总样本从 `9,104` (`17.0%`) 降至 `7,812` (`13.7%`)（`-14.2%`），其中 `RtlpLowFragHeapAllocFromContext` 从 `942+254` 降至 `345+257`（`-49.7%`），`RtlAcquire/ReleaseSRWLockExclusive` 从 `602/924` 降至 `482/771`；
  - R1 前几项大热点基本从榜单消除：`SubmitCommandBuffersImpl` 临时 `unordered_set` (`446`) 与 `ResourceStateId` `unordered_map` (`382`)、`xhash:1137 PsoKey` (`500`)、`QueuedDrawBatch::emplace_back` (`483`)、`AABB::operator*` (`524`)、`BuildIdentityMatrix` (`311`)；
  - 随帧率未锁定（`_enable_vsync: false`）与负载迁移，GPU 驱动与内核（`nvwgf2um.dll` + `D3D12Core.dll` + `D3D12.dll` + `ntkrnlmp.exe`）合计上升 `+1,980` 样本，同时 `Engine.dll` 内 `D3DGpuMemoryAllocator::PrepareActivationPlan`（`vector:927` `518` + `xhash` `309`）、`PipelineState.h:25 PODCopy`（`320`）及 `Material::CaptureDrawState`/`PushMaterialState` 成为后续继续压榨的主要对象。


## Current Milestone

Completed (M1–M5 审阅、关键修复、Debug 编译/冒烟/`RhiValidation` 回归与 Release+Symbols CPU 采样对照全部完成并归档)

## Decision Log

- 保留 `StateRetirementQueue::OnDestroyed` 与既有边界状态转移语义。
- 由我们审阅发现并修复：`D3DQueue.cpp` `#if defined(_DEBUG)` 统计遗漏重命名、Shader 基态光栅哈希变更失效、`SceneRenderPreparation.cpp` 未先走 `UpdateBounds()` 的缓存回退，以及 `FrameAllocator` TLS 块的请求字节/峰值统计口径对齐（解决 `LinearAllocatorSmoke` 2 项失败）。
- Geometry snapshot 保留现有 `Ref` 所有权以保证异步录制生命期安全；`D3DTextureViewCache` 因句柄索引全局递增而采用带 `_occupied` 槽的每纹理开放定址索引。
