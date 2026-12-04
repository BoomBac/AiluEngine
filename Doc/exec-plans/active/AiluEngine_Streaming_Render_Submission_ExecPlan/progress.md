# Streaming Render Submission — Progress

## Current Milestone

M2 PASSED（2026-12-04，M2-01～06 正确性门禁闭环）；M3 NOT STARTED / USER-DEFERRED，用户明确“先不进行M3”，本轮仅完成M2记录后停止。
最新证据目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_acceptance_20261204_01\`，汇总 `acceptance-summary.json` 含逐项 AC 索引及各 cohort hash。
最终 Engine SHA256 `b572133f029c22f67a62d3cc2b998dad769fb6a1a8250dec32516ed4adde48d0`；Editor `65ddc599d518d9c5db8bd2c084db0eda5ece9de88fdd4700439b0c7b27defc56`。
集中 Debug 与隐藏定位修复增量构建均 Exit0。CMD-FLUSH normal/GBV 验证真实 DX12 blocked-prefix、后到 ingress、无 GPU wait/无提前 EndFrame、真实 readback 与失败取消；末轮同样 PASS。
production Shader reload queue 四种 async/sync × Jobs 配置红→蓝/CDB 全 PASS；最终 DLL 再复测 async PASS。原直接 Compile 用例2项、Offscreen*两模式各8项亦 PASS。
1000-visible、seed17 场景 async/sync/jobs-off 与 M1 控制组场景区域逐像素一致，scene_draw_count 均2001；总 DrawCommandCount 含 UI 绘制，不作为场景等价判据。
最终真实多窗口完成创建、主窗960/1088/1280宽 resize、副窗512×320 resize、关闭后继续抓帧及 worker停启；CDB cpp/AV/D3D12 errors0，Editor/debugger Exit0、无强制清理。关闭后场景 RMS0.042/max_abs2。
最终双主题 UI-only Launcher 各90帧生命周期/原生 backbuffer 抓帧 PASS。按用户最新要求，前台窗口诊断 USER-SKIPPED，仅保留隐藏运行保护。
首次多窗口因 SetPosition 强制显示和30s CDB退出上限而拒收，原失败保留；hidden标志传播/隐藏定位已修。复测正常退出约50.7s，45s dump显示CRT/STL静态析构，不在GPU fence等待。
末轮 RHI RESIZE-CHURN 冷资产导入超240s、未进入用例断言，保留为启动超时、不计 PASS。初轮同case已 PASS；最终DLL通过预热隔离 Library 的既有 Editor OffscreenResize 及上述实际多窗口resize/capture复测。
inplace01 的 CPU5/GPU10、双主题/Popup/CDB120 有效结果继续保留；其冻结的几何/owner/FrameResource/UI源码与当前一致，最终仅新增 WinWindow 隐藏定位变化；不把旧 cohort 写成最终 DLL 全量重跑。
原冻结 workload 精确89→12与性能 A/B仍未重现，性能 USER-DEFERRED。DXR受设备限制、关闭的OIDN/Streamline和未触发的FSR专属业务运行标N/A；通用native callback/实际fence owner静态审计已完成。

### UPLOAD / UI job 实现摘要

容量内、无 GPU-stream/bindless 别名的动态映射 VB/IB，在当前 backing 无外部快照/native 读者时直接更新现有映射及 CPU shadow。
常态检查为既有 metadata 锁、缓存类型/容量与共享 owner 引用计数；不轮询 fence、扫描队列、分配 vector 或重建 native。冲突时 Main 保留 COW 慢路径，job 明确拒绝。
UI Record 的独立 job 已恢复，WaitHandle::Get 传播失败，局部清理在异常时 join/清 packet/归池。Cache quad 改按 frame slot 复用，popup block 在 Prepare 预建。
新回归区分未提交 CPU packet 和已提交 GPU-inflight owner，另覆盖退休后再次原地写；四场景 normal/GBV 均通过真实像素读回。CheckRhiPublicHeaders 默认静态检查、19命令 coverage 和修改文件 diff-check PASS。

### 先前 UI 异常定位（历史 cohort）

2026-12-04 本机续跑：仅保留 M0/M1 外部产物，历史 M2 目录与冻结 CPU fixture 未找到；旧 DLL 为 ff03cf2b，不能引用历史最终 hash 作为本机已验收证据。
此前定位目录 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261204_resume01\`；不覆盖最新 acceptance01 的后续验收结果。
新 46ae6199 版本已复现 UI draw_command_count=10 / capture 300 帧无 target；CDB 捕获到 UI worker 调用 published VB SetData 的 C++ 异常。
此前临时修复将 UI frontend Record 放回 Main，保留 GpuCommandWorker 的 native 录制并行。该历史版本 Engine SHA256
`f94590ba2067616959167ebbe66e2e096aec44ee05fecb83780c75b73d5eeec9`：默认 build-debug、最终五 CPU smoke、后台 Dark/Light 窗口读回及 CDB 120 帧全部通过。
两套主题各六个静态 UI 区域与本机旧版同场景对照逐像素一致；普通抓帧与 CDB 均 Exit0，CDB C++ first-chance / AV 为 0。
本轮确认并修复了真实 UI 中断机制；原冻结 fixture 缺失，不能声称重现了历史精确 draw_count 89，也不据此完成全部 Editor 模式/输入/多窗口验收。
该 f94590ba 证据不覆盖后续 UPLOAD/并行 UI 新源码，当时 M2 仍 VALIDATING；当前闭环以顶部 acceptance01 为准。性能复测 **USER-DEFERRED**，无新增性能结论。
以下表格保留历史 8628001c / f21ae1d9 / 0a52662c 的证据范围，不覆盖本轮 UI ownership 修复；旧产物位置保持原样。

## Progress

| 阶段 | 状态 | Evidence |
|---|---|---|
| M0 | PASSED | 基线 commit `0737b9e2`；跳过重型基线量化，流式观测字段、5 项边界审计、静态检查/Debug 构建/5 项 RhiValidation/200 轮重启测试全 PASS，产物见 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m0\` |
| M1 | PASSED | `Render::GpuCommandWorker` 上移至 `GraphicsContext` 唯一持有，统一 `WakeState` + `JobSystem::SetPostPromiseHook` + `PumpFrame`（动态合批 + 有界 6-slot 窗口 + 连续就绪前缀按序提交）；`build-debug`、`CheckRhiPublicHeaders --compile`、`GpuCommandWorkerSmoke`、`GfxCommandLifetimeSmoke`、`RenderWorkerRestartRegression`（200 轮）、6 项 `RhiValidation` 及 3 项 `--gbv` 均 PASS，产物见 `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m1\` |
| M2 | PASSED | M2-01～06 已闭环；inplace01 的有效 CPU/GPU/捕获与 acceptance01 的真实Flush/GBV、production reload四模式、1000-visible像素对照、多窗口/CDB、双主题UI-only合并验收。各hash/限制见 acceptance-summary.json；不宣称SDK/N/A或性能PASS |
| M3 | NOT STARTED / USER-DEFERRED | M2前置已通过；用户明确先不进行M3，未开始Begin/Seal/Complete与streaming实现 |
| M4 | NOT STARTED | 依赖 M3 PASSED |

- [x] 读取 AGENTS.md 与当前阶段相关架构文档、源码。
- [x] 整理主干并提交基线 commit `0737b9e2`，落库 ExecPlan 并完成 M0 边界审计。
- [x] 在 `RenderingStatesData` / `GpuCommandWorker` / `render.submission_stats` 填充流式性能与水位指标（`RunSync` + `RunAsync` 均已校验）。
- [x] 完成 M0 静态检查、Debug 构建与既有 RHI/Worker 回归门禁，推进至 M1。
- [x] M1 T1.1–T1.5：`GpuCommandWorker`、`CommandGroup`、`SubmitParams`、`RecordingBatch` 上移至 `Engine/Inc/Render/GpuCommandWorker.h` 与 `Engine/Src/Render/GpuCommandWorker.cpp`；`GraphicsContext` 成为唯一 owner，`D3DContext` 仅保留窄 backend hooks 与 `D3DSubmissionPayload`；`D3DGraphicsServices` 通过 `GraphicsContext::SubmitShaderUpdate` 转发。
- [x] M1 验证全部通过，已同步 `Doc/architecture/rhi-dx12.md` 与 `Doc/architecture/runtime-lifecycle.md`。
- [x] 续跑 CPU baseline preflight：Debug / Develop 各 3 场景 × 3 独立进程 × 300 样本，共 5400 帧；独立重算、同原生源码、同冻结场景/GUID、同输入配置/插件集合、PSO warm、退出码和日志错误检查全 PASS，详见 [baseline-cpu.md](baseline-cpu.md)。
- [x] M2 源码实现：Registry 固定原子页目录 + 显式 `Publish(handle)`、完整借用 `ReadScope`、静止期退休/复用；actual-submit fence + creation revision、版本 owner/POD 侧车、phase 外 persistent upload、Capture/统计 owner 与 Main shader 更新边界。
- [x] M2 当前静态检查：`CheckRhiPublicHeaders.py` `errors=0`；`CheckGfxCommandCoverage.ps1` 19 种命令 PASS；`git diff --check` PASS。TLAS/Compute/readback/packet RAII 收尾后已重跑；新增测试目标接线与 capture packet guard 静态检查通过。
- [x] M2 完整 `build-debug-02.log` PASS；显式 Registry/RenderingStates/FrameCaptureOwnership/Worker/Lifetime/RhiValidation 六 targets 全部编译链接通过。Geometry oracle 不再依赖未导出的 layout ctor，改复用 Cube layout 后链接通过。
- [x] M2 cpu-02 五 smoke PASS；restart-01 生产抽取的真实线程 200 轮及 NotifyRenderFailure 传播/重启清除 PASS；rhi-03 BUFFER-DYNAMIC / STATE-CORRECTNESS（TLAS hit=17/miss=37）/ GEOMETRY-VERSIONS PASS、0 errors；rhi-04 STATE-LIFETIME 10000 PASS、0 errors。
- [x] cpu-03 最终五 smoke 全 PASS；rhi-05 前 7 normal + rhi-06 八 normal/五 GBV 合计 15+5 全 PASS，均完整 Debug/GBV store、0 errors；对应 Engine 8628001c，不覆盖后续启动 flag 修改。
- [x] `GRAPHICS-CAPTURE` 真实 GPU 三模式已导出 JSON，Dashboard 解析 55 events/12 pass，Light/Dark headless 渲染并人工查看可读；FullFrame 2872 checks / 250 ready images / 6852 texels PASS。不是完整 Editor 视觉验收。
- [x] restart-02 生产抽取+真实线程 PASS：启动无 pending、frame0 首 Present 提前 join exactly once、200 轮启停、error 传播/重启清除。
- [x] pending=false 后集中 build-startup-and-raster PASS；raster-01 真正同未提交 CB 的 VB/IB DrawA→SetData→DrawB 64-pixel 红/黑 oracle normal+GBV PASS、0 errors（f21ae1d9），不是旧 Map/native version 检查。
- [x] 动态 CPUUpload VB/IB 空 submit/readiness 最小修复与 GPU gate oracle 完成最终 Debug build/test；final-01 五 CPU smoke + 六 RHI（Geometry normal/GBV、BUFFER-DYNAMIC、STATE-CORRECTNESS、CMD-WORKER4、DESC-WORKER4）全 PASS，RHI complete callback/message 均 true、errors0；restart-final 200轮/frame0/errorreset PASS。
- [x] 实际 UI 中断已修复，并通过后台双主题、Popup、1000-visible场景成对像素、真实多窗口及CDB正确性检查；原冻结workload的精确89→12/性能比较单列USER-DEFERRED，不与当前正确性验收合并。
- 性能测量已按用户要求暂停：cpu-impact-02/03 均不提供有效等价性能结论，后续采样不再启动；保留原始证据，转正确性收尾。

### M2 ownership / 顺序审计（源码检查，非运行验收）

| 对象 / 入口 | 当前 owner 与约束 | 证据 / 限制 |
|---|---|---|
| Registry `Add/Publish/Resolve` | 256 slots/page × 4096 固定原子目录，最多 1,048,576 slots；懒分配页、release/acquire 发布。Add 仅 staged；生产者完成初始化后逐 handle 发布；Resolve 无全局锁 | inplace01 Registry concurrency smoke：跨页并发、未发布不可见、地址稳定、容量失败 PASS |
| Registry `RetireAndCollect/Clear` | 完整 raw borrow 由 `ReadScope` 覆盖；读者存在时拒绝退休。Main join/drain 后才递增 generation、复用 slot；旧 GPU owner 独立保留至 actual fence，锁与 writer gate 外析构 | Registry smoke与STATE-LIFETIME/FRAME-POOL：乱序fence、pending release、析构重入、Inventory锁序及实际GPU gate PASS |
| Draw / Dispatch / readback packets | 记录时捕获 material/global/binding/几何/argument data version；POD 载荷不嵌入 Ref，CommandBuffer → SubmitParams/CommandGroup 的 owner 侧车固定 persistent upload 等生命周期 | inplace01最终Geometry normal/GBV四场景真实像素、CMD-* packet释放与Capture PASS |
| CPU/GPU buffer 与 FrameUpload | 当前 frontend upload phase 内使用 frame slot；phase 外（prelude、terminal 后 setter）改用 owned persistent upload。native version 按所捕获 generation/owner materialize；slot reset 仍等真实 slot fence | Geometry/BUFFER-DYNAMIC/FRAME-POOL已覆盖phase外更新、slot reuse旧字节、VB/IB版本及延迟fence复用 |
| native creation / readiness / metadata | CPU-only Upload CompleteCreation(revision,0)，不空submit；有GPUcopy仍actual fence。metadata锁/drain分工，VB/IB重建清cache、旧包保活 | 真实Geometry gate/readback normal+GBV与acceptance01三配置/旧版1000-visible像素对照PASS；不声称重现原冻结workload |
| native callbacks / SDK / external fence | 回调 owned capture 与 CommandGroup owner 保活；SR借用RDG transient由slot实际fence延迟释放、worker完整ReadScope保护，callback内native pins接力；OIDN owned输入/native refs、FSR submit lease按actual fence退休 | 静态审计无未解决owner缺口；CMD-FLUSH/POSTSUBMIT与GPU gate验证通用边界。DXR/关闭SDK/未触发FSR专属业务运行N/A，不计SDK PASS |
| Capture / readback / ImGui | armed/active 才复制 owned graph/pass metadata；recording writer 与 backend finalizer 分工；readback 持有快照/资源。ImGui draw data 仍由 terminal 在 Main 完成 UI 后消费，resize 保留安全点 | 真实 GPU 三模式 capture 导出/55 events/12 pass解析、Light/Dark headless+人工可读、FullFrame 数值 PASS；不扩大为完整 Editor 视觉验收 |
| Immediate / worker borrow | Main prefix drain 后退休/ReadScope；worker覆盖PumpFrame/失败join。offscreen不无条件Flush；single在RunSync/scope后退休，async在Main join；pending初始false | acceptance01 CMD-FLUSH真实DX12 normal/GBV、STATE-SUBMIT-FAILURE、inplace01 CMD-*及真实Dock关闭后的worker停启/抓帧/正常退出PASS |
| Shader compile / reload | reload 对象由 Ref 队列保活，Main rare boundary 先 Flush 再修改 Shader/Material；MPSC 通知队列存 handle/id，consumer `ReadScope` Resolve/type 校验；ctor 通知延后至工厂 adopt/publish 后补发 | CPU通知容量/重复/retired handle与production SubmitShaderUpdate→Material/PSO红蓝像素四模式/CDB均PASS。无内容变更asset.reimport仅作API smoke，不当revision切换证据 |
| RenderingStates / ResolveStats | frontend → group/batch → backend，CPU complete 发布 frame-id display copy；RecordCommandGroup 在 Process 前附着 stats/GroupCount；snapshot/reset/tick 按边界归属 | inplace01并发snapshot/partial drain/abort与CMD-WORKER实际telemetry PASS；acceptance01场景计数三模式/旧版均2001。性能USER-DEFERRED |
| DXR TLAS / scene bindings | TLAS持有instance/scratch/TLAS/BLAS；DXR/Compute AS共享TLAS+SRV owner；BLAS检查命令版本topology/stride/index | 历史15+5及最终0a52662c STATE-CORRECTNESS、Geometry normal/GBV PASS；不外推SDK业务/完整Editor |

## Decision Log

| 日期 | ID | 决策 | 原因 |
|---|---|---|---|
| 2026-12-03 | D001 | 四阶段顺序：M1 上移+调度、M2 并发安全、M3 流式、M4 收敛 | 保证每阶段可独立验收；先解决模块归属 |
| 2026-12-03 | D002 | Worker 唯一 owner 优先位于 GraphicsContext 通用实现层，不放 RenderPipeline 或 DX12 | 初始化、UI-only、offscreen、资源生产不依赖 RenderPipeline |
| 2026-12-03 | D003 | 保留 WaitForRender、既有 FrameSlot 与 GPU fence，不新增 RHIThread | 只做同帧流式，降低风险 |
| 2026-12-03 | D004 | ResourceUpload、terminal 与外部 GPU 同步继续作为显式边界 | 保持 CPU-side native/version/descriptor 和外部 fence 语义 |
| 2026-12-03 | D005 | M2 优先采用稳定分页 slot 的新增发布 + 静止期退休；若实际源码不适合，先记录可证安全的最小替代 | 避免 Resolve 全局锁或复杂跨帧回收 |
| 2026-12-03 | D006 | 使用 Tracy/PIX 和已有指标，不开发新面板 | 已有诊断设施充足 |
| 2026-12-03 | D007 | 先用暂定阈值、有限窗口和 A/B 验收，不固定预测收益 | 实际性能受 GPU 瓶颈、submit 开销及 Job 竞争影响 |
| 2026-12-03 | D008 | 设立独立 M0 阶段（跳过重型基线量化，保留流式性能数据填充与 5 项边界审计） | 先冻结 `0737b9e2` 并消除 M1 前接口/命令/关闭顺序盲区，同时保持最小可观测数据 |
| 2026-12-03 | D009 | 续跑前建立当前 M1 dirty 工作区的 Debug 和 Develop CPU 基线；此基线不采 GPU/图像 | 用户最新明确基线范围；保留两套配置原有 Profiler/Tracy 编译开关，使用不依赖内置 Profiler 的轻量 CPU 快照采样 |
| 2026-12-03 | D010 | Develop 与后续 A/B 强制复用首次 Debug 冻结 fixture；原生程序与自动加载插件一起保留 | 同 seed 再生成仍会改变资产 GUID；旧 Develop Blender 插件发生 ABI 加载错误，已重编插件并重采，未将错误 cohort 混入最终数据 |
| 2026-12-03 | D011 | M2 选择固定 256×4096 分页 + 每资源显式 Publish；Sync/PublishPendingAdds 仅保留已停止生产者的静止期兼容入口 | 后台 Add 后仍可能 Name/Apply，不能并发批量发布 unfinished wrapper；地址稳定不要求 GPU 已完成 |
| 2026-12-03 | D012 | Main prefix drain 后再做资源 mutation/退休与 Shader/Material 更新；版本数据用 POD + owner 侧车，phase 外 persistent | 保持现有单帧/slot 架构并避免 Main 等自己 seal、frame upload 被下一轮 reset 或后台改前端材质 |
| 2026-12-03 | D013 | 审批服务恢复后重试 Debug；不把审批失败当编译失败或阶段通过 | 自动审批连续三次 HTTP 403，构建进程未执行；用户选择恢复后重试 |
| 2026-12-03 | D014 | offscreen EndFrame 不加无条件 prefix Flush；单线程退休放在 RunSync 返回后，async 保持 Main pipeline join 点 | 无条件 Flush 改变 M1 CMD07 合批/统计语义；退休必须晚于完整 ReadScope 退出，不能在回放中触发 |
| 2026-12-04 | D015 | RenderPipeline frame pending 初始 false，仅实际 Present/terminal 提交后进入 pending；旧 cohort 与启动修复分开记录 | cpu-impact-01 Editor 启动无样本挂起揭示初值 true 与 WaitForPendingRenderFrame 冲突；frame0 不能靠 frame count 排除合法 pending |
| 2026-12-04 | D016 | 按用户最新要求暂停性能测量、转正确性收尾，不再启动后续采样 | cpu-impact-02 日志 ERROR 拒收；03 虽退出/日志正常但 draw workload 不等价，不能出性能结论；恢复采样需用户重新明确要求 |
| 2026-12-04 | D017 | UI frontend Prepare/Record 均由 Main 执行；移除其 JobGroup 派发，保留后端 native Graphics Jobs | CDB 确认 UI job 违反 published VB/IB Main mutation，future 未读取使异常被隐藏。旧 UI frontend 与 camera 生成的重叠取消；性能影响留待用户恢复后的等价 A/B，不放松资源 owner guard |
| 2026-12-04 | D018 | 按用户方案替代 D017 的整段 Main Record：保留 DrawerBlock 原 VB/IB，安全 UPLOAD 容量内写允许 job，资源重建保留 owner 边界；本轮不编译 | UploadRevision 非零不代表数据正在使用。按实际 backing 的 CPU/native owner 区分冲突；既有锁与 O(1) 状态/引用数替代每次 flush/recreate。UI job 单 producer、Get 传播异常并清理；泛化 native 使用必须遵守 snapshot/retain 协议 |
| 2026-12-04 | D019 | 用户改为完成后编译验证；实现收尾后集中构建并执行后台正确性回归 | 覆盖 D018 中“不编译”的临时限制；不恢复性能采样，仍按各新二进制 hash 记录证据 |
| 2026-12-04 | D020 | 补真实DX12 CMD-FLUSH及production Shader reload queue像素夹具，不以mock flush或直接Compile冒充生产链路 | 前者验证前缀/后到组/实际queue fence/readback/失败取消；后者正常RenderPipeline边界消费queue并更新Material/PSO，四模式各有像素与CDB证据 |
| 2026-12-04 | D021 | hidden-compat浮动Dock继承隐藏标志；隐藏WinWindow.SetPosition不再SWP_SHOWWINDOW | 多窗口实测发现创建隐藏后被定位操作重新显示；仅修隐藏分支，普通窗口行为保持。最终多窗口正常resize/关闭/worker重启/退出 |
| 2026-12-04 | D022 | 前台窗口诊断按用户要求跳过，隐藏保护保留；CDB退出使用有界120s并在45s记录dump | 旧30s窗口在完整debug场景退出前清理进程，保留FAIL。最终50.7s正常Exit0，dump采样在CRT/STL静态析构，不能把强制退出或等待fence当PASS |
| 2026-12-04 | D023 | M2-01～06按已完成证据闭环；原冻结workload/性能保持USER-DEFERRED，SDK专属未启用路径明确N/A | 本阶段为通用publication/版本/owner正确性，不无限扩大到全部可选SDK业务或性能A/B。SDK通用owner/fence仍做源码审计；未开始M3 |

## Surprises & Discoveries

- 当前 UPLOAD 原地写采用 native backing 身份的共享 owner：CPU draw/BLAS snapshot 先持有，native RequireStateSnapshot 再保留到实际提交 fence 完成。
  私有 snapshot cache 仅在 use_count=1 时可丢弃，然后 backing 独占才可写；更换快照的 count/拓扑不会绕开旧 backing 的读者。
  FrameResource::NewFrame 在 slot fence 后统一释放已完成 native owner，扫描不在 SetData 中；直接 native borrow 仍需外部同步，不由这套引用协议自动保护。
- UI cache quad 原本每 widget 只有一个跨帧对象；popup backdrop 还可能在 Record 中 AL_NEW DrawerBlock。恢复 job 同时修正为按 slot 的 quad/rect，以及 Prepare 预建 popup blocks，避免已创建/扩容边界在 job 内触发。
- CPU shadow 与映射一起更新，慢路径复制 CPU shadow，避免为保留未修改字节去读 write-combined UPLOAD 映射。
- 本机真实复现的 UI 异常：`RenderPipeline::Render` 把 `record_ui` 派发到 JobSystem worker，`DrawerBlock::SubmitVertexData` 调用
  `VertexBuffer::PrepareLegacyMutation` 的 Main guard 抛 `std::logic_error("Published vertex buffer mutation requires the main thread")`。
  JobSystem 将异常写入 future，而该调用丢弃 WaitHandle、只 Wait(JobGroup)，所以日志无此异常且普通进程 Exit0，UI/capture 已中断。
  后台 CDB `exception-check/debugger.log` 记录至少三次 e06d7363 和完整 UI/worker 栈；该调试运行随后 180s 超时并由驱动清理，只算异常证据，不算生命周期 PASS。
  修复不放松 buffer/Main 约束：Main 调用 UI frontend Record，随后仍经现有 worker/jobs 录制 native lists。修复后 CDB 120 帧 Exit0、C++/AV=0；后台双主题读回通过。
- 本轮首个默认 Debug 在 Engine 链接遇到 LNK1201；F 盘余量约 18GB，保留旧 PDB 到本轮目录后重建，集中 Editor/RhiValidation/五 smoke 目标构建通过。
  旧版 control 首次准备缺 AssetDatabase.json 的运行拒收；control-02 补齐合法空 DB 后 Exit0、日志 ERROR0，Dark/Light capture completed、draw_command_count 88/90。
  本轮设备 GTX1050，受支持 DXR 路径不能在此复验；不得把历史其他环境的 DXR 数值记为本机 PASS。
- 源码预审：Worker 和 Group 并非纯调度，含 DX12 DescriptorRecording、PIX、native list 命名、shader update、frame cleanup；上移需拆开后端操作。
- `ParallelQueue` 与 worker CV 分离，存在丢唤醒窗口；MPSC 序号取得与队列插入也不在同一临界区。
- `CapturePassMetadata` 在当前 checkout (`0737b9e2`) 已采用 `Ref<const RDG::RenderGraphDebugSnapshot> _graph_snapshot` 持有所有权，不存在裸图指针风险。
- `D3DContext.cpp` 中 `TracyD3D12Context` / `TracyD3D12NewFrame` / `TracyD3D12Collect` 均处于注释关闭状态；CPU zone 有效，GPU 队列证据需依赖 PIX 与 `D3DGPUTimer`。
- `OidnGpuDenoiser.cpp` 与 `StreamlineSrPass.cpp` 通过 `CommandCustom` (`RecordNativeCallback`) 触发外部 fence wait/signal、post-submit threadpool 任务及第三方 native list 操作；`CommandProfiler` 使用 `D3DCommandBuffer` 栈式配对，M1 合批不得拆开同组或破坏配对。
- `RenderingStates::Reset()` 使用 `memset(&s_render_data, 0, offsetof(RenderingStatesData, _flag))`，新增帧性能字段必须置于 `_flag` 之前。
- `PresentFrame()` 之后还有 `_after_update_delegate`；存在帧前资源创建命令。不能把 native Present / 逻辑 Seal 混为一谈。
- 现有 `WaitHandle::IsReady/Get` 支持轮询 ready/一次性消费；Job promise ready 在 callable captures 释放之后发布。完成通知必须遵循同一语义。
- `Engine/Src/Render/*.cpp` 使用 `/Yu"pch.h"`：新增 `.cpp` 必须以 `#include "pch.h"` 作为首行 include，否则前置 include 会被忽略。
- `RunSync`（`is_sync_mode == true`）下整个帧已被推进队列，若在 `in_flight_batches.size() < kMaxRecordingBatches` 且存在后续 `EndFrame` 边界时遇到部分就绪即提交，会打破 `CMD09` 的失败整批取消（`before_failure == after_failure`）契约；M1 `PumpFrame` 对 `is_sync_mode` 仅在 `at_capacity || all_in_flight_ready` 提交，而在 `RunAsync` 保留 `boundary_waiting / deadline_expired / drained_all_work` 的就绪前缀流式提交。
- M1 非阻塞调度下快速空回调可能在调度器休眠前即完成就绪并提交，`_head_of_line_wait_count` 为 0 属于正确结果；已同步更新 `RhiCommandPacketValidation.h` 中 `CMD async` 遥测断言并补充失败详情日志。
- CPU baseline：现有 E2E sampler 强制关闭 async rendering/Graphics Jobs；新增轻量 `--submission-profile-capture`，不依赖内置 Profiler。M1 下 `_after_update` 的 DisplayData 稳定、对应上一应用帧；M3 前须迁移观察点至同步 CPU-complete 发布接口。
- CPU baseline：SceneView 实际按 Dock 量化为 768×384；`--render-size 704x384` 指 GameView，不能把请求值当实际 SceneView 尺寸。高 DrawCall fixture 关闭 CPU state batching，实际 SceneDraw 恒为 8064。
- M2 预审问题已实现：Add后尚有Name/Apply/CreateResource，Push不得批量发布unfinished wrapper；revision/actual fence、atomic readiness、frontend terminal release及失败退回已验证相应历史cohort；最新CPUUpload readiness最小修复与Editor绘制差异不据旧PASS外推。
- Shader 通知容量只做源码上界核对：ResourceMgr 固定启动 graphics 列表 135 个 pass/variant，仓内 Engine/Res + Editor/Res 全部 52 个 Shader 资产合计 167 个；队列容量 256，同 handle/pass/variant 合并，超限日志并抛错、不自旋。135/167 不是运行高水位，不能推断自定义项目不会溢出。
- Registry Inventory 先短锁复制 borrowed entries，再持完整 ReadScope 于 registry 锁外取得 resource metadata 锁；避免 Upload 持 metadata 后 Publish 形成相反锁序。退休/Clear 释放 writer gate 后才析构，允许析构重入 Inventory。
- 验证中发现并修复：动态 VB `SetStream(nullptr)` 恢复合法重分配；VB/IB native recreation 清 wrapper binding cache、旧包独立保活；RecordCommandGroup 在 Process 前附着 stats/GroupCount；移除 offscreen 无条件 Flush、改在 RunSync/scope 退出后退休。该轮重跑已由 cpu-03 与 8628001c 的 15+5 完成；随后 pending=false 与新 raster 的 targeted 回归另列。
- 构建发现 Texture atomic `+=` 被 Math 通用重载捕获，改显式 `fetch_add/sub`；geometry test 的 layout ctor 未导出，改复用 Cube layout，随后链接通过。均不把失败尝试算 PASS。
- `GRAPHICS-CAPTURE` fixture 使用真实 D3D12 RenderGraph：三个 graph、12 pass、9 dispatch、15 edges；CaptureService 真实 finalize 后复用既有 CaptureExporter 导出 JSON。三模式已运行，Dashboard 解析 55 events/12 pass，Light/Dark headless 渲染及人工查看可读；不是 Tools CPUfixture，也不等同完整 Editor 视觉验收。
- DESC08 在 Main 安装 controlled gate 前，先 warm EndFrame 消费启动 Shader 通知；严格 cancel/no-submit 断言保持不变。独立 stats 审阅确认 fixture 隔离合理，未通过放宽 oracle 掩盖错误。
- cpu-impact-01 无样本挂起定位到 pending 初始true，已改false；restart-02与build-startup-and-raster PASS，后续Editor idle能Exit0。draw89→12差异尚未在最新修复后确认，不能以启动/targeted通过推断完整UI正常。
- 新增真实 VB 与 IB GPU raster oracle：同一尚未提交 CB 内 DrawA→SetData→DrawB，逐 64 pixel 对比旧红/新黑；raster-01 normal/GBV 已 PASS、0 errors（f21ae1d9）。这是实际 GPU draw/readback 证据，与旧 Map/native 检查分开。
- cpu-impact-02 idle 300 样本、Exit0，但端口 17777 冲突产生日志 ERROR，严格拒收；保留 foreign Editor PID41072 不动。cpu-impact-03 使用现有 `AILU_BLENDER_LIVE_LINK_PORT=6261` 并验证 listener，idle300 Exit0/error0，但 current/baseline draw_count 12 vs 89、frame 36.5323ms vs 6.9106ms，workload 不等价，无性能结论；下一 16k 被严格 CPUidle gate 拒绝。用户要求暂停继续测量，不能绕 gate 或继续启动采样。
- 动态 CPUUpload VB/IB readiness 最小修复已获最终0a52662c独立证据：SetData fence增量0（vertex70→70、index76→76）、VB/IB立即Ready；Draw提交时GPU仍inflight，gate显式释放后native_draws2、旧红/新黑逐像素均通过normal/GBV。未据此推断完整Editor绘制恢复。
- `Test/GpuCommandWorkerSmoke.cpp` 需遵循 `Allocator::Shutdown()` 先于 `LogMgr::Shutdown()` 的析构顺序（`PrintLeaks()` 依赖日志系统），与 `MeshMemoryAccountingSmoke.cpp` 一致。
- 关闭窗口时若 `Application::State()` 先进入 `EApplicationState_Exit`，`PumpFrame(false)` 与 `WaitForWorkerFrameStart()` 若未与 `Application::SetMultiThreadRendering(false)` 协调，`RenderThread` 会在未触发 `NotifyMain()` 的情况下提前退出，导致 `ShutdownEditorServices -> SetMultiThreadRendering(false) -> WaitForRender()` 死锁；已修复为：`PumpFrame(false)` 仅响应显式 `_is_stop`、`WaitForWorkerFrameStart()` 返回后检查 `IsWorkerExitRequested()`，且 `Application::SetMultiThreadRendering(false)` 在 `State() == EApplicationState_Exit` 时跳过退前 `WaitForRender()` 并直接调用 `Stop()` join 线程（已通过 Debug 重编、200 轮重启测试、`GpuCommandWorkerSmoke`、`CMD-WORKER`/`CMD-RESIZE-STOP` 与 `Editor.exe` `CloseMainWindow -> ExitCode=0` 验证）。

## Validation

| 日期 | 阶段 | 命令 / 场景 | 结果 | Evidence |
|---|---|---|---|---|
| 2026-12-03 | M0 baseline | `CheckRhiPublicHeaders.py --compile`、`build-debug`、`CMD-WORKER`/`CMD-POSTSUBMIT`/`STATE-OVERLAY`/`STATE-SUBMIT-FAILURE`/`DESC-WORKER`、`RenderWorkerRestartRegression.py` | PASS（跳过重型 benchmark/PIX 量化） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m0\` |
| 2026-12-03 | M1 | `cmake --build --preset build-debug`、`CheckRhiPublicHeaders.py`（及 `--compile` 17/17 `errors=0`）、`GpuCommandWorkerSmoke`、`GfxCommandLifetimeSmoke`、`RenderWorkerRestartRegression.py`（200 cycles）、`RhiValidation`（`CMD-WORKER` `p50=1.3408ms/p95=2.293ms` parallel、`CMD-POSTSUBMIT`、`STATE-OVERLAY`、`STATE-SUBMIT-FAILURE`、`DESC-WORKER`、`CMD-RESIZE-STOP`，全部 12 iters `errors=0`）、GBV（`CMD-WORKER`/`STATE-SUBMIT-FAILURE`/`DESC-WORKER` 4 iters `errors=0`） | PASS（M1 验收门禁全绿；完整 Editor 场景 A/B baseline 按前序指示跳过） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_m1\` |
| 2026-12-03 | CPU baseline preflight | Debug 全量构建、Debug RhiValidation fixture target；Develop RelWithDebInfo Editor + Blender plugin target；两套各 9 次 CPU 运行；`AnalyzeStreamingSubmissionBaseline.py` 重算/控制变量/日志校验 | PASS：5400 样本，0 PSO miss/skip，0 日志错误；仅 CPU 基线，不重宣称 M1 全回归/GPU/视觉验收 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_cpu_report_03\report.json`，完整说明见 `baseline-cpu.md` |
| 2026-12-03 | M2 static | `CheckRhiPublicHeaders.py`、`CheckGfxCommandCoverage.ps1`、`git diff --check` | `errors=0`；19 种命令 PASS；diffcheck PASS。收尾后已重跑；不等同编译/运行验证 | 当前工作区检查输出，未生成运行产物 |
| 2026-12-03 | M2 build | 默认 Debug + 显式六 targets | 完整 Debug PASS；六 targets 编译链接 PASS（atomic 运算与 geometry test 链接问题已修） | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\build-debug-02.log`、同目录 `build-tests*.log` / 后续增量日志 |
| 2026-12-03 | M2 CPU | Registry / RenderingStates / FrameCaptureOwnership / Worker / Lifetime | cpu-02 五 smoke PASS；后续 Engine cpp 修复后须 final 五项重跑，不据旧 cohort 声称最终通过 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\cpu-02\results.json` |
| 2026-12-03 | M2 restart | 生产抽取的真实线程 loop、NotifyRenderFailure 传播和重启清除 | 200 轮 PASS | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\restart-01.log` |
| 2026-12-03 | M2 GPU partial | BUFFER-DYNAMIC、STATE-CORRECTNESS（含 TLAS hit=17/miss=37）、GEOMETRY-VERSIONS；STATE-LIFETIME | rhi-03 三项 PASS、0 errors；rhi-04 lifetime 10000 PASS、0 errors；仅代表这些已完成 case/二进制 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\rhi-03\`、`rhi-04\` |
| 2026-12-04 | M2 CPU cohort | cpu-03 最终五 smoke | 全 PASS；Engine 8628001c，早于 pending=false 修复 | `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_M2_20261203_01\cpu-03\results.json` |
| 2026-12-04 | M2 GPU cohort | rhi-05 前 7 normal + rhi-06 八 normal/五 GBV | 合计 15 normal + 5 GBV 全 PASS、完整 store/0 errors；Engine 8628001c。DESC08 warm启动隔离通过独立审阅，严格断言不变 | 同任务 `rhi-05\results.json`、`rhi-06\results.json` |
| 2026-12-04 | M2 capture | GRAPHICS-CAPTURE 三模式、Dashboard、FullFrame | 原生 JSON 导出；55 events/12 pass 解析；Light/Dark headless+人工可读；FullFrame 2872 checks/250 ready images/6852 texels PASS。不是完整 Editor 视觉验收 | 同任务 `rhi-06\`、`capture-view\`、`capture-view-render-02\` |
| 2026-12-04 | M2 startup correction | cpu-impact-01；pending=false；restart-02 | cpu-impact-01 无样本挂起，不计性能；restart-02 启动无pending/frame0 earlyjoin exactlyonce/200轮/error重启 PASS | 同任务 `cpu-impact-01.log`、`restart-02.log` |
| 2026-12-04 | M2 latest build / raster | Editor/RhiValidation/五 smoke 集中编译；真实 VB/IB 64-pixel oracle | build-startup-and-raster PASS；raster-01 normal/GBV PASS、完整 store/0 errors；Engine f21ae1d9 | 同任务 `build-startup-and-raster.log`、`raster-01\results.json` |
| 2026-12-04 | CPU measurement rejected | cpu-impact-02 idle300；cpu-impact-03 idle300/后续16k gate | 02 Exit0但端口冲突 ERROR拒收；03 Exit0/error0但draw_count12 vs89、frame36.5323 vs6.9106ms不等价，无性能结论；16k被严格CPUidle gate拒绝。用户已暂停后续采样 | 同任务 `cpu-impact-02\` / `.log`、`cpu-impact-03\` / `.log`；foreign PID41072保留 |
| 2026-12-04 | M2 final correctness | CPUUpload readiness/无空submit修复、五CPU、六RHI、restart | 全 PASS；Engine0a52662c。六RHI：Geometry normal/GBV、BUFFER-DYNAMIC、STATE-CORRECTNESS、CMD-WORKER4、DESC-WORKER4，complete callback/message true、errors0；restart 200轮/frame0/errorreset PASS | 同任务 `build-final-cpu-upload.log`、`final-01.log`（FINAL_TARGETED_PASS）、`final-01\results.json`、`restart-final.log` |
| 2026-12-04 | M2 本机修复前回归 | 五 CPU；Geometry normal/GBV、BUFFER-DYNAMIC、STATE-LIFETIME10000、FRAME-POOL12、CMD-WORKER4、CMD-POSTSUBMIT4、CMD-RESIZE-STOP4、DESC-WORKER4、GRAPHICS-CAPTURE | 全部 PASS，RHI errors0/message evidence complete；Engine46ae6199。此 cohort 仍有真实 Editor UI 异常，不外推完整 Editor PASS | 新 root `checks-results.json`、`checks.log`；restart 源码抽取 200 轮亦 PASS，见 `restart.log` |
| 2026-12-04 | M2 Editor 异常定位 | current 后台窗口与 CDB first-chance | 窗口 capture 300 帧失败/draw10；CDB 至少3次 e06d7363，VB Main guard→UIRenderer→JobSystem 栈。普通退出0不能证明无异常；CDB调试运行超时清理，不算生命周期PASS | 新 root `current/run.json`、`exception-check/debugger.log`、`exception-check/run.json` |
| 2026-12-04 | M2 UI owner 修复 | 默认 build-debug、最终五 CPU、后台 Dark/Light 窗口、CDB 120帧 | 全 PASS；Enginef94590ba，Editor99dfb7a3。两主题每套六个静态UI ROI RMS/max_abs=0；capture completed各1帧/Exit0/error0，前台占用观察0；CDB Exit0/debugger0、C++/AV=0，无强制清理。只覆盖本轮空场景/窗口组成 | 新 root `build-ui-main.log`、`final-cpu-results.json`、`fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/` |
| 2026-12-04 | M2 UPLOAD inplace / UI job 最终验证 | 静态、集中Debug、CPU5、GPU10、后台Dark/Light与Popup、worker-path CDB120 | 全 PASS；Engine9e4680b8，Geometry normal/GBV四场景旧red/新clear及prefill/冲突拒绝/退休后复用全通过，GPU errors0/完整message证据；UI六区域每主题max_abs0、前台观察0；CDB cpp/AV0、Main50640/UI53904。初次IB夹具缺快照FAIL已修正复测，未覆盖原日志 | `StreamingRenderSubmission_M2_20261204_inplace01`：`validation-summary.json`、`checks-results.json`（初次几何FAIL保留）、`geometry-final-results.json`、`fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/` |
| 2026-12-04 | M2 acceptance闭环 | 真实DX12 Flush、production reload queue、场景/模式、多窗口/Launcher、native/SDK owner审计 | M2-01～06 PASS。初轮4 RHI gate与18既有Editor batch、4种queue reload PASS；最终Engine b572133f的Flush normal/GBV、预热OffscreenResize/reload、真实多窗口/CDB与Launcher PASS。原失败/冷启动超时保留，不计PASS | `StreamingRenderSubmission_M2_acceptance_20261204_01/acceptance-summary.json` 与逐项索引 |
| 2026-12-04 | M2 SDK scope | 通用native callback/owner/实际fence静态审计 | OIDN输入/native refs、FSR submit lease、SR transient slot/ReadScope/native pin接力无未解决缺口。DXR设备不支持、OIDN/Streamline关闭、当前TAA未触发FSR专属调用，运行N/A；非SDK业务PASS | 当前源码与M2 SDK审计小节 |
| — | M3 | 同帧 overlap / window / offscreen / mode switch | NOT RUN / USER-DEFERRED（用户先不进行M3） | — |
| — | M4 | A/B matrix + final regressions | NOT RUN | — |

## Blockers

M2-01～06在当前受支持raster/compute范围已无未解决阻塞；验收不扩大为全部Editor交互或可选SDK业务矩阵。
DXR/关闭SDK/未触发FSR专属运行明确N/A。末轮RHI cold-start timeout发生在用例断言前并保留原记录；已使用预热隔离Editor入口验证最终DLL resize。性能USER-DEFERRED，无等价性能结论。
M3按用户要求不进行；无需为关闭M2恢复性能采样或启动M3。

## Next Step

2026-12-04 用户要求主干整理提交：补齐 RunRhiValidation.ps1 的 CMD-FLUSH 入口，脚本语法和 diff 检查通过；核对记录位于 `F:/AiluEngine/TestArtifacts/MasterCheckpoint_20261204_01/checks.json`。
本轮整理不改变渲染实现，沿用上述已完成 Debug 和 M2 验收证据；M3 仍未启动，不推送远端。

本轮到M2记录/最终diff检查为止。M2已PASSED，不再重复已通过验收；M3明确USER-DEFERRED，等待用户后续明确恢复，不读取或实现M3工作。
恢复时先复用 acceptance01 的 `acceptance-summary.json` / `source-manifest.json` 与 inplace01有效结果，按实际代码变化选择回归，不把旧hash冒充新DLL实测。
性能复测 USER-DEFERRED。后续只有用户恢复要求时才开始 A/B；需先取回原 `StreamingRenderSubmission_20261203_cpu_debug_03/fixtures`，或明确重建成对基线，不能套用缺失 fixture 的原数字。

## Known Follow-ups

见 README 的 Known Follow-ups。未授权范围不得顺手实现。

## Outcomes

当前实现恢复 UI job，允许独占 mapped UPLOAD backing 在容量内原地更新，保留旧快照/native GPU 使用，补齐异常 join/Get/清理、cache quad 分槽与popup预建。
在inplace01有效结果之上补齐真实Flush/GBV、production reload四模式、1000-visible成对像素、实际多窗口resize/close/worker重启/CDB及双主题UI-only，M2-01～06闭环并标PASSED。
修复hidden Dock标志传播及WinWindow隐藏定位；最后Engine b572133f、Editor65ddc599，证据见acceptance01。历史失败、启动超时与SDK/N/A各自保留边界。前台诊断USER-SKIPPED，性能USER-DEFERRED；M3按用户要求未启动。

## Resume Protocol

只读取 README.md、本文件、当前 milestone。依据最新记录恢复，不跳过未通过门禁；每完成可验证任务更新此文件，保存原始测试产物位置，不复制海量日志。
恢复时先读acceptance01汇总与源码快照；M2已PASSED，不用f94590ba串行UI历史程序代替当前实现证据。用户明确先不进行M3，未经后续明确恢复不启动下一阶段。
`StreamingRenderSubmission_M2_20261204_resume01` 中 `fixed/run.json`、`ui-comparison.json`、`exception-check-fixed/run.json` 等仅供先前串行 UI 回归参考。
无本轮遗留Editor/CDB/RhiValidation实例；旧foreign PID不作为新会话授权，操作前重新发现实际进程。M2 PASSED；M3与性能均USER-DEFERRED，前台诊断USER-SKIPPED，后续验证继续后台。
