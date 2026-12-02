# Progress — Memory Accounting

## Purpose

记录 CPU Payload、CPU Allocation、GPU Logical、GPU Physical 通过 ObjectId 关联的执行状态。

## Scope

只记录本 ExecPlan 的 M0–M4。不要把其他 Memory Allocator / Memory Insights 任务的进度混入这里。

## Non-goals

不在 progress 中扩展新的架构目标；范围变化先更新 README Decision Log。

## Architecture Constraints

- Payload 与 Allocation 分开。
- ObjectId 是运行时 Owner key，Asset GUID 独立。
- 现有 HeapAllocator 保持 stateless。
- GPU 物理字节按 AllocationId 去重。
- 共享 Pool 不按对象重复分摊。
- Per-Owner 明细首版 Debug-only。

## Baseline

基于 `AiluEngine_Source(6).zip`，详见 README Baseline。Source(6) 不含构建 / Test harness。

## Target Outcome

完成 Mesh 的 CPU / GPU 归因闭环，并在 Memory Insights 以 ObjectId 显示 Payload、CPU Allocation、GPU Logical、GPU Physical 四个独立指标。

## Milestones

- M0 — Baseline & Contract Audit
- M1 — CPU Owner Allocation
- M2 — Mesh Payload / CPU Allocation Join
- M3 — GPU Owner Attribution
- M4 — Unified Memory Insights

## Current Milestone

M4 — 核心构建/数值验收通过；Owner 交互与 Snapshot 布局整改代码待用户统一编译，真实两主题操作/截图/图片检查由用户负责。M0–M3 已通过。

## Progress

- [x] 阅读 Source(6) 中 CPU Payload / Allocator / Mesh / GPU allocator / Memory Insights。
- [x] 记录当前 `HeapAllocator` state-less traits 风险。
- [x] 记录 D3DVertexBuffer 多 Native Stream 及 inventory 首资源限制。
- [x] 完整 checkout 构建与测试入口已确认，见 m0-audit-results.md。
- [x] M0 静态审计 PASS，见 m0-audit-results.md。
- [x] M1 独立验收 PASS（Debug）。M2 已接受；M3 已接受；用户已恢复 M4。
- [x] M1 核心实现：独立 OwnedHeapAllocator / OwnedHeapVector、CheckedSwap、固定 Per-Tag、Debug Owner 元数据与按需聚合。
- [x] 原 AllocatorAdaptersSmoke 回归 1711 checks / 0 failures。
- [x] M1 最终强化测试 42/0、adapter 回归 1711/0、Engine Debug 编译及 diff --check 通过。
- [x] M2 Payload DTO / ResourceMgr 已写入结构化 ObjectId，新增 Mesh alias 去重回归断言。
- [x] M2 Mesh/SkeletonMesh 持久容器、嵌套索引迁移与合成 fixture 实现；artifact 恢复复用 span setter 避免多余临时分配。
- [x] M2 PASS：Engine Debug 构建、Mesh 88/0、asset/artifact 41/0、offscreen telemetry 91/0、diff --check 通过。
- [x] M3 实现：GpuResource 冻结归属（mutex）、DX12 request/record/tag 两类 ObjectId、所有 stream/version/counter 创建路径、物理去重。
- [x] M3 PASS：Engine Debug 构建、GPU Owner 46/0、实际 queue/fence lifetime 34 checks PASS、D3D12 errors=0、diff --check 通过。

## Decision Log

- D1: 不重写 Payload Provider。
- D2: 新增 Owner-aware Allocator adapter，不改变现有 HeapAllocator 的 always-equal 语义。
- D3: ObjectId 只作为数值归因键，不保存对象指针。
- D4: Per-Tag 固定数组，Per-Owner Debug 聚合。
- D5: Mesh 作为 CPU 端首个试点。
- D6: GPU Allocation Ledger 记录 Resource ObjectId / Owner ObjectId。
- D7: Snapshot A/B 的 ObjectId 比较只承诺同一进程会话。
- D8: GPU 物理聚合使用完整 managed ledger，重复 AllocationId 计一次；同ID但身份/尺寸/生命周期冲突时整笔排除并报 Partial。
- D9: GPU Set/Freeze 是冷路径，须同步调用侧和异步上传 worker；不得用无协调的两个 atomic 制造归属竞态。

