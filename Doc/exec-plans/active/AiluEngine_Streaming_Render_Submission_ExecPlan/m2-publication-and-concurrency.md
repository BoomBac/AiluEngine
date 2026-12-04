# M2 — Resource Publication & Concurrent Ownership

> 前置：M1 PASSED。仍不默认启用完整同帧流式消费；采用可控并发验证场景证明安全设施。

## Current Milestone / Progress

**最新状态：PASSED（2026-12-04，M2-01～06 正确性门禁闭环）。** M3按用户“先不进行M3”保持NOT STARTED / USER-DEFERRED。
最终证据目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_acceptance_20261204_01\`，总索引 `acceptance-summary.json`。
最终Engine `b572133f029c22f67a62d3cc2b998dad769fb6a1a8250dec32516ed4adde48d0`、Editor `65ddc599d518d9c5db8bd2c084db0eda5ece9de88fdd4700439b0c7b27defc56`；Debug构建/最终增量均Exit0。

| 门禁 | 闭环证据 |
|---|---|
| M2-01 | inplace01 Registry并发发布/跨页/generation/静止期退休/capacity/Inventory smoke PASS；相关冻结源码未变 |
| M2-02 | Geometry normal/GBV四场景真实旧red/新clear、BUFFER-DYNAMIC、初轮RESIZE-CHURN PASS；最终DLL预热OffscreenResize与真实多窗口resize/capture PASS；1000-visible三配置对旧版场景RMS/max_abs0、scene_draw_count2001 |
| M2-03 | STATE-LIFETIME10000、FRAME-POOL12实际GPU gate/slot与RT/buffer复用、Geometry submitted/native reader退休后worker复用 PASS |
| M2-04 | 实际GRAPHICS-CAPTURE三模式及metadata EndFrame后保活/导出、OffscreenCapture/Pending/Scene/Graph两模式均PASS |
| M2-05 | 新CMD-FLUSH normal/GBV真实DX12前缀/后到组/阻塞GPU fence时返回/readback/失败取消/不提前EndFrame；CMD-POSTSUBMIT、CMD-RESIZE-STOP与STATE-SUBMIT-FAILURE补stop/failure PASS |
| M2-06 | 统计snapshot/partial drain/abort与实际telemetry PASS；新production SubmitShaderUpdate红蓝像素四模式/CDB、最终async复测、真实Dock worker停启/正常退出、双主题UI-only90帧均PASS |

所有完成的GPU门禁errors0/message evidence完整；queue reload与最终多窗口CDB cpp/AV/D3D12 errors0、Editor/debugger Exit0。逐例保留各自hash，不把早期cohort伪称最终DLL全量重跑。
首次多窗口FAIL保留；修复hidden Dock标志传播与WinWindow.SetPosition重新显示。最终退出50.7s，无强制清理；45s dump采样在CRT/STL atexit析构，不在GPU fence等待。
末轮RHI RESIZE-CHURN冷启动240s超时尚未进入用例断言，不计PASS；原同case PASS与最终DLL预热Editor OffscreenResize/实际多窗口补足已完成覆盖。
用户要求前台窗口诊断USER-SKIPPED，隐藏保护保留；性能采样及原冻结workload精确89→12/A/B仍USER-DEFERRED。DXR/关闭SDK/未触发FSR专属运行N/A，不扩称SDK业务PASS。

### inplace01 已验收实现与历史cohort

**inplace01当时状态：IMPLEMENTED / VALIDATING。** 用户要求按安全 UPLOAD 原地更新方案恢复 UI job，随后明确更新为“完成后编译验证”。
证据目录为 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261204_inplace01\`，汇总 `validation-summary.json`。
Engine SHA256 `9e4680b8241e24b50016a0d43461a0d24276990b3412939f59214b9451ac4f50`：集中 Debug/定向测试重编译、CPU5/GPU10 均 PASS，
Geometry normal/GBV 各 VB/IB × pending/submitted 四场景真实旧red/新clear读回通过，worker原地填充/冲突拒绝/退休后复用通过，GPU errors0/完整InfoQueue message证据。
后台 Dark/Light 每套六个静态UI区域与旧同场景逐像素一致，88/90 draws；Popup真实画面已查看。Editor Exit0、前台占用观察0、无强制清理。
CDB120 C++ first-chance/AV0，Editor/debugger Exit0；Main TID50640、UI Record TID53904，确认实际 worker 路径。
初次Geometry normal/GBV 的旧IB夹具只留裸COM引用，错误要求必然COW；补显式binding snapshot与VB夹具对齐后重编译复测PASS。初次失败日志保留，未放宽旧数据断言。
下述 f94590ba 是此前串行 UI 临时修复的历史证据，不覆盖当前新源码。

动态 CPU 映射 VB/IB 在容量内、无 GPU-stream/bindless 别名、当前 backing 无外部 snapshot/native 读者时，直接写原有映射和 CPU shadow；
前置检查只有既有 metadata 锁、缓存字段/边界和 owner 引用数。SetData 不扫描队列、轮询 fence、等待 GPU、重新 Map、创建新数据版本或重建资源。
若共享当前 backing，Main 仍走原有 COW mutation，job 拒绝；创建/扩容/layout/未跟踪别名保留资源变更边界。
同一个 backing owner 被 CPU packet 捕获，native Draw/BLAS/legacy Index 再保留到真实 fence 完成；NewFrame 在 slot wait 后一次性清理已完成 native owner。
UI Record 已恢复单 job 并行，Main 等 promise ready 后 Get 传播异常；异常退出也 join job、清未提交 packet、归还 UI CommandBuffer。
Widget cache quad/rect 改为每 slot 独立，popup DrawerBlock 在 Prepare 预建。未来运行验证仍必须后台，性能复测仍 USER-DEFERRED。

以下记录为前次串行 UI 修复及其更早的历史 cohort，不能用于宣称当前源码已通过。

2026-12-04 本机续跑补充：后台 Editor 验证已确认一个此前 targeted 未覆盖的真实异常。UI frontend `record_ui` 被派发至 JobSystem worker，
动态 VB/IB 更新违反 Main ownership；CDB 捕获 `VertexBuffer::PrepareLegacyMutation` 的 e06d7363。异常被 future 接住但未被调用方读取，
导致 draw_command_count=10、窗口 capture 300 帧未命中，普通 Editor 仍 Exit0。已改为 Main 录制 UI frontend，后端 Graphics Jobs 保留。
修复后 Engine `f94590ba2067616959167ebbe66e2e096aec44ee05fecb83780c75b73d5eeec9` 默认 Debug、最终五 CPU smoke、后台 Dark/Light 原生窗口及 CDB 120 帧全部通过：
每套主题六个静态 UI ROI 与旧版同场景对照 RMS/max_abs 均为0；两次窗口 capture completed/Exit0/error0，前台占用观察0；CDB C++ first-chance/AV为0、Editor/调试器均Exit0、无强制清理。
此证据只覆盖本轮空场景和窗口组成；完整 Editor 模式/业务场景、热更新和多窗口等验收仍需补齐，不将其扩大为完整视觉或原冻结 workload 的等价性能验收。
当前根目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261204_resume01\`；本机缺少下文历史 M2 产物及冻结 CPU fixture，保留历史记录但不能视作本机复验。
上述历史cohort当时M2未通过；本轮最终门禁闭环见顶部。全程后台要求保留，性能USER-DEFERRED，M3按用户要求不进行。

以下为此前 cohort 的历史记录；本轮状态以以上段落和 progress.md 为准。

**M2 IMPLEMENTED / VALIDATING（2026-12-04）。** Engine `8628001c7b347e0c27980830fa305ce1f600306e9a4a589c3b2b87be86890f7f` 的 cpu-03 五 smoke、rhi-05+06 合计 15 normal/5 GBV 全 PASS、完整 store/0 errors；真实 GPU capture/Dashboard/FullFrame 已通过相应层级验证。旧 cohort 不覆盖后续代码修改，最终收尾与 Editor 绘制差异仍未全部验收。
最终代码收尾与targeted验证已完成：`build-final-cpu-upload.log` PASS；Engine `0a52662cef7c3c268ba5a8a3b693512d482af4e8035c3fa8e15eb99d743e90dd` 的 final-01 五CPU+六RHI全PASS，restart-final PASS。用户暂停性能测量，不再启动；性能 **USER-DEFERRED**，不是产品失败。修复后真实Editor draw89→12与完整视觉仍待确认，M2保持VALIDATING、不进M3。
前三次启动因审批服务 HTTP 403 未执行；第四次已放行，原阻塞解除。Texture atomic 运算改 fetch_add/sub 后完整 `build-debug-02.log` PASS；geometry oracle 改复用 Cube layout 解决未导出 ctor 链接问题。证据根目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\`。
不得标 PASSED、进入 M3、迁移到 completed 或把 M1/baseline 旧二进制的结果算作 M2 验收。

## Purpose / Scope

消除同帧 frontend/backend 重叠的真正障碍：Registry 可见性、资源版本、共享可变对象、调试数据、即时路径与统计。新增设施必须在 M2 独立测试，不能等 M3 随机跑场景来发现 race。

## Baseline / Relevant Files

`GpuResourceRegistry::Add/Resolve/Sync/Release/Retire/TakePendingReleases`（GpuResource.h/.cpp）；`CreateResource/Sync`、`ProcessGpuCommand`、`CommandGroup`、`D3DCommandBuffer`；`FrameResourceManager::NewFrame`、`RenderGraph::PrepareResources/Execute/EndFrame`；`MaterialDrawState`、`ComputeDispatchSnapshot`、`BufferDataVersion`；`RenderingStates`、`FrameCaptureService`、`ImageCaptureService`、`DescriptorManager`、`ImGuiRenderer`、Shader/PSO 相关文件。

M2 前 Registry `_slots` 是可扩容 Vector，`_published_slots` 指向其存储，`Sync()` 同时发布、退休、回收，Resolve 无锁且禁止与 reader 并行。
本轮已改为稳定分页与显式逐资源发布；帧内后续 Graph/UI 新增资源不依赖帧开始时一次 bulk Sync。以下任务定义保留为验收依据，当前实现事实见本节和 progress 的 owner 审计表。

## T2.1 — Registry：稳定地址、add-only publication 与静止期 retirement

已选择稳定分页 slot + 独立新增发布，保持现有 Handle/Generation 与 Adopt ownership。固定目录 4096 项，每页 256 slots，最大 1,048,576 slots；页懒分配，超容量显式失败。尚未实测资源高水位或热路径开销。

```text
Allocate handle / Add (pending owner)
    -> finish wrapper initialization / establish creation request
    -> publish initialized slot (release)
    -> admit dependent CommandGroup
    -> Resolve (acquire) / backend native create / versioned access
    -> retirement request tagged with actual submission fence
    -> no Resolve readers: invalidate generation, detach retired owner
    -> GPU completed fence >= retire fence: destroy outside lock
