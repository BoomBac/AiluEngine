# Graphics Analyzer — Progress

## Purpose / Scope

本文件是本 ExecPlan 的唯一阶段状态入口。目标为原生 Graphics Analyzer；M3 只读 DAG 已验收，当前实施 M4 历史纹理与最终验收。

## Non-goals / Architecture Constraints

不实现 GPU replay、shader debugger，不改 S7 离线 JSON v1，不接管 S3/S5。Engine 不依赖 Editor；最终 Capture 只持有不可变值快照。
当前用户明确要求在 master 实施，替代 M0 原建议的独立实现 worktree。保留原有 dirty files，构建和 GPU 运行不覆盖其他并行任务。

## Baseline

- 实际 HEAD：`edab2647b7d00a467e8dfcad38e136119fa9c3f0`；branch：`master`。
- Checkout：`C:/Users/BoomBac/OneDrive/AiluEngine`。
- 原有修改：`Editor/dock_layout.json`、根 `README.md`、`Test/BenchmarkUsage.md`、`Test/ProfilingUsage.md`；未跟踪 `Test/PerformanceTesting.md` 和本计划目录。
- 执行期间另出现 `Editor/Res/UI/main_widget.json` 的并行修改；不属于本任务，保持原样。
- 普通 git status 被 DirectXTex 子模块权限阻断；`git status --short --ignore-submodules` 成功，不代表子模块完整审计通过。
- 构建：`build-debug`，`F:/AiluEngine/build/debug`；输出 `F:/AiluEngine/artifacts`。S3/S5 各自 suite/cache/artifacts 与此分离。
- 本轮证据根 E：`F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m1-01/`。
- 计划旧 GitHub 参考 `34fc5893`、S7 旧文档参考 `61d80838` 均不是本轮实际基线。

## Target Outcome / Relevant Files

总体目标、阶段范围见 README。M0 所有权、真实调用链、逐阶段精确写域与 fixture 见 `m0-audit.md`。
M1 主要文件：FrameCapture types/session/finalizer；RenderGraph/RenderGraphSnapshot；RenderPipeline；DX12 Context/CommandBuffer；
`Test/GraphicsAnalyzerCaptureValidation.h`、`Test/RhiValidation.cpp`、`Test/RhiCommandPacketValidation.h`。长期事实同步 `Doc/architecture/render-graph.md`。

## Current Milestone

**M4 — Captured Texture Preview & Final Validation**，状态：`ACCEPTED`。M0–M4完成；M1性能由最终匹配配置A/B补验关闭，范围为Debug串行Capture-off用例。

M1功能、Debug构建、完整宏0默认ALL与RhiValidation OFF target的既有结果保留；最终A/B补验见本文末M4证据。
历史上用户先停在M1，再授权继续M2/M3/M4；保留当时PERFORMANCE_PENDING记录，不把后续测量改写成早期已完成的结果。

## Milestones / Progress

| Milestone | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | uncommitted | `m0-audit.md`、当前用户主干实施授权、S7/S3/S5 审计 |
| M1 | USER_RELEASED_FOR_M2 / PERFORMANCE_PENDING | uncommitted | E 下 Debug、native-02、macro-off-full、s7-compat、capture-off-ab |
| M2 | ACCEPTED / BASELINE_LIMITS_RETAINED | uncommitted | CPU 160、Debug-02、private native-03、双主题/旧新窗口/预览/8 DDS PASS |
| M3 | ACCEPTED / MEASURED_DRAW_LIMIT_RETAINED | uncommitted | E3 下 CPU4495+168、Debug04、native03、large paint实测 |
| M4 | IN_PROGRESS | uncommitted | E4: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m4-01/ |

M1 已实现：

