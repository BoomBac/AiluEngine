# M2 — GPU Resource / Pool / Heap Explorer

> 2026-12-01 用户修正：所有界面改为已有原生 UI；删除旧 ImGui 面板。原文 ImGui 控件/ID 验收改为等价原生 Dock/控件验收，遥测与阶段编译约束不变。

## Purpose / Scope
基于 DXGI、现有 inventory 与 GPU allocator ledger 组织 GPU 调试。实现资源列表、池和真实物理内存布局，不改变底层分配或回收。

## Implementation

### T2.1 数据接口
先检查 GPU Physical Memory Allocator 任务实际交付；优先复用其 M5 统计/快照 DTO，不强制命名新类型，不引入 DX12 SDK 到 Editor。若确实缺少只读接口，按最小范围在 MemoryDebugService/现有 telemetry types 增补。
- Resource identity：Gpu handle index/generation + native version/实际 native ID（不能只按 name/address）。一个 wrapper 可能对应多个 native，retiring old native 也可能不在逻辑 registry；未知关联明确标记。Allocation ID、Heap ID 为独立稳定身份；Dedicated 不伪造 placed offset。
- Heap ledger：class、id、capacity/live/retiring/free、最大连续 free range、free range count、cached empty、allocation/range 记录。Range 使用 64 位 byte offset/size/alignment，half-open [offset,end)；验证边界及互斥。若存在额外 reserved/unclassified bytes 单独列出，不虚构 free range。
- GPU allocator 尚无 ledger：GPU Resources 与 Pools 正常显示，Heap tab 显示 unavailable 和依赖说明，保留接口接入点；禁止填 HTML 样例数据、推测 Heap 或从 resource size 反推 offset。标记 `BLOCKED_GPU_LEDGER` 仅限真实 Heap 集成，不阻塞可独立的其它界面交付；不可宣称整项完成。

### T2.2 Resources
参考 HTML GPU → Resources。可排序表格：Name、Type、Owner、Logical Size、Allocation Size、Heap/Backing、State、Lifecycle；search、type/ownership/lifecycle filter，默认 size desc。支持点击进入 inspector：desc、mips、layers、format、usage、generation、创建/最后使用帧、retire fence 等真实字段。没有的字段用 N/A。
- Inventory 从一次 immutable snapshot 获取，长表 clipper；避免每次排序重新采集。若只能分页，使用 stable snapshot ID/有界全量或明确只筛选当前页。显示 returned/total/truncated 与 stale time；不把当前页 TopN 当全局 TopN。
- 资源到 Heap 的定位只用真实 IDs，资源存在多个 allocation 时列出全部关联；无关联时按钮禁用并显示原因。外部、swapchain、shared、dedicated 保持原身份。

### T2.3 Heaps
参考 HTML GPU → Heaps。左列 heap list 与迷你堆条；选中 Heap 在主区放大实际 byte-offset 布局，下方 range 表，右侧 inspector（live/pending/free/dedicated 及 alignment/fence/资源关联）。
- 每段 x = offset / capacity，width = size / capacity；画完整 half-open 区间。使用 DrawList、clip rect、tooltip；极小段可做视觉聚合/放大但不能改变实际位置/统计。缩放/拖拽不是首版必须；只需条形图、hover、选择、双向定位。
- 颜色：Live blue、Pending Fence amber、Free neutral、Unknown/unsupported neutral hatch；选择描边，含状态文字，不靠颜色唯一表达。不同资源使用同一 allocation 时不重复画区间。
- `external fragmentation = 1 - largest_free / total_free`（total_free=0 时 N/A）；不能跨 Heap 把最大区间合并，不等于 wasted bytes，也不保证给定 alignment 可用。CPU fixed-bin 不使用此公式。
- 数据快照只在进入或刷新时捕获 heap summary；只选中 heap 才拉 range details，支持 stable selection/expired state。无全量 native-resource 扫描与 GPU idle。

### T2.4 Pools
参考 HTML GPU → Pools。分组显示 FrameResource Texture/Buffer、RenderTexture、Upload、Readback、ConstantBuffer、Descriptor 与真实新增 pool。区分 Used、Capacity、Cached、Pending Fence、slot、completed/pending fence；单位随域区分（descriptor count 不做 byte 统计）。
- `_shares_backing/_backing_group` 指示逻辑子视图；Pool 与 Heap 可能同一物理存储，不将两者相加。GPU Resource logical sum / placement occupied / heap capacity / DXGI current usage 分开命名；禁止以 `DXGI usage - heap capacity` 断言未追踪显存。
- 选中池查看真实可用 detail；没有 pool member inventory 时不通过名字猜归属。全局 used/capacity 只在同一可比的 backing domain 求和，否则分列。

## Acceptance Criteria（本阶段静态门禁）
- [x] Resources/Pools/Heaps 三个子视图及过滤、排序、选择/空状态可达，资源/heap 双向定位有明确可用性判断。
- [x] 人工核对最小 synthetic fixture（可作为纯数据 helper/test；不进入生产 UI）：64 MiB heap = 32 live + 8 retiring + 24 free，free ranges 8/16，largest=16，fragmentation=33.3%；零容量/全满/全空/非连续对齐/超过 4 GiB offset 均不溢出或除零；截断 inventory 不冒充全局统计。
- [x] 确认 telemetry 未经 UI 修改 native lifetime、无 WaitForGpu、无每帧全量扫描、无 DX12 include 渗入 Editor。`git diff --check` 通过。
- [x] 若真实 allocator 未到位，记录 BLOCKED_GPU_LEDGER 与具体所缺字段；其它功能 static gate 通过后进入 M3，最终运行时必须单列 blocked（不能把 fallback 当 Heap PASS）。

## Validation / Outcome
M3 一次运行验证 GPU 资源搜索、Pool 单位、真实 heap 选择与 range/资源定位（若有）；可选用小型场景产生 pending/free 状态，不专门引入 GPU stress。若 ledger 不可用验证 N/A fallback，保留后续联调事项。

执行结果（2026-12-01）：COMPLETE。采用用户最终要求的原生 UI。静态/构建/运行分层证据、必要修复和未测边界见 progress.md 及 F:/AiluEngine/TestArtifacts/MemoryInsights/20261201-01/report.md。