## Surprises & Discoveries

- Mesh 已经把主要几何和 BVH 容器迁移到 HeapVector，但 OwnerId 尚未进入 allocator。
- `ImportedMaterialInfo` 等标准容器仍是 Payload-only 覆盖。
- 当前 Font 不是 Object（仅 ICpuPayloadProvider）；其 payload 行保留显式 key，ObjectId=0，不伪造归属。
- M2 Submesh 从 aggregate 变为显式 owner 构造类型；仓内未发现 legacy aggregate initializer，默认无 owner 构造保留供 Artifact。
  该 C++ 容器布局/API 变更要求消费者重编译；不承诺旧 designated initializer 源兼容，不增加未使用的兼容重载。序列化格式不变。
- Mesh 当前公共 UV setter 仅允许 0/1；合成测试通过派生 fixture 直接填充额外存储通道以验证四个 allocator，不扩大渲染功能。
- M2 首轮构建在 Mesh.cpp 的 std::move_iterator distance 报 C2593：现有 Math 泛型 operator- 与 STL 相冲突。
  局部 helper 改为 reserve + clear + emplace_back(std::move(value))，保留目标 owner 与容量复用；不扩展到数学库重构。
- M2 数值测试发现真实统计域差异：当前 Debug Mesh Payload 924/956 B、Owner Requested 1196 B、标准名称容量 32 B。
  17 个 Owned vector 各有 MSVC STL Debug proxy 请求（16 B）；Owner 包含 272 B 非元素 metadata，Payload 不包含。
  已核对本机 MSVC vector 的 _Alloc_proxy / _Get_proxy_allocator 路径。测试改为按数据地址对账、分列 ancillary 请求，禁止强行等同两域。
- GPU allocation ledger 具有足够的 AllocationId / Fence / Heap 数据，只缺对象关联。
- 目前 UI 的 per-Tag Overview 是明确的 Unavailable 占位。

## Validation

M0 PASS（2026-12-02）：源码静态审计，无构建。证据：m0-audit-results.md。

M1 已通过集中构建 `cmake --build --preset build-debug --target MemoryOwnerAllocatorSmoke AllocatorAdaptersSmoke Engine`。
证据目录：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M1/`。最终强化测试与构建见 build-final.log、owner-smoke.log、adapters-smoke-final.log。
Per-Owner 在 Release 不可用；未执行 Release 构建，不将 Debug 测试声明为 Release 运行验收。

M2 构建命令：`cmake --build --preset build-debug --target MeshMemoryAccountingSmoke AssetHeapContainersSmoke MemoryTelemetrySmoke Engine`。
证据目录：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M2/`。独立合成 fixture 对账 Payload/Owner；offscreen telemetry 验证
结构化 ObjectId、alias 去重及 SkeletonMesh previous vertices 实际分配归属。构建开始后无 header 修改，仅修正一行 cpp brace 初始化。