- Pipeline 在上一帧 render join 后、任何 output/view Graph 录制前 BeginFrame；低层 host 显式 BeginFrame，移除后端帧末启动。
- Capture 保存 frame index；每个 Graph 执行使用进程单调 ID，保留同 View 多次执行。
- 共用轻量值 DTO；queued metadata 持有 immutable graph snapshot + scalar pass identity，worker 不再读取已回收 Graph/Pass/ResourceNode。
- Dependency 从 Compile 相同 producer/consumer 关系生成，保留 handle/version/usage/subrange，含 ordering-only WriteAfter。
- Preview pass 显式标记 internal-debugger；Session 在预算允许时复制/保存快照，依赖增长在分配前计费。
- DX12 实际提交处捕获存活 transition/UAV barrier；不修改 barrier 调度和资源生命周期。
- S7 原四源 Debug fixture 和 JSON v1 consumer 保持兼容；FrameCapture/TextureDebugger 服务职责保持独立。

## Decision Log

| ID | Date | Decision | Reason |
|---|---|---|---|
| D000–D003 | Plan creation | Capture/TextureDebugger 职责独立；只读 Canvas；稳定身份；先处理 S7 边界 | 原计划约束保留 |
| D004 | 2026-11-28 | 本任务作为维护者主干变更，独占所需 Capture/Graph schema；S7 保持离线只读 | 当前用户明确要求在 master 实施；不重复请求授权 |
| D005 | 2026-11-28 | BeginFrame 放在 Pipeline 旧帧 join 后；backend 只 Finalize | 原启动过晚会遗漏 Graph；不能提前到上一帧仍运行的 Application::BeginFrame |
| D006 | 2026-11-28 | packet 持有值快照；进程级 execution identity | Graph EndFrame 早于 native recording；不同 Graph 的旧局部序号会碰撞 |
| D007 | 2026-11-28 | Snapshot 头不引入 CoreType/Shader registry；诊断 access 使用轻量值字段 | 保持原 S7 四源 Debug 独立链接，无新增 Engine/RHI 依赖 |
| D008 | 2026-11-28 | 保留现有 CancelCapture 的 joined-recorders 契约 | 本任务不扩展为任意线程可立即删除活动 Session 的 API |
| D009 | 2026-11-28 | 用户选择本轮停在 M1，性能待验收 | 外部 Editor/RenderDoc 占用；不豁免 M1 Gate、不进入 M2 |
| D010 | 2026-11-28 | 后续明确“继续 M2”释放阶段准入，M1 保持 PERFORMANCE_PENDING | 新指令替代 D009 的停止范围，不伪造性能 PASS |
| D011 | 2026-11-28 | 旧窗口与工作台复用同一 Panel；EditorApp 持有轻量 preview owner | 避免重复请求状态，隐藏/关闭只释放本人请求 |
| D012 | 2026-11-28 | Captured 元数据不请求 live 像素；旧图像序列（默认原生 DDS）明确为未来 live 帧 | 历史像素属于 M4，同 View 重复 execution 的未来匹配明确 unavailable |
| D013 | 2026-11-28 | 用户选择等待并行任务释放后完成 M2 原生验收 | 不在 CPU/build 检查后收尾；等待期间准备私有源码、资源、项目和独立 Debug runtime |
| D014 | 2026-11-28 | Live Panel 在替换 DTO 前按 pass/access/output 槽重绑 selected/pinned handle | 实际 RGHandle 每帧递增；不能把句柄变化当作槽失效而每帧清 preview generation |
| D015 | 2026-11-28 | M2 在独占私有原生回归后验收，保留已证实的原路径限制 | 不把多 mip readback 失败/无效 Wireframe 样本当 PASS；单 mip DDS 与预算内 CaptureAll 独立正向通过 |

## Surprises & Discoveries