```

### 存储及内存模型

- Slot 的地址必须在任何已发布 reader 存活时不变。建议固定大小 page（例如 256 或 1024 slots，作为可调实现参数），页目录本身也稳定；可用固定容量原子 page 指针表（容量基于实际资源高水位，明确记录上限、溢出失败且不得静默 wrap），或简单的稳定分段目录。不要把可扩容 Vector 的 data 指针改成 atomic 后继续扩容。
- Page 完整初始化后以 release 发布，Resolve acquire 获得有效 page。新 slot 先构造 owner、generation 等字段，再以 release 发布 alive；reader 先 acquire 读取 alive，再访问对应字段。发布后直到安全退休点，不修改 reader 可见的 slot generation/owner。无读者时才复用 slot/page；Shutdown 统一清理 page，避免复杂 hazard pointer/RCU。新页、空 slot 的初始化必须与遍历/统计同步，已有 alive slot 不能被重新构造。
- 现有 `_pending_adds` 可保留，以 mutex 序列化 handle 分配与 pending mutation；把 `PublishPendingAdds()` 与 `RetireAndCollect(completed_fence)` 拆成不同语义。保留 `Sync()` 作为静止期组合入口（若确实还需要），明确断言没有 reader。新增并发发布操作绝不执行 generation 回收/retirement；`Retire`/`Release` 在录制期只生成请求。
- 在 ingress 发布前确保**本组所有依赖**已进入 published registry。不能简单在 `Push()` 内无条件 publish 全部 pending，因为后台 Add 可能刚构造 wrapper、尚未完成初始化；逐一确认生产路径的初始化/所有权转移。选定明确协议：新资源 ready-to-publish 后进入 publish pending，由组 seal/ingress 的安全顺序发布；允许资源创建命令指向 wrapper 已发布但 native 未创建的状态，后端 upload 仍是串行边界。若 Add 是已完成 wrapper 初始化的线性化点，需要证明调用链（Name/native setup、创建请求）与后端 reader 无冲突；否则增加最窄的 ready publication 操作。对使用外部/后台线程的 producer 同样成立。
- **可 Resolve ≠ native resource ready ≠ GPU copy complete**。保留当前 IsReady/创建 fence 的语义；依赖 upload 的后续 CPU native recording 要等待前序 upload 已成功录制/提交，而不是仅依赖 Queue 顺序。用真实 submitted fence 关联 SetCreatedFence 等路径，避免提前提交/外部提交竞争后预测 `_fence_value+1` 失准；对已有预测值逐个审计并在必要处改用 actual submit callback。
- 保留已有 generation 校验、pending add→release、release/retire 的可观测顺序、resource owner pin 及状态追踪退休。已经发布的资源即使 CPU owner 消失，也必须让已入队尚未录制组能 Resolve；退休不得早于所有可能引用该 handle 的 CPU 组完成且获得正确 GPU fence。禁止在帧 N terminal 捕获到属于 N+1 的 release 请求而提前退休；M3 将明确归帧，M2 先建立 staging/owner 契约。
- 统计 Snapshot、CaptureStats、Clear、已退休集合、free handles、边界 Debug assertions 一并调整；析构仍在锁外。测试并发发布期间 Resolve 旧 slot，避免扩容 invalidation。不得在 Resolve 热路径引入全局锁或无界复制整个 registry；实测开销变化。

已实现接口与限制：

```cpp
bool Publish(GpuResourceHandle handle);       // only this fully initialized wrapper; concurrent readers supported
void PublishPendingAdds();                   // compatibility only: quiescent, all producers finished
void RetireAndCollect(u64 completed_fence);   // only at verified CPU quiescence
void Sync(u64 completed_fence);               // compatibility composition; never a concurrent bulk-publish entry
```

`Publish` 不做 generation 回收/retirement；不能把原 Sync 的危险操作放回并发发布入口。

- `Add/AdoptGpuResource` 默认 staged；构造即可完成初始化的工厂用 `PublishGpuResource`，需 Name/CreateResource 的入口在准备完成后发布指定 handle，创建命令可引用已发布但 native/GPU 尚未 ready 的 wrapper。
- 页指针与 alive 采用 release/acquire；`Resolve` 不加全局锁。`ReadScope` 覆盖整个 raw borrow/job，不只覆盖 Resolve 调用；并发新增/Publish 可继续，generation/owner 仅在 CPU 无读者时改变。
- `RetireAndCollect` 在 Main 已 join/drain 安全点拆离旧 owner、递增 generation 并允许 slot 复用；旧 native owner 仍独立留在 retired 集合直到真实 GPU fence 完成。乱序 fence 不受队首阻塞；最大 fence sentinel 不算完成；析构在锁与 quiescent writer gate 外。
- Inventory 在短 registry 锁内复制 raw borrowed entries，解锁后持完整 ReadScope 获取 resource metadata 锁并读取 name/native desc，避免 metadata→Publish 与 registry→metadata 相反锁序。
- 正常生产不使用 bulk Sync；Destroy 的兼容调用必须已停止 worker/生产者并完成 GPU 使用。Runtime gate 拒绝 active readers 与退休/Clear 重叠，不能把这个拒绝当作可忽略错误。

## T2.2 — Packet/资源版本/所有权审计

列出实际调用点与线程 owner，在 progress 记录简短审计表（不生成庞大新规范）。对每个共享数据明确：immutable snapshot / owner-thread-only / synchronized mutable / serial barrier / deferred retirement 五类之一。以下为必查：

| 对象 | 风险 | 处理原则 |
|---|---|---|
| CommandDraw、Dispatch、DispatchRays | shader、material、binding、global resource、VB/IB/native state 可能被重新查询 | 复用现有 MaterialDrawState、binding snapshots；仅补缺失值/引用，禁止 worker 读前端可变容器 |
| `BufferDataVersion`、CPU/GPU Upload | SetData → Draw → SetData → Draw；提前消费可能看到后一次值，Upload page 扩容/Reset | 捕获所用版本及 owned data；复用已有 version resource，frame slot 未完成前不 reset；同组/跨组交错做数值测试 |
| ResourceUpload / native create/update / PSO | 录制期修改 wrapper/native handles，frontend 同时查询；Ready 变化改变业务结果 | 保留 serial upload；发布契约和快照保障读写，不用全 GPU wait；native PSO worker immutable inputs，shader reload 保留 frame-end |
| RenderTexture/RT lease、Transient Pool | frontend 返回 pool lease、backend 尚未持有/提交，或名称/状态被覆盖 | packet lease 转移、实际 fence retire；当前 slot 内保持生命周期，不新增跨帧复用 |
| ConstantBuffer/FrameAllocator/FrameUpload | CPU 前后端并发写 active arena；潜在 shared cache / reset | 同一 frame slot，核对所有 alloc/free/reset、page metadata、buffer data 的同步；必要时仅对共享 allocator/缓存 owner 做局部修复 |
| `RecordNativeCallback` / SDK interop | 捕获 stack reference、mutable RenderPassContext/Scene/camera、外部 fence 被重排 | 枚举实际 callsites；用值/明确 owned immutable ref；必须串行的保留边界；不为回调发明复杂任务系统 |
| `ReadBackAsync` / ImageCapture / GPU timer | callback 在不同线程运行，数据/计数跨帧，副作用或析构 race | 维持已有回调发布点，使用 owned readback snapshot，避免前后端同时 Tick 可变 session；审计 reentrancy |
| ImGui / window backbuffer / resize | ImGui::GetDrawData/descriptor producer、多个窗口 Present/Resize | Main 完成 UI 前 backend 不得读 draw data；终端独占处理；resize 仅在前端使用 backbuffer 之前的安全点 |
| shader hot reload / global config | native variant、材质缓存、非原子 bool 热切换 | 录制 jobs join + frame boundary 后发布；调度配置每帧快照；不把任意场景改写变成线程安全 |

M2 保持已有即时提交和特殊路径，但要建立进入 streaming 前的顺序保障；发现真实未快照的调用点，不得简单记录 TODO 后继续。若一个低频功能确需暂时走 quiescent path，应明确触发条件、先 drain CPU、恢复顺序，并在 M3 测试。禁止 blanket lock 整帧或频繁 WaitForGpu 造成性能目标失效。

### 当前实现 / Decision Log

- 本轮替代“所有已创建 VB/IB SetData 都 Main+Flush+ApplySync”的限制。新增 native backing 缓存及 reader owner；仅私有 snapshot cache 可在写前释放，
  正在等待回放的 packet 与已录制/提交的 native list 都会使当前 backing 非独占。快路径保持 native 地址、UploadRevision 和 fence 不变，内容 revision 正常前进。
- native list 的 geometry owner 和其他 tracked resource 一同按实际完成 fence 释放；Legacy Index 的 Bind/RequireState 也统一经过 snapshot，BLAS 已走同一协议。
  裸 NativeResource/Resource 借用保留原外部同步契约，不隐式获得这套保护。GPU stream 切换会失效 snapshot/native 缓存，常量计数排除混合 GPU-stream 快路径。
- 动态映射写同步维护 CPU shadow，后续 COW/resize 从 shadow 复制，避免读 write-combined 映射。SetData 热路径不做逐 stream/逐命令扫描。
- 新增四个 raster 子场景：VB/IB × CPU packet pending/GPU submitted-inflight。每例先由真实 worker 原地填充，验证地址/revision/fence稳定；
  pending 保留同一未提交 CB 的 DrawA→Main COW→DrawB，submitted 在 native DrawA 提交后清掉 CPU packet，再验证 worker 覆写被 GPU owner 阻止。
  旧红/新黑逐像素 oracle 完成后清 CPU/native 已完成 owner，再验证 worker 原地写恢复可用。inplace01 normal/GBV 四场景均 PASS。

- `BufferDataVersion` 保持 trivially-copyable POD，捕获 upload page/generation/size；持久版本通过 CommandBuffer → SubmitParams/CommandGroup owner 侧车保活，原生 recording 按快照取具体版本，不能重新读可变 current data。VB/IB/indirect argument、material/compute bindings 的快照链一并迁移。
- 动态 VB 空 SetStream 允许恢复分配；VB/IB native recreation 清 wrapper-owned binding snapshot cache，旧 packet 仍独立持有旧快照，不能因 wrapper cache 滞留或误复用影响后续绑定。
- GPU raster oracle 独立于旧 Map/native 检查：VB/IB各在同一未提交CB中DrawA→SetData→DrawB，逐64pixel旧红/新黑；历史raster-01通过，最终0a52662c增强gate版normal/GBV也通过：SetData fence70→70/76→76、立即Ready、Draw真实inflight、释放gate后2Draw及旧新pixels均1。
- FrameResource frontend upload phase 明确开闭：NewFrame reset 安全 slot 后打开，frontend terminal 建立前关闭；phase 外的 prelude 与 terminal 后 setter 使用 persistent owned upload，避免下一次 NewFrame reset 破坏尚未录制的版本。phase 内仍使用 frame upload 路径。
- `BeginCreation/CompleteCreation(revision, actual_fence)` 防止旧提交回调覆写新创建；ready 由单 atomic fence 派生，0 为 ready、未提交 sentinel 不 ready；内存统计仅按已 accounted 大小增减。Texture metadata/native mutation 的公共入口先在 metadata 锁外 Main prefix drain，再持 metadata 锁修改。
- terminal 在 frontend 建立时捕获 release 请求，post-submit callback 以 actual fence 退休；取消/失败释放 terminal owner 时把未提交请求退回，不能丢请求或虚构完成 fence。
- Shader/Material reload 改由 Main rare boundary 处理；先检查 pending，必要时 prefix drain 再更新。PSO compile 通知改为 mutex MPSC 有界队列，存 handle/id/pass/variant；同项合并，容量 256，超限明确日志+异常，无 Full 自旋。consumer 持 ReadScope Resolve/type 校验；构造期无有效 handle 的通知不排队，Shader::Create adopt/publish 后补发 ready variants。
- Shader 队列源码容量审计：ResourceMgr 固定启动 graphics 集合 135 个 pass/variant，仓内全部 Shader 资产合计 167 个。**135/167/256 不是运行水位证据**；cpu-03 并发/容量 oracle PASS（8628001c），不保证任意项目不溢出或证明完整 Editor 绘制已恢复。
- native callbacks、Capture、Immediate、统计的 owner 见 [progress.md](progress.md)。TLAS build 独立持有 instance upload、scratch/TLAS/BLAS native，DXR/Compute AS 共享 TLAS+SRV owner；BLAS 验证 captured topology/stride/index 边界。8628001c STATE-CORRECTNESS 的同 CB TLAS hit=17/miss=37、GEOMETRY normal/GBV PASS、0 errors；不包含新真实 raster oracle。

### Native / SDK owner 审计（源码，不替代SDK运行）

- `StreamlineSrPass` 当前四个纹理输入/输出均来自RDG transient。`RenderGraph::EndFrame` 的释放只进入 `FrameResourceManager` pending list，
  随slot记录actual fence并在轮回等待完成后才归池；worker完整 `ReadScope` 覆盖callback录制。`StreamlineSR::Evaluate` 再把native AddRef转交D3DCommandBuffer的实际fence owner。
  因此当前callsite不是仅清graph就立即悬空/复用；此结论不授权任意external/import裸指针capture。
- OIDN捕获的 `PathTracingDenoiserInput` 保留radiance/guide对象owner，回调内native refs由 `RetainResource` 保活；Ticket/Retired按真实post-submit fence退休。
- FSR recording lease在 `_on_submitted` 记录实际fence，collect同时要求无recording lease及completed fence满足；没有用预测fence冒充完成。
- 本机GTX1050不支持DXR，OIDN_GPU/Streamline关闭，当前TAA场景未触发FSR专属调用：相应业务运行N/A。以上只闭环M2通用owner/fence审计，不宣称SDK业务或DXR PASS。

## T2.3 — FrameDebugger Capture Metadata

M0 已确认 checkout 的 `CapturePassMetadata` 用 owned graph snapshot；不能把原设计描述中的裸图指针风险误作当前基线事实。本轮继续把 armed/active metadata、record writer、backend finalizer 与 readback owner 分清；仍须测试 `RenderGraph::EndFrame()` 清空/复用后捕获内容不变。

`Test/GraphicsAnalyzerCaptureValidation.h` 的 `GRAPHICS-CAPTURE` 使用真实 D3D12 RenderGraph（三个 graph、12 pass、9 dispatch、15 edges）；三模式已运行，CaptureService 真实 finalize 后由既有纯 const CaptureExporter 导出原生 JSON。Dashboard 解析 55 events/12 pass，Light/Dark headless 渲染并人工查看可读；FullFrame 2872 checks/250 ready images/6852 texels PASS。不是 Tools CPUfixture，也不是完整 Editor 视觉验收；FrameCaptureOwnershipSmoke 单独只算 CPU 元数据层级。

优先方案：frontend 在生成 group 时（仅 capture armed/active 路径）解析出 owned metadata，包含 pass name、type、submission/order index、allow_parallel_recording、输入/输出 access records、resource handles/identity/name、subresource range、load/store、usage 等现有捕获需要的字段。后端根据 owned 数据生成 writer event，避免依赖图指针/已释放 pass。必要资源 identity 用 stable handle 或生命周期 pin，而不是保留可变 graph。不要每帧无条件复制所有 graph metadata；捕获模式不开时零额外深拷贝。

如 M2 无法安全迁移捕获链，可在 `FrameBegin` 确定本帧 capture request，并选择同一 scheduler 的整帧 admission 模式（不保留另一套 scheduler）；必须保证 capture 在前端记录之前 armed，旧元数据在整个 capture 期间真正有效、不得依赖已清理的图。M4 前优先消除这种模式差异；若遗留需明确记录功能限制及原因。不能直接沿用裸指针加“仅捕获时关闭 streaming”而不验证其生命周期。

## T2.4 — Immediate/native bypass 的顺序契约

M2 前 `ExecuteCommandBufferSync()` / `SubmitGpuCommandSync()` 的 Wait/Sync/direct-submit 组合可能越过 pending ingress 或等待 Main 自己 seal。本轮统一 Main prefix drain，随后静止期 RetireAndCollect，再进入完整 immediate ReadScope；Sync 只表示 CPU 录制/提交完成。PSO inline native create 保留不进入退休的特例，避免在 shader consumer ReadScope 内自撞退休 gate。

offscreen `EndFrame` 不无条件 prefix Flush：该做法改变 M1 CMD07 合批/telemetry，已移除。single-thread terminal 经 RunSync 完成后、完整 ReadScope 退出后才 RetireAndCollect；async 仍在 Main RenderPipeline join 点退休。显式 Immediate 和有 pending Shader 更新的 rare drain 保持原有顺序契约。

历史cpu-impact-01无样本挂起定位为pending初始true与WaitPending冲突，改false后restart-02启动/frame0 exactly-once/200轮/error重启清除PASS。
随后实际UI中断已由CDB定位，并在inplace01及acceptance01的有限Editor场景/多窗口/像素对照闭环；原冻结workload精确89→12与性能A/B仍USER-DEFERRED，不用targeted oracle冒充原负载测量。

- 明确 API 语义：Sync 是 CPU 录制/提交完成，不等同 GPU idle。已有显式 `WaitForFence/WaitForGpu` 只覆盖已经提交的 work，不能代替 drain pending group。
- 无 active frame（初始化/停机/明确安全点）：保留直接路径，满足 Registry 与 owner 契约；若存在 prelude 排队且该操作依赖前序，先受控 drain 或明确拒绝未满足的顺序。
- active producing frame：将依赖当前序列的 immediate 工作作为同一 ingress 内的 ordered boundary，使用 `FlushThrough(sequence)` / submission acknowledgement 或等价机制，等待前序 recording+提交和本请求 CPU 完成；不要等待整个 frame Seal/Complete，不让 Main 与 worker 双向循环等待。调用线程亲和必须保持：若 native 操作只允许 Main 执行，先 pause worker at safe sequence、drain readers、由 Main 录制提交，之后 resume；不允许 worker 继续越过该边界。
- 明确哪些低层 native direct submit 是队列内部/初始化/test-only、哪些属于 frame-dependent public API；涉及 `_command_submit_mtx` 只能保证 native serialization，不能保证 frontend sequence。禁止在 streaming active 时悄悄绕过 stream 执行会影响同一资源的业务提交。外部 SDK 私有 queue 保持真实 fence 契约。
- CPU 等 GPU fence 只有业务需要（readback 等）才保留；拒绝等待 future/unsubmitted value。Flush 失败/stop 要唤醒所有 waiters 并传播错误，不以返回成功掩盖失败。不要实现可从任意 job 调用的阻塞式 flush；限制 owner，避免 JobSystem worker 等待自己或 Main join 的循环。

## T2.5 — 统计及快照发布

M2 前 `RenderingStates::RenderData()` 被 Main（RG 前端记录）、后端与 native finalize 共用。本轮拆为 frontend owner-local、recording batch-local（已有 RecordingContext）、backend accumulator；按 frame id 合并，CPU complete 时在 snapshot mutex 下发布 DisplayData 值，不允许 UI 借用可变 accumulator。wall time 与 job duration sum 不混淆，first submit/overlap 保持同一帧身份。

`GpuResourceRegistry::TakeResolveStats()`、capture、readback ticks 同样明确 owner；不要前后端同时 reset。M2 可使用现有测试夹具并行生成已发布 handle、做 Resolve 和 native record，暂不改变正常帧启动时机。

`RecordCommandGroup` 在 ProcessGpuCommand 前 Accumulate sealed frontend stats、GroupCount 与 submission index，因为 terminal 可能在 Process 中自行提交，事后追加会丢计数。新 CPU oracle 与 cpu-03 双线程计数/快照测试 PASS（8628001c）；pending=false 后的 targeted 新二进制回归另记。失败/停止路径丢弃未发布数据。

## Validation / Acceptance Criteria

| ID | 测试 | 判定 |
|---|---|---|
| M2-01 | 受控 CPU reader 持续 Resolve 旧 handle，同时跨页新增/发布；重复 pending add/release、generation reuse | 新资源发布后可见、旧地址/owner 不失效；退休只在安全点；失效 generation 不可 Resolve；page 容量/失败语义明确 |
| M2-02 | 真实 GPU 动态创建 RT/buffer、上传、更新、释放、同帧 SetData→Draw 交错 | 数值 readback 对应各命令版本；无新 invalid handle/skipped draw、native resource lifetime 或 Debug/GBV error |
| M2-03 | 延迟 GPU fence 后强制回收压力、临时 RT、descriptor、FrameSlot | CPU handle/owner 与 GPU pins 分离正确；无过早复用；完成后可回收 |
| M2-04 | 捕获 metadata 后修改/清空原 RG，或验证明确的 quiescent fallback；capture on/off | 原 graph 生命周期不再影响捕获；资源/事件/顺序对应同一帧，正常 capture 可导出和查看 |
| M2-05 | 受控 immediate/flush 中有阻塞前序 job；stop/failure | 前序不能被越过；不会等待本帧 Seal 或未提交 fence；正确传播失败/停止 |
| M2-06 | 双线程统计、shader/资源热更新与共享数据审计 | 计数按帧正确，display snapshot 无竞争；必要 owner 约束已实现，未解决 race 不得进入 M3 |

复用 RhiValidation 中 `CMD-WORKER`、`CMD-POSTSUBMIT`、`DESC-WORKER`、`DESC-BINDLESS`、`BUFFER-DYNAMIC`、`BUFFER-POOL`、`FRAME-POOL`、`STATE-LIFETIME`、`RG-CONTRACT`，按实际修改筛选代表性用例；新增 Registry 并发/flush oracle（门禁中的缺口必须测到），使用同步 gate 而非 sleep。至少一次 `build-debug`、关键 GPU 结果与 Debug/GBV 验证。若环境不能执行真实 GPU，阶段 BLOCKED。

- [x] M2-01～06 通过；Registry 并发发布与静止期退休有可重复证据，热路径无不必要全局锁。逐例索引 acceptance01/acceptance-summary.json。
- [x] 资源新建/更新/退休、Capture、Immediate、统计与共享数据的实际调用点有清晰 owner 约束，受支持路径测试覆盖；SDK专属运行N/A另列。
- [x] 无跨帧前端并行，无新增普通帧强制 GPU idle；sync/async、Jobs开关、offscreen/UI-only及真实多窗口正常路径可运行。
- [x] 更新 progress 决策、失败/超时边界、相关架构文档与证据；M2无未解决正确性阻塞，M3按用户要求不进行。

### 历史 Validation / Blockers / Outcomes（当前以顶部 inplace01 及 progress.md 为准）

| 层级 | 当前结果 |
|---|---|
| 源码静态检查 | `CheckRhiPublicHeaders.py` `errors=0`；`CheckGfxCommandCoverage.ps1` 19 种命令 PASS；`git diff --check` PASS；最终收尾后已重跑 |
| Debug 编译/链接 | 完整 `build-debug-02.log` PASS；显式六 targets 均编译链接通过；后续修复已有增量编译，保持同一 Engine cohort 核对 |
| 新增 CPU smoke / 修改回归 | 最终0a52662c五CPU smoke全Exit0；build-final-cpu-upload PASS；restart-final启动/frame0 exactlyonce/200轮/errorreset PASS。历史cohort保留各自hash范围 |
| RHI / GBV | final-01六项全PASS：Geometry normal/GBV、BUFFER-DYNAMIC、STATE-CORRECTNESS、CMD-WORKER4、DESC-WORKER4；全部errors0、complete callback/message true。历史8628001c 15+5与f21ae1d9 raster保留，不外推Editor/SDK业务 |
| Capture transport / 内容 / 视觉 | 真实 GRAPHICS-CAPTURE 三模式 JSON 导出/55 events/12 pass解析；Light/Dark headless+人工查看可读；FullFrame 2872 checks/250 ready images/6852 texels PASS。不是完整 Editor 视觉验收 |
| SDK / CPU overhead | OIDN_GPU=OFF、STREAMLINE=OFF、FSR=ON，业务场景未跑。impact-01无样本；02 idle300 Exit0但端口17777冲突ERROR拒收；03用既有AILU_BLENDER_LIVE_LINK_PORT=6261并确认listener，idle300 Exit0/error0但draw_count12 vs89、frame36.5323 vs6.9106ms不等价；下一16k被严格CPUidle gate拒绝。无性能结论，复测USER-DEFERRED、不再启动 |

审批阻塞已解除，当前继续 M2 验证。阶段门禁保持未通过，M3 NOT STARTED；不得将局部 PASS、仍在运行的 cohort 或 CPU metadata 测试扩大为完整阶段/视觉/SDK 验收。架构文档只同步当前实现契约。
代码收尾及targeted验证完成：纯CPU更新CompleteCreation(revision,0)、不空submit，static GPUcopy仍actualfence。最终集中Debug、五CPU、六RHI与restart全PASS；证据为同root的 `build-final-cpu-upload.log`、`final-01.log`（FINAL_TARGETED_PASS）、`final-01/results.json`、`restart-final.log`。无遗留运行session。M2仅因真实Editor绘制差异/完整视觉待确认而VALIDATING，不进入M3；foreign PID41072保留，性能USER-DEFERRED。

DESC08 的 fixture 先 warm EndFrame 消费 Main 启动 shader 通知，再安装 Main-controlled gate；严格 cancel/no-submit 断言未改。独立 stats 审阅确认这是隔离启动副作用，不是放宽 oracle。15+5 已通过证据继续保留原 20261203 任务 root，并明确 Engine 8628001c 范围。

### Resume Protocol / 待执行命令

本轮M2实现/构建/验收已完成并PASSED。优先读 `StreamingRenderSubmission_M2_acceptance_20261204_01/acceptance-summary.json`、`source-manifest.json`，
以及inplace01有效几何/owner/捕获证据；不要因恢复上下文重复运行已通过检查。M3按用户要求USER-DEFERRED，不读取或实施下一阶段；全部后台，性能不恢复。

`StreamingRenderSubmission_M2_20261204_resume01` 的 f94590ba 构建、CPU、`fixed/run.json`、`ui-comparison.json` 与
`exception-check-fixed/run.json` / `debugger.log` 只作为串行UI阶段历史证据，不用于替代最新验收，也不重复已完成项。
历史 M2 目录和冻结 CPU fixture 本机缺失；不要按旧 hash 默认已有当前验证。性能 USER-DEFERRED，不启动采样；进程操作先重新发现实际实例，后续验证继续后台。

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target GpuResourceRegistryConcurrencySmoke RenderingStatesConcurrencySmoke FrameCaptureOwnershipSmoke GpuCommandWorkerSmoke GfxCommandLifetimeSmoke RhiValidation
```