M3 构建命令：`cmake --build --preset build-debug --target GpuOwnerAccountingSmoke RhiValidation Engine`。
证据目录：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M3/`。最终结果见 m3-validation-results.md。
Engine 已通过；GpuOwner smoke 首次链接失败（ConstantBuffer::Create、D3DGPUBuffer 内部构造/版本创建、inline tracker collect 未导出）。
测试改走现有 exported Pool::Acquire、GPUBuffer factory 和 CommandBuffer::EnsureBufferVersion 生产路径，不新增导出或复制 backend 实现。
既有 RhiValidation 续建成功（rhi-build.log），新 smoke 修正后的构建 owner-build-fixed.log 成功；M3 已通过独立验收。
GpuOwnerAccountingSmoke 和既有 GPU-HEAP-LIFETIME 均已通过，详见 m3-validation-results.md。
新测试的 isolated allocator 使用未提交资源验证逻辑 fence 6/7 阻塞/释放；不把该项冒充实际 queue 使用验证。

## Known Follow-ups

- Texture / Animation 的 Owner-aware 容器迁移。
- Asset GUID 的跨进程 Snapshot 关联。
- Object / shared_ptr 控制块分配归因。
- 外部 Native Resource 和共享 ConstantBuffer Page 的独立策略。

## Outcomes

M0–M3 独立验收通过。M4 最终 Engine/Editor 构建与数值验收已通过；用户已明确接管两套主题的真实操作、截图和图片检查，整体待用户 UI 验收，不归档。

## Resume Protocol

用户自行进行 UI 验收，未经新指令不重启自动 UI 操作。代码与数值报告见 m4-validation-results.md，用户核对清单见 m4-user-acceptance.md。
记录用户的实际 UI 验收结果后再完成 M4 并归档；目前没有截图/视觉 PASS 声明。

M1 局部开销：1000 次轻量 Tag telemetry 中位 2188 us（2.188 us/次）；6000 次 allocate/free 的32/256/4096/8192字节 owner 中位115720/41030/31923/37788 us。范围波动较大，详见原日志；不是新增Tag counters的前后A/B，更不是整Editor帧开销。

M2 最终证据：build-fixed.log / fixture-final-build.log / telemetry-confirm-build.log；mesh-owner-smoke.log=88/0，asset-heap-smoke.log=41/0，telemetry-final.log=91/0。首轮三项旧Payload测试依赖unowned容量偷取，已改为目标容器先扩容后缩size的真实retained-capacity断言，最终通过。

## Stop boundary — 2026-12-02

用户指令：M3完成后停下。已执行：M3验收、证据归档与进度更新；未开始M4，不自动继续。GPU样本Owner692关联6笔placed Allocation，总393216 B，实际adapter为GTX1050；详见m3-validation-results.md。

## M4 resume — 2026-12-02

用户明确要求继续 M4，撤销先前阶段边界停止。已读 README/progress/M4 与 UI/渲染验证契约。
- [ ] 有界 ObjectId join、bulk CPU Owner 与 per-domain coverage。
- [ ] Overview/CPU/GPU 原生 UI 与 Snapshot 有界 same-session Owner A/B。
- [ ] 同一进程 Mesh 完整四域报告、数值/截断/不可用测试与采集成本。
- [ ] Engine/Editor Debug 集中构建及真实 Light/Dark Editor smoke/截图。

### M4 implementation checkpoint

- DTO/bulk CPU owner capture、typed ObjectId 四域 join、per-domain coverage、Unowned nullable subtotal、process session 已实现，未验收。
- Overview Per-Tag、CPU Owners/Inspector/单次 Allocations filter、GPU Resource/Heap Range 身份与 Snapshot Owner A/B 已接入原生 UI。
- Snapshot 只保存有界汇总；raw GPU Allocation/Heap vector 通过 swap 释放容量，不只是 clear。
- 新增 `memory.inventory(domain=object_memory)` 对已捕获 snapshot 做有界投影，保留 null 与覆盖说明，方便审查真实 UI 数据。
- 同会话集成测试输出 Mesh 四域 CSV/JSON/MD，覆盖缺域/重复/截断/session/存储容量及采集成本；F 盘独立 Editor driver 已准备但未运行。
- 编译前静态检查通过。下一步集中 Debug 构建，再运行 numeric gates 与真实 Light/Dark UI smoke；当前无运行/截图 PASS 声明。

### M4 pause checkpoint — 2026-12-02

用户要求“先暂停”。已中断当前构建并停止子代理；确认没有残留 cmake/MSBuild/cl/link 进程。未启动 M4 runtime tests 或 Editor。
- Engine Debug 已构建通过；MemoryAccountingIntegrationSmoke 已编译链接通过，但未运行。
- 首轮测试与 Editor 编译中的私有 MemoryTagToCString 调用已改为公开 MemoryTagToString。
- Snapshot JSON summary 使用的 optional_number lambda 已移到循环外，修复作用域编译错误。
- 最新集中构建 build-fixed-02.log 在 Editor 编译阶段按用户指令中断；不能声明 Editor 或整组构建通过。
- 证据目录：F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/。保留 build.log、build-fixed-01.log、build-fixed-02.log。
- 恢复后先重新运行原 Debug target 组；成功后运行集成/回归、真实 Light/Dark UI driver、图片人工检查，再补最终报告和架构文档。

### M4 second resume checkpoint — 2026-12-02

用户明确要求“继续”。集中 Debug target 组已成功（exit 0），见 M4/build-resume-01.log，包含 Engine、Editor、Integration 与全部 focused smoke/RhiValidation。
源码复核发现 unavailable 来源的陈旧 coverage counters 未被忽略；已修正并新增四域 stale counts 与 payload summary-only 两条断言，待增量重编译。
数值测试正在运行上一份成功构建的程序；运行后会对上述修正重编译并重跑 Integration。真实 Editor UI 仍未启动，不宣称截图/运行验收通过。

### M4 numeric checkpoint — 2026-12-02

最终增量构建 build-final-01.log 已 exit 0；修正后的 Integration 37 checks / 0 failures、exit 0，见 integration-final-01。
本轮回归：MemoryOwnerAllocatorSmoke 42/0、AllocatorAdaptersSmoke 1711/0、MeshMemoryAccountingSmoke 88 PASS、AssetHeapContainersSmoke 41 PASS、
MemoryTelemetrySmoke 91/0、GpuOwnerAccountingSmoke 46/0；实际 GPU-HEAP-LIFETIME 34 checks PASS、exit 0，D3D12 errors 0。
RHI workspace integrity 8/8 unchanged；GBV disabled，本轮不宣称 DXR-supported 或 Release 验证。数值总报告：M4/numerical-validation.md。
GPU 负载串行测试已结束，现开始独立 F 盘 Rendering Showcase Editor 的 Light/Dark 原生 UI 验收，截图待人工检查。

### M4 user-owned UI handoff — 2026-12-02

用户明确：“两套主题的真实操作、截图和图片检查 我自行完成”。已停止自动 UI 验收，不再重试。
- Engine/Editor 最终 Debug 构建与数值 gate 保持 PASS；完整 Mesh 四域、统计验证和采集开销见 m4-validation-results.md 与 F 盘 numerical-validation.md。
- 自动 UI 三轮未完成：01 CLI 引号、02 workspace RPC 不负责首次创建 dock、03 原生菜单操作未实际创建目标 dock。
  这些是测试驱动观察，不据此认定产品 UI 通过或失败；没有产出 PNG，未完成 Owner/Snapshot/两主题真实验收。
- ui-03 owned Editor PID 45452 exit 0、driver exit 1；本轮 Editor/Python 已全部退出，theme_restored=true。
  三轮保护检查均通过，ui-03 模板树未改变、changed protected files=0；证据保留在 M4/ui-20261202-01 至 03。
- F 盘自动 UI driver 尚未端到端验证，不作为通过的 smoke 提交；手动验收入口与核对项见 m4-user-acceptance.md。
- 状态：Ready for user UI acceptance。所有 Acceptance Criteria 通过之前留在 active，不归档、不声称 M4 全部完成。

### Owner interaction follow-up — 2026-12-02

用户要求 Owner 单击选中、双击跳转。已拆分 Inspector selection 与 allocation activation：单击不清 Search、不改 Owner filter、不采集 allocation、不切页；
双击才执行原有手动 allocation capture/filter/跳转，并在 Search 清空后的重建中按原 Owner 行恢复选中，防止返回 Owners 时高亮错误对象。
UITableElement 复用 Widget 原生 double-click 事件及表格现有行列命中检测，调用可选 TableDataSource::OnCellDoubleClicked；表头/空白/滚动条不激活。
此次改动未涉及内存统计口径。首轮 Debug 构建在 Engine PDB 写入处 LNK1201 失败，日志 M4/owner-click-build.log；磁盘空间充足，
发现用户 Debug Editor PID 61244 仍在运行，已请求用户关闭后再续建，不终止用户进程。真实 UI 交互仍由用户验收，不启动 Editor 或截图。
用户随后明确“等下编译，还有其他调整”：暂停后续构建，保留本轮交互修改；等待补充调整后合并处理、集中编译。目前 Owner 交互改动尚未通过最终构建。

### Snapshot layout / wrapping follow-up — 2026-12-02

用户截图指出 table 与下方详情不可调整高度、详情长文本横向溢出，并要求 SplitView 仅可见分隔线缩至 70%，命中范围不变。
- Snapshot 内容视图（Object distribution / A/B）与底部详情改用纵向 SplitView。底部详情自适应高度并可滚动，Export 行留在底部；保留原 Treemap/table 内层 Split。
- 普通 Text 没有按可用宽度自动折行，只处理显式换行。提取 Tooltip 现有 UTF-8/字形实宽折行算法到 TextRenderer::WrapTextToWidth，Tooltip 复用。
  Snapshot 详情按实际 ScrollView viewport、字体/字号/revision、DPI scale 缓存重排，保存原文，移除固定 42/68/82 高度限制；先以无条宽度判断是否需要滚动条，
  再按最终 viewport 重测和布局，避免旧滚动条滞留，且只按最终内容高度 clamp scroll offset。
- Object distribution 的 selection details 和 Owner A/B inspector 仍按各自模式显示；Unavailable/Partial 等统计内容和导出数据不变。
- SplitView 只在 RenderImpl 中把分隔条沿厚度方向居中缩放 0.70：6 → 4.2。CalculateSplitBarRect、布局留白、hover/cursor/hit-test/drag 仍使用完整 6。
- 已更新手动验收清单与 UI 架构/设计契约。按用户“等下编译”要求，本轮不编译、不启动 Editor、不截图；Owner 与此次布局改动均待集中构建和用户 UI 验收。

### Generic Text auto-wrap follow-up — 2026-12-02

用户要求普通 Text 自动换行并替换相关手动折行，取代上一个 Snapshot 专用实现。
- 普通 Text 增加 SetAutoWrap / SetWrapWidth 及对应反射属性（默认 false/0，旧 WidgetAsset 缺字段继续使用原行为）。原文、事件、序列化和复制不插入软换行。
  布局缓存分离 display text 与 source byte offsets，点击避开 UTF-8 continuation bytes，选区按显示行映射原文；源内容改变时清除旧选区。
- UIElement 新增可选 MeasureDesiredSize(available_width)，默认转调原无参接口。LinearBox / Canvas / Border / CollapsibleView / SplitView / ListView
  传递实际宽度，水平 Fill 分配后重测 Auto 高；ScrollView 每轮从无条状态求解 bars，稳定后才 clamp offset，避免旧宽度/滚动条滞留。
  Text 无参测量保留最近宽度，显式 -1 用于无约束初测；GraphicsAnalyzerSummaryText 增加宽度重载，保留其 24 高单行省略语义。
- 删除 SnapshotDetailsText / SnapshotDetailsScrollView，Snapshot 长说明改普通 Text auto-wrap + ScrollView；删除 CPU Inspector 的固定 44 字符手工折行；
  Tooltip 不再预先改写字符串，而用普通 Text 自动换行/宽度上限测量。表格保持自绘/虚拟化，通过同一内核处理折行与 max_lines 截断。
- 共享 TextWrapResult 保留 UTF-8 边界、硬换行/空行/尾换行，提供单调 display→source offsets；单字超宽至少前进一 codepoint、不额外制造尾空行。
  表格传 max_lines 早停并保留省略号，截断映射只覆盖已消费原文前缀；前缀测量按 UTF-8 指数扩界/二分，不为显示一行先布局整个长后缀。
- 已准备 TextWrappingSmoke 与 CMake target，覆盖纯折行/原文映射；同时准备现有 UISliderHoverSmoke 的布局回归。未编译、未运行，不能声明测试通过。
  已完成两轮只读源码复核和 scoped git diff --check：原文/显示偏移、UTF-8点击、宽度缓存、最终 child width、滚动条状态、旧字段默认值及单行摘要兼容。
- 继续遵守用户暂缓编译和自己 UI 验收的指令。后续集中构建应更新正常 reflection codegen（不手改 generated），至少包含 Editor、TextWrappingSmoke 和 UISliderHoverSmoke，
  然后只运行相应最小回归并保存 F 盘证据。此前 M4 numerical/build PASS 是整改前证据，不覆盖这些最新 UI 改动。