1. Session 原先在后端帧末才启动；前端 ActiveSession 检查可遗漏 Graph metadata。
2. 原 CapturePassMetadata 借用 Graph/CompiledPass，Graph EndFrame 已在 worker 解引用前清空这些数据。
3. Barrier DTO/Writer 原本存在，但没有生产录入调用；native-01 因 barrier 为空失败，修复后 native-02 通过。
4. 首轮 iterator subtraction 命中仓库泛型运算符；改用 std::distance。测试内两个 EResourceUsage 命名空间歧义已用限定名修复。
5. Snapshot 初版引入 CoreType，触发 S7 standalone Debug Assert 链接依赖；轻量化后原四源 /MDd 编译/回放通过。
6. S3/S5 既有 baseline Engine 的 Tracy/FSR 配置与主干不同，不能用其现成 DLL 宣称 M1 性能无回归；已准备匹配基线，采样被外部 GPU 占用阻止。
7. 匹配编译的 sizeof（baseline→current，字节）：CapturePassMetadata 16→32，SubmitParams 536→552，CommandBuffer 104→120；
   PassAccessSnapshot 112→104，PassSnapshot 88→96，DebugSnapshot 224→256，RenderGraph 920→912。固定结构增减不能概括为所有数据均变大。
8. A/B 补充核对的 8 个真实 submodule HEAD 均与 edab2647 gitlink 相同、dirty_count=0；保留初始普通 status 的权限失败记录。

## Validation

日期均为 2026-11-28，完整日志保留在 E，不复制到本文。

| Check | Result | Evidence under E |
|---|---|---|
| M0 source/ownership/parallel isolation | PASS | `m0-audit.md` |
| `cmake --build --preset build-debug`，最终产品状态 | PASS exit 0，Engine/Editor compile+link | `build-debug-04.log` |
| `cmake --build --preset build-debug --target RhiValidation` | PASS exit 0 | `build-rhi-validation-04.log` |
| GRAPHICS-CAPTURE | PASS exit 0；同步串行、同步 JobSystem 并行、真实异步 worker 三模式 | `native-02/graphics-capture/{result.json,graphics-capture.csv,graphics-capture.json}` |
| 每模式独立 oracle | 2 View、3 executions、12 Pass、15 resource edges、9 dispatch、3 native barriers；精确事件/访问 remap | 同上 |
| failed graph / tiny budget / canceled queued capture / recovery / capture-off immutable history | PASS | `native-02/graphics-capture/graphics-capture.json` |
| 原 CMD-WORKER | PASS exit 0，异常取消、恢复、pooled writer 清理 | `native-02/cmd-worker/result.json` |
| 原 RG-CONTRACT | PASS exit 0 | `native-02/rg-contract/result.json` |
| D3D Debug Layer | 上述三例 errors=0，完整 callback/message evidence | 各 `result.json` / `debug_messages.log` |
| 宏 0 受影响代码 | PASS，5 TU `cl /Zs /Y-` exit 0；不是完整 build/link | `macro-off/recheck-02/results.json`、rsp/log |
| S7 原有 native /MDd 四源及 v1 loader/DOT | PASS compile/fixture/loader exit 0 | `s7-compat/result.json` |
| Capture-off 匹配基线 A/B | NOT_RUN / WAITING_FOR_RESOURCE；用户本轮保留待验收 | `capture-off-ab/{provenance.json,configuration-comparison.json,resource-blocker.json,abba.log,Run-Abba.ps1}` |
| 整套宏 0 build/link | PASS exit 0，Engine/Editor/default ALL；RhiValidation target 亦 exit 0 | `macro-off-full/validation-result.json`，仅构建/链接，不运行 OFF 捕获 case |
| M1 新 Editor UI / 双主题 / 捕获纹理图像 / 实际视觉验收 | NOT_RUN | 不属于 M1 数据层证据 |
| 公共 RHI header 依赖边界 | PASS，errors=0 | `public-header-check.log` |
| git diff --check | PASS | 当前任务差异检查 |

native-01 的 GRAPHICS-CAPTURE 失败及各首轮构建/S7失败日志保留；没有删除失败、放宽 oracle 或把后续成功覆盖到旧目录。
未运行 GBV，不从 metadata/Debug layer 检查推出图像或视觉通过。