以下保留独立回归命令模板，非当前待运行任务；仅在后续代码变化需要时使用acceptance01下的新目录。保存独立日志/退出码/hash，避免Log/Leak落进checkout：

```powershell
$m2_run = 'F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_acceptance_20261204_01\<new_subdir>'
New-Item -ItemType Directory -Path $m2_run
Push-Location $m2_run
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\GpuResourceRegistryConcurrencySmoke.exe'
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\RenderingStatesConcurrencySmoke.exe'
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\FrameCaptureOwnershipSmoke.exe'
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\GpuCommandWorkerSmoke.exe'
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\GfxCommandLifetimeSmoke.exe'
Pop-Location
```

Registry smoke 的容量 oracle 会故意触发一次已捕获的 shader notification overflow ERROR；须对照退出码/断言核实，不将该条预期日志混作真实启动溢出，也不能 blanket 忽略其他 ERROR。

- [x] cpu-03 最终五 smoke 与既定 15 normal/5 GBV 在 8628001c 全部通过；保留各自 hash/store，不扩大证据版本。
- [x] 真实 capture 三模式导出、Dashboard 解析/Light+Dark headless/人工可读与 FullFrame 数值验证通过；不代表完整 Editor 视觉验收。
- [x] build-startup-and-raster / restart-02 / raster-01 真 VB/IB 像素 normal+GBV PASS；保持 f21ae1d9 范围。
- [x] 最终CPUUpload readiness/无空submit修复：Debug、五CPU、六RHI、restart-final全PASS（0a52662c）；GEOMETRY增强gate normal/GBV完整evidence/errors0。
- [x] 本机实际 UI 中断机制已通过 CDB 确认并修复；后台双主题完整窗口 capture/六个静态 UI ROI 与对照精确一致，修复后 CDB 120 帧零 C++/AV/Exit0。
- [x] 当前有限范围Editor正确性：双主题/Popup、1000-visible三模式对照、真实多窗口与worker停启、UI-only Launcher/CDB均通过；不扩大为全部产品交互验收。
- 原冻结workload精确89→12与性能A/B保持USER-DEFERRED；本机缺少旧fixture，不把当前有限场景对照冒充原负载重现，也不阻塞已完成的M2正确性AC。
- 性能复测 USER-DEFERRED：不再启动；impact-02拒收、03不等价，无性能结论，不因用户暂停把产品判为失败。
- [x] 模式/生命周期：初始化、phase外更新、async/sync、Jobs开关、offscreen/UI-only、Immediate、production shader reload、多窗口resize/close、worker停启与失败传播在对应源/用例中完成；各证据/hash/限制见acceptance-summary.json。

RhiValidation 参数已存在，示例（每例使用新目录并单独核对退出码；GBV 可在相同参数后加 `--gbv`）：

```powershell
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe' --case GEOMETRY-VERSIONS --iterations 1 --output "$m2_run\geometry-versions"
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe' --case CMD-WORKER --seed 17 --iterations 12 --output "$m2_run\cmd-worker"
& 'F:\AiluEngine\artifacts\out\test\bin\x64\debug\RhiValidation.exe' --case CMD-WORKER --seed 17 --iterations 4 --gbv --output "$m2_run\cmd-worker-gbv"
```

Outcomes：M2-01～06已按顶部逐项闭环并PASSED；轻量UPLOAD原地填充、native backing reader、UI job及异常清理、cache quad分槽/popup预建，及真实Flush/reload/Editor模式生命周期均有对应证据。
acceptance01汇总保留各cohort范围、初始失败/冷启动超时与最终正常退出，SDK专属运行N/A。f94590ba/46ae6199等仅为历史。M3按用户要求NOT STARTED / USER-DEFERRED。
性能 USER-DEFERRED，无等价 CPU 性能或 M3 overlap 结论；后续继续使用后台进程验证。