### M2 final evidence

证据根 E2：`F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m2-01/`。精确原生字段和失败记录见 E2/`native-acceptance-report.md`。

| Check | Result | Evidence under E2 |
|---|---|---|
| CPU model/ownership | PASS 160 checks，无 Engine DLL/GPU | model-smoke-03.log |
| 正常 codegen / default ALL Debug | PASS；D014 修复后完整 Debug 再编译 exit 0 | codegen-bootstrap-03.log, build-debug-02.log |
| 隔离资源 Editor target / actual binary | PASS exit 0，独立源码/资源/输出，非宏关闭构建 | native-private/build-editor-02.log, native-03/host.json |
| Capture / 多 View / immutable selection | PASS 七 View/execution、非空选择清理 | native-03/capture-multiview-01, graphs-04 |
| 真实三类事件与原 Inspector | PASS Draw/Dispatch/Barrier + 六页/bindings/filters | native-03/event-kinds-01, native-02/events-02 |
| Resources / Before-After / subresources | PASS metadata + 真 Live、Mip1、Slice3/DepthLinear | native-02/resources-01, native-03/live-01, mip-01, slice-01 |
| 通道/曝光/色彩/导航 | PASS 原生像素变化，恢复等于基线 | native-03/display-01 |
| Thumbnail / Pin / AllLive / CaptureAll | PASS 六结果同一帧；另保留固定 64 MiB 预算拒绝 | native-03/thumbnails-path-01, thumbnails-02 |
| 旧 FrameDebugger / 旧新 Texture owner | PASS 捕获/六页/筛选；焦点归属/关闭失主保留 Live | native-03/legacy-frame-02, ownership-01 |
| 最终双主题 / Dock / hide-reopen | PASS content_scale=1，原生截图实际检查；重选后 Live/Freeze | native-03/themes-final-01, layout-04, hide-reopen-01, reopened-live-02 |
| 未来八帧序列 | PASS 单 mip input0；8 valid DDS，source frames246587..246594 | native-03/export-finalblit-01 |
| 正常 shutdown / lock / 原空 scene | PASS exit0、lease可独占打开、Main与模板SHA256相同 | native-03/cleanup-validation.json |

E2/validation-result.json 保存构建/原生层级、源文件 hash 与私有产品 overlay 对照。C++ 产品最后修改是 D014，之后只有验收 driver/文档变更。
期间其他并行任务新增的 asset-system/BuildAssetGraph/PackageBuilder 文档与测试修改均保留，不把本任务旧构建结果扩展为它们的最终验证。

### M2 initial native attempts — historical

- `native-private/native-01`：独占锁获取后启动失败，exit `0xC0000135`；隔离目录缺少 dxcompiler/dxil/FBX/PIX runtime DLL。
  仅复制主 Debug output 的精确依赖 DLL（不替换隔离 Engine/Editor），哈希与诊断见该目录 `startup-diagnosis.json`。
- `native-private/native-02`：持锁 PID 19988，实际 session/pipe/project 核对通过。最初 hidden startup 的 probe 阻断保留，
  仅显示本任务 HWND 后 probe-02、fixture-01、camera-01、open-01、capture-01 均 exit 0。
- 实际是主窗口内的 floating Dock，与 main HWND 相同；主窗口 capture 与 Pillow presented capture 均含工作台，不沿用“必为独立 OS window”的假设。
- resources-01 PASS；events-01 失败来自 driver 把 filter 的 ExpandAll 变化当作筛选失败（唯一新增一个展开子行，数据/身份不变）。
  规范化展开状态后 events-02 严格断言 PASS；六页 Inspector、Draw filter 完成原生交互。
- themes-02 PASS，Light/Dark 实际截图均已人工图像检查；同一 dock rect 与 MainSplit ratio 完全相同。其他 Editor 面板旧布局差异不纳入本任务修改。
- graphs-01 BLOCKED：camera preview 只在 dirty/edit revision 变化时执行，选相机之后的捕获帧只含主 View；改用一个 UpdateTick Light Probe 的六面渲染做稳定样本。
- live-01 BLOCKED：其中显式 RGBA16F 的 MotionVector access 已插入 boundary preview pass，仍不显示 preview；
  查明 Panel 每帧先清 old handle 的 backend request，导致有效结果被丢弃。额外选过的 ColorAttachment 实为 R11G11B10_FLOAT，
  不属于旧 debugger 支持格式，不能用它当该修复的正向样本（格式映射以 Texture.h 为准）。
  D014 修复已同步主/隔离源码；主 `build-debug-02` 和 private `build-editor-02` 均 exit 0，overlay hash 见 `native-private/live-rebind-overlay.json`。
- PID 19988 正常关闭 exit 0、lease 释放；私有测试 scene 文件仍是原空模板，没有保存测试实体。`native-03` 随后取得独占 lease，完成上表 final evidence。

上述失败与阻断证据全部保留；native-02 没有被改写成完整 M2 PASS。

CPU smoke 使用重复 pass/resource 名、2 View/3 executions、非数组下标 event ID、handle version 和重排事件。
还验证 Live 更新重绑定有效 access、保留用户 mip/slice 并按缩小后的 desc clamp、失效槽清理、Captured/Live 隔离及过期 owner 不能释放新 owner。
Panel 源码对照保留六 Inspector tabs、filters、Binding/Invalidation/Statistics；该源码审计不等价于原生功能验收。

## Blockers

- 当前无阶段blocker。M4功能/原生/最终Debug性能Gate已通过，M0–M4完成。
- M1原性能待验收由最终匹配配置8轮A/B关闭；未覆盖Release/并行/GPU busy time或post-warmup分配。
- 原 S3/NeonSurvivor/RenderDoc 占用属于历史资源阻断；等待释放后才取得统一 lease。私有 M2 host 已退出并释放，不控制其他进程。
- 多mip readback footprint缺陷已由M4修复并通过6子资源逐像素oracle；Wireframe等其他原路径缺陷仍保持Known Follow-ups。

## Known Follow-ups

- Barrier payload 当前使用 native resource 的诊断 object identity，RG access 使用 wrapper identity；两者不能直接按 resource_id 相等联结。
- 本阶段只捕获实际 transition/UAV barriers；aliasing 和 queue reconciliation barrier 仍未纳入事件。
- 首版没有可靠映射到capture/pass的新GPU timestamp；M4已实现历史像素与fence/预算/取消及窗口生命周期。
- S3 的 DockManager/CPU texture 请求及 S7 导出增强均保持原范围，不顺手修改。
- M4修复原多mip footprint累加；6子资源memory readback、默认单mip DDS64texel和PNG回归分别验收，不把其中一种结果代替其他层级。
- Packed/压缩/MSAA/3D/packed depth-stencil历史转换仍Unsupported；原生UI真实prefilter10mip尝试返回Unsupported，未冒充像素通过。
- M3大型Canvas全图与MiniMap成本保持已测量限制；未覆盖GBV、多DPI、完整Editor视觉认证或Release性能。
- 原 Wireframe 无生产者输入构图失败、首次 PathTracer 编译阻塞留档；已恢复 Lit/Fog/相机设置，不在本任务修 renderer 或 shader compiler。

## Next Step

计划归档至completed；本轮不再启动新功能。后续格式扩展、GPU timestamp或可用性follow-up另行立项。
新增GPU验证必须取得统一lease；不得复用历史PID/坐标或覆盖并行任务dirty changes。

## Outcomes

M4功能完成：显式历史thumbnail/full、精确pass boundary与独立CPU像素、预算/取消/retirement、UI与旧入口收敛。
CPU416+168+4495、完整主干Debug、私有产品构建、GPU344checks/43images/1352texels及既有回归通过。
Capture-off固定8run全部strict PASS，时间和进程peak memory中位数无正向差，按该Debug用例验收；M4 ACCEPTED，M0–M4完成。
原失败尝试与能力限制保留；无commit/push，未覆盖并行任务修改。

## Resume Protocol

读取README、本文与当前m4文件，先核对E4最终机器结果与实际源码/dirty changes。
M4私有Editor、全部native与A/B宿主正常退出，lease已重获验证；新验证使用新的F盘目录和统一lease。
保留全部历史失败、测量限制与并行任务修改，不复用历史PID/输入坐标。

## M2 authorization and implementation boundary — 2026-11-28

D010: User explicitly requested continuing M2 after the M1 checkpoint. This releases entry into M2 while retaining the unmeasured M1 performance gate.
M2 owns GraphicsAnalyzerWindow/Model/PreviewState and extracted FrameDebuggerPanel/RenderGraphTexturePanel; legacy Dock windows wrap those same panels.
EditorApp owns shared preview arbitration state (no new global singleton or Engine service); active/focused user intent claims one live preview owner.
Hidden/inactive panels only release their own requests. Source/Pass/Event/Access identities remain capture-qualified, without name-based matching.
Captured metadata never resolves a historical transient texture into a live image; pixel history remains M4.
Additional exact shared paths: Editor/Inc/EditorApp.h, Editor/Src/EditorApp.cpp (state ownership), Test/CMakeLists.txt (CPU-only smoke registration).
The existing next-live-frame disk export needs a minimal backward-compatible ImageCapture selector extension: view filter + pass declaration record index,
with matching values passed by RenderGraph::Execute. Exact Engine paths: RenderGraphImageCaptureBridge.h/.cpp and RenderGraph.h/.cpp.
No FrameCapture/RenderGraph snapshot schema, scheduler, GPU copy implementation or TexturePreviewWidget changes are introduced by M2.
Disk export is labelled as future live frames; repeated executions sharing a View remain explicitly ambiguous for that legacy path.
The historical external Editor/RenderDoc conflict was respected; M2 native acceptance later completed under its own lease and the private host exited normally.


## M3 authorization and implementation boundary — 2026-11-28

D016: 用户明确在当前主干实施 M3，并提醒其他分支并行。沿用 master/edab2647 dirty 基础，不操作其他 worktree/进程。
M3 只新增 Editor RenderGraphCanvas/Model、工作台选择联动、CPU/native 测试及本计划/架构文档；不修改 Engine schema、S7、GraphDocument。
模型/UI/原生测试在互斥文件域内并行；父代理统一注册测试、编译与验收。构建只能 build-debug，产物 E3。
D017: Live DTO 未生成 capture-only dependencies，Graph Canvas 只接受完整 captured metadata；Live 面板仍可用。
普通 edge 选择 consumer exact access；ordering-only WriteAfter 选择 producer output，不虚构 consumer read。
最终状态 ACCEPTED：主干完整Debug、CPU4495+168、独占原生与实测绘制完成；M4不在本轮范围。
## M3 final evidence — 2026-11-28

E3：F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m3-01/。详细总表 native-acceptance-report.md，机器结果 validation-result.json。

| Check | Result | Evidence under E3 |
|---|---|---|
| DAG/model independent oracle | PASS4495；精确逐边、重复名称/版本、64平行边、4096重复read、深/宽图及异常数据 | canvas-smoke-03.log |
| Shared selection/owner | PASS168；普通与ordering-only、重复read各自access、跨图清理 | selection-smoke-03.log |
| Primary default ALL build-debug | PASS exit0，最终产品 | build-debug-04.log |
| Private final actual Editor build | PASS exit0，隔离源码/资源/输出 | native-private/build-editor-05.log |
| Real capture and selection | PASS初始23/38，edge16→Pass2/Event11/R125354v1/Before0；Graph页保留 | native-03/selection-01 |
| Navigation/filter | PASS nativewheel/middlepan/Fit/MiniMap、搜索/type/resource/internal | native-03/navigation-01, filters-01 |
| Multi View/execution | PASS7个View，选择清理且capture/frame不变；主图27/43 | native-03/multiview-fixture-01, graphs-02 |
| Dark/Light native and visual | PASS几何相同，fit/110%实际截图检查；client1491x902，scale1 | native-03/themes-01, detail-03 |
| Live incomplete DAG refusal | PASS空Canvas和明确提示 | native-03/live-boundary-01 |
| Large actual Canvas paint | MEASURED synthetic4096/4032；91/52个预热后样本 | canvas-paint-benchmark/paint-summary.json |
| Cleanup/provenance | PASS源码hash parity、Main场景hash不变、exit0、lease重获、benchmark恢复 | cleanup-validation.json |

D018：重复相同Read按Compile的consumer input record顺序消费对应access；64平行边端口间距按节点高度约束，控制点不额外越界偏移。
D019：原生启动发现SplitView子项仍调用LinearSlot断言，移除后重编/复验；截图发现placeholder默认值与pressed背景误用，修复后最终native03通过。
D020：大型图仅要求实测，未预设FPS/时间门槛。Debug全图paint中位102.657ms/p95 104.772ms；局部80–92%视口中位9.700ms/p95 11.726ms。
局部主视口仅绘6–8节点/6边，但MiniMap仍遍历全图。保留全图重绘和MiniMap LOD优化为follow-up，不宣称高帧率或零开销。
私有合成overlay只测Canvas真实RenderImpl，不能代替编译图oracle或原生选择验收；已按hash恢复源码/EXE/DLL/PDB。

所有首轮失败与driver阻断保留：native01启动断言；native02截图修正；graphs01/detail01的All-frame前置假设；detail02倍率不足；
close-for-multiview在有意关闭后截图阻断；首次benchmark缺LOG变量。最终成功不覆盖这些目录。
未运行GBV、GPU时间、M1 A/B、多DPI或整Editor视觉认证。可选Blender插件在私有基线缺DLL，不作零日志声明。

## M4 authorization and implementation boundary — 2026-11-28

D021：用户明确继续当前主干M4并完成对应验收，保留其他并行任务改动。HEAD仍edab2647/master，全部旧dirty保留。
E4：F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-m4-01/。
D022：复用现有ImageCapture在原Pass cmd内的Before/After readback与实际提交Fence，不采用后置PreviewPass假设精确After。
新增memory-only结果sink；CPU保存独立linearRGBA32F，主线程按需上传预览。MetadataOnly默认零额外纹理复制。
Thumbnail是捕获时copy的精确子资源经Fence后生成缩略图；仍按完整选中子资源预算readback，不暗示低分辨率GPU复制。
GPU预览逻辑字节、readback buffer和CPU历史像素预算分开；不把逻辑预算称为物理显存。
16个显式access selection、64个mip/slice结果上限；选择在RequestCapture时复制冻结，实际frame/view/execution/handle在目标帧绑定。
本段开工状态原为实现中/验收NOT_RUN；最终完成情况以下表为准，不沿用旧性能豁免。

## M4 final evidence — 2026-11-28

最终状态：`M4_ACCEPTED / PLAN_COMPLETED / M1_PERFORMANCE_ACCEPTED_SCOPED_DEBUG`。HEAD/branch仍edab2647/master，无commit/push。
E4总表native-acceptance-report.md、机器结果validation-result.json；原失败目录全部保留。

| Check | Result | Evidence under E4 |
|---|---|---|
| CPU conversion/transport + shared selection + DAG | PASS416 +168 +4495 | pixels-smoke-01, selection-smoke-01, canvas-smoke-01 |
| Primary full Debug / final native target | PASS exit0 / exit0 | build-debug-final.log / build-native-targets-09.log |
| Isolated actual Editor/Engine/RhiValidation | PASS exit0；51产品source hash一致 | native-private/build-private-02.log, cleanup-provenance.json |
| Exact pixels / identity / Before-After | PASS344checks、43images、1352texels；3modes、2View/3execution、3mip×2slice | native-pixels-05/native/captured-texture.json |
| Pool / budgets / cancellation / retirement | PASS24frames×3graphs原wrapper复用；独立3预算拒绝；真实queue gate/fence；weak refs释放 | native-pixels-05/native/captured-texture-reuse.csv及stage CSV |
| Existing FrameCapture / RenderGraph / workers | PASS，D3D debug errors均0 | regression-metadata-01, regression-rg-01, regression-worker-01 |
| Default disk / memory-only transport | PASS DDS64texel、PNGheader、6subresource memory逐像素/无磁盘 | native-pixels-05/native |
| Native UI / presented visual | PASS默认metadata、thumbnail/full、Live/Captured ROI、通道/导航、Light/Dark、close/reopen | native-ui-01六阶段；实际Light/Dark/Alpha截图复核 |
| S7 original standalone / JSON v1 | PASS compile/fixture/loader/DOT | s7-compat/result.json |
| Capture-off matched ABBAABBA | PASS scoped Debug；8/8strict、每arm720samples | capture-off-ab-02/ab-result.json, AB-REPORT.md |
| Cleanup / diff | PASS正常exit0、Main未变、lease重获、git diff --check | cleanup-provenance.json, cleanup-lease.json |

D023：历史图像走原pass内ImageCapture+真实fence；修复多mip相对footprint累加，不增加另一套GPU同步/线程框架。
D024：资源池fixture保持每帧3个并发lease，严格证明原捕获wrapper复用；UNORM用明确bytegrid clear消除0.5半码舍入歧义，原1e-6 oracle未放松。
D025：GPU timestamp/physical allocation/aliasing unavailable，不用CPU时长或descriptor估算代替。已完成CPU像素由capture持有，UI上传只在main thread。
D026：最终性能接受仅限本次Debug串行50-pass Capture-off：A p50/p95=15.37820/16.22466ms，B=14.99295/15.564705ms；
B−A p50=−0.38525ms（−2.50517%），最大arm内runmedian range0.42170ms，不宣称优化或统计等价。
Windows peak private中位A2006.750000/B1978.060547MiB，差−28.689453MiB，arm内range69.839844/50.437500MiB；
peak working set中位A1964.132813/B1919.269531MiB，差−44.863281MiB，arm内range246.515625/222.531250MiB。
该进程采样包含启动/cache/driver/teardown，非post-warmup分配或leak证明；源代码capture-only分配guard与native结果回收另有独立证据。
两组使用同baseline fixture/config/oracle、CPU-idle原门槛；比较整个当前dirty Engine，不能单归因M4。

边界保留：UI未实际观察到pending关闭；严格在途检查由backend queue gate证明。实际prefilter10mip范围请求返回Unsupported，
UI像素多mip尝试未记PASS；3mip×2slice像素正确来自独立native oracle。GBV、多DPI、Release/并行与全Editor视觉/泄漏认证未运行。
低优先级UI follow-up：metadata Ready/images Pending时Live页Cancel禁用，切回Captured可取消；不影响底层取消/fence协议。
Type registry既存warning和M3大型Canvas成本仍保留；未重写为全Engine无warning/无开销。

历史失败：native01启动参数、02池复用夹具前提、03/04 UNORM半码oracle；最终05严格通过。
首个Capture-off baseline原生exit0但strict INVALID（fixture缺ShaderFeatureInterop.h）；补齐同一immutable baseline include后新02八轮通过，未覆盖旧数据或修改oracle。
