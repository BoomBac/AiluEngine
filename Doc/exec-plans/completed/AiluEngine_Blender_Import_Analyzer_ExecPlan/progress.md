# Progress — Blender Import Analyzer

## Current Milestone
M3 — PASS；M0–M3实施完成。最终The Shed报告和5项下一轮建议已交付，等待用户审核；不得主动开始转换算法实现。

## Progress
- [x] 审阅 20261213 上传源码中 BlenderLinkWindow、现有分页与状态逻辑、UITableElement/MemoryInsights 原生 UI 基础。
- [x] 形成分阶段设计与离线 UI 参考（模拟数据）。
- [x] 核对本地现有 Analyze producer、控制协议、mode policy、Automation 注册位置及测试。
- [x] M0 结构化原因和判定一致性。
- [x] M1 snapshot/聚合/API。
- [x] M2 原生 Editor 界面。
- [x] M3 优化机会、耗时关联与真实场景报告。

## Decision Log
- D0：扩展现有 Analyze/BlenderLinkWindow；不创建并列分析工具或新 IPC。
- D1：保留原路由语义；实际原因、诊断后补充原因和未来优化候选分开。
- D2：分离源材质、slot/reference、有效导出 work item、唯一 bake identity；不能以树行数推算烘焙次数。
- D3：一个快照支持真实的模式分析，不能从 UI 下拉选项推定导出行为。旧版继续展示原树。
- D4：UI 使用 native widget；HTML 用于布局和交互参考，不是运行时代码。

## Surprises & Discoveries
- 20261213 源码包缺少 Add-on/Plugin/Test/Doc；GitHub 可读旧版插件尚未包含此窗口的新接口。必须以本地实际代码为准；不能重做已有 Analyze 功能。
- 现有窗口仅 Sync 传 mode，Analyze 无 mode 参数；新分析应返回每种模式真实结论或明确 coverage。
- 现有 `AnalysisTree` 限定 mesh/material/texture，不能直接将 channel/node 追加成新 kind。

## Validation
| Gate | 状态 | 命令 / 证据 | 说明 |
|---|---|---|---|
| M0 | PASS | `BlenderImportAnalyzer_20261213/m0/summary.json`, `blender-final.log`, `sync-modes/summary.json` | Native 37 + 26 existing regression；仅分析，未运行 Cycles |
| M1 | PASS | `m1-final/summary.json`; `m1/control-smoke.log`; `m1/native-control-r2/summary.json` | native producer、1993 CPU checks、真实四API/旧树/Sync回归15项 |
| M2 | PASS | `m2/build-debug-r2.log`; `m2/native-analyzer/summary.json`的16项独立PASS + `m2/native-tail/summary.json`23项PASS；`m2/visual-review.md` | 原失败保持FAIL，tail核对相同binary/add-on hashes；实际图审范围明确 |
| M3 | PASS | `m3/native-proof/blender-final23.log`23/211；`m3/timing-final/summary.json`41项；`m3/control-smoke.log`2258项；`m3/shed-native-r3/summary.json`30项 | 真实报告/独立process稳定统计/实际Editor机会查询与图审；无Bake或Shed Sync |

## Blockers
本任务无阻塞。实际耗时缺少可靠关联，按契约显示unavailable，不阻塞核心诊断交付。其他 BlenderLink Performance M3 的大场景视觉失败不作为本任务 PASS，也不恢复长 Full Sync。

## Next Step
等待用户审核 `m3/the-shed-final-r2/material_bake_analysis.md` 中5项建议；批准后另立转换任务。本任务停止，不修改AUTO/Full/Preview策略，不实现转换算法。

## Outcomes
M0–M3 PASS，修改未提交。结构化共享诊断、bounded snapshot/Automation、原生三视图、只读反事实、严格timing适配与真实报告完成。
主报告：`F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/m3/the-shed-final-r2/material_bake_analysis.md`（同目录JSON/run/restoration）。
实际Editor：`m3/shed-native-r3/`；性能工程笔记：`Doc/performance/2026/2026-12-13-blender-import-analysis.md`。
Full1257 required identities，单位Mapping方案保守消除下界174→剩1083；其余候选不报可消除数或秒数。无实测生产加速结论，后续实现待审核。

## 追加记录模板（每项完成后填写）
- 时间 / Milestone / HEAD / dirty scope：
- 问题与实际证据：
- 解决方案、取舍与背后原理：
- 修改文件：
- Validation 命令 / 状态 / artifact 路径：
- 调用次数、数据或耗时变化（仅真实可比数据）：
- Surprises / Blocker / Follow-up：
- Next Step：

### 2026-12-13 / M0 本地基线与实现
- HEAD `c7ecc1487f834477b93a334eb9775cba8112740a`；启动时已有大量 staged/unstaged/untracked 改动。Blender Link 最新实现也是 dirty baseline，保留不覆盖。
- 已读 architecture index/plugin-system/asset-system/threading 的相关段落与 validation skill/workflow；producer 为 `Tools/Blender/ailu_live_link/analysis.py::Analyze`，现有 control/分页由 `LiveLinkControl` 和 `BlenderLinkWindow` 所有。读取 Performance progress 确认 M3 IMPLEMENTED / NOT ACCEPTED，不介入其验收。
- 当前 Full：`material_bake._RequiresBake` → `material_sync._can_export_direct[_uncached]`，override 在 use_nodes 后生效；Object 二次判断为 `_RequiresBakeForObject`；Preview 的 `requires_bake`/object route 直接 false，World 仍可能 bake。Analyze 现有 ReadOnlyAnalysisSnapshot 临时使用 Full 并恢复 mode，不执行 ExportPolicy。
- 给权威 `_image_source`/`_can_export_direct_uncached` 添加可选 recorder：生产仍保留短路，诊断继续收集通道，early failure 优先于 final approximation aggregate。增加有界 channel/node/group/socket/operation/reason、override、not_checked 与 Preview 语义。
- `_RequiresBakeForObject` 可选记录真正 atlas/no-UV 触发条件；`BakeIdentityKind/Value` 为生产与只读分析共用 equivalence 规则。保守全树空间/图片扫描明确标记；分析 session ID 不模拟 GUID collision repair。
- `analysis._MaterialReason` 使用结构化诊断摘要，保持旧树协议。尚未新增协议/API/UI，也未改变导出策略。
- 实际 Blender `D:/blender5.0/blender.exe`，Editor `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`，原场景 `I:/Downloads/the_shed/the_shed.blend`；无初始 Blender/Editor 进程。
- `import_analyzer_m0.py` native 33 材质 case、UV/atlas、共享/scale/modifier/spatial identity、mode 恢复和 side-effect guard PASS：`F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/m0/summary.json`；最终日志 `blender-r5.log`。未执行 bake、图片解码、网络同步或 C++ 构建。
- 首次测试 guard 引用了已移除的旧函数，改为当前 `_export_scalar_texture`。扩展 fixture 在同 scope 改材料槽后忘记清 metadata 导致两轮 FAIL，修正 fixture 的 depsgraph/update/cache 失效后 PASS；生产缓存语义未修改。保留 r2–r5 日志。
- M0 最终：`blender-final.log`/`summary.json` 37 native 材质 PASS，synthetic cycle guard PASS；既有 `sync_modes_smoke.py` 26 项 PASS。独立子代理复核发现 override 和 early image-resolution 原因角色问题，已修并加入回归；Mapping 记录 vector_type/常量 Location/Rotation/Scale，坐标上游未检查明确 not_checked。
- no-node BAKE 保留生产“不 bake”的优先级；no-surface BAKE 的 policy_requires_bake=true 与实际 invisible helper route=direct 分离。分析没有把 policy bool 当实际执行。
- `git diff --check` 通过；Python-only M0 不构建 C++。Sparse/OBJECT override/linked 等未修改的枚举路径留 M1 集成验证，不宣称 M0 已完整实测。
- Gate M0 PASS，进入 M1；新 UI 和转换算法均未实施。

### 2026-12-13 / M1 producer 与 native 初测
- `BuildSnapshot` 是 Analyze transport 和 headless report 的唯一生产者；共享 production `DirectMeshObjects`，generated prototype 按 `sync_instances` 首个 component/source 规则处理，保持 object-less material export，不能把其 own bake policy 当实际 native bake。
- additive BEGIN `analyzer_schema:1`，CHUNK 保留 objects 并增加 details；summary/material/binding/identity 分离。旧插件忽略新字段，旧 add-on 不发 schema 时新插件只提供旧树。
- 明确对象/prototype slot 为 binding 单位、instances 单独计数；空槽不生成 material/binding，单列 empty_slot_count；identity 统计只描述 required equivalence，不模拟 cache/GUID repair，不估算秒数。
- producer limits：tree/detail 200000、object/prototype 50000、instances scan 1000000、单 detail 256KiB、message 1MiB、累计64MiB、node evidence4096、node inputs128、group/visited64。超限显式失败、不发布部分结果。
- Native M1 初测 PASS（`m1/blender-r2.log`）：297 source materials、48 rows、3 instances、307 bindings、27 unique Full identities；包含真实 sparse/OBJECT override、同名 linked library、collection instance、GN generated component、257 slots、稳定重复统计、生产 material_guid 等价数、empty/null denominator、超限和只读 guards。尚未完成 C++ Automation gate。
- The Shed 原生同 producer 报告 `F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/shed/material_bake_analysis.{json,md}`；Full123 materials/1081 source-prototype rows/28467 instances/1289 bindings/1257 required identities；Preview material native bake=0，World 排除且仍可能 bake。
- `shed/run.json` 记录全部源码 hash、Blender版本、source 与依赖hash；source 前后均 `fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`。无 FullSync、Bake 或源文件 save。
- 首次 report 进程加载用户已安装旧 add-on，import 失败（`shed/blender.log`）；改为 `--factory-startup --disable-autoexec` 的 owned process 后 PASS（`blender-r2.log`），未安装/替换用户 add-on。runner 加 checkout import provenance guard。
- 两个并行子任务：Plugin M1 staging/Automation，Python producer独立review；不并行运行构建/Editor/GPU测试。当前只准备M1，不进入M2。
- M1 收尾 review：排除生产不发送材质的 empty external prototype，static-merge empty generated payload 同理，coverage 单列数量；保留 direct object 的不同调用顺序。补齐 decision/potential_blockers/identity/suppressed/allowed_approximation 分组，Preview 原因可查询且不计 required bake。
- 独立 native 最终 `m1-final/blender.log`/`summary.json` PASS：新增 unused、mixed、精确 row link、异常 scope 恢复、失败 End、失败报告失效旧PASS与finally restoration。report成功和失败各有receipt与hash manifest。
- `cmake --build --preset build-debug` PASS，日志 `m1/build-debug.log`；唯一 EXCLUDE_FROM_ALL 的 `BlenderLinkControlSmoke` 补 target build PASS，runtime1993 checks PASS，记录 `build-control-smoke.log`/`control-smoke.log`。不重复全编。
- 新四项 Automation 均 ReadOnly；summary/query/inspect/references 绑定 revision+connection_epoch，256页、1MiB响应。Plugin完成前暂存，End校验ID/引用/Scene row/count，旧producer只旧树；未知 reason 保留，未知filter明确拒绝。
- `control_window_native.py` 原生真实集成 PASS15 checks：Analyze→四API→旧树展开滚动→Light/Dark几何→小fixture FullSync成功End/增量→卸载重载。`m1/native-control-r2/analyzer_api.json` 为实际响应，summary记录Editor/Engine/Plugin/Add-on hashes、owned PIDs及restore全部true、exit0。
- 首次native运行缺Pillow，停止在首张capture前，清理与恢复成功；复用已有 `F:/AiluEngine/TestArtifacts/blp1/pydeps` 后通过，不安装依赖。失败保留 `native-control/`。
- M1 gate PASS；M2之前未改Editor UI。The Shed初步报告仍是M1较早schema evidence，最终M3将用最终代码更新，不拿旧hash冒充最终版本。

### 2026-12-13 / M2 实施中
- 先读ui-design-system/ui-layout/editor-runtime-boundary；视觉指南工作树被无关任务删除，仅以 `git show HEAD:Doc/editor-theme-visual-validation.md` 读取基线，不恢复用户删除。
- 实际浏览 `ui-reference.html`（localhost临时server；已停止）：1280×720/DPR1、Segoe UI12px、字体loaded；宽Overview4指标、520窄2×2，Materials窄搜索独占行/筛选下一行/列表上详情下；Dark/Light查看。记录 `m2/reference-spec.md`。HTML虚构Preview BAKE保留不适用于生产。
- UI子任务只修改原 `BlenderLinkWindow`；测试子任务扩展既有native runner/fixture。M2统一构建前不启动Editor，不重跑M1整矩阵。
- 为原生UI提供producer `summary.route_counts`（互斥source-material分母），legacy页material行additive `material_id`、mesh行`object_id`；不需要Editor重算route或按名称猜引用。
- 第四指标 `source_texture_count` 按source image ID去重，不含planned输出和重复树引用。`DirectMeshObjects` 为Analyze接受可选预算，在枚举阶段就限制集合；普通导出不传预算，返回集合语义不变。无节点材质直接记录实际参数，未链接Normal明确not_applicable。
- 对上述新字段和枚举的复测 `m2-producer/summary.json` PASS（同轻量native矩阵；297source/307binding/27identity、2source images；route_counts和分母一致），不重跑大场景或构建。
- Architecture已记录M1事实，Tools/Blender README加入同producer报告命令；性能工程笔记 `Doc/performance/2026/2026-12-13-blender-import-analysis.md` 已创建，M3后更新最终证据。
- M2第一轮构建FAIL仅新UI两处iterator差值被Ailu泛型operator-的ADL截获；3处统一`std::distance`后 `m2/build-debug-r2.log` PASS。保留首轮 `build-debug.log`；未修改数学库。
- 对多槽identity前缀构造作snapshot-local缓存/intern，前缀计入预算，防每个binding重复保存长slots字符串；不改变生产identity算法/缓存。`m2-producer-final` native PASS且生产GUID等价仍27；性能笔记记录复杂度和无实测收益限制。
- 正在运行 `control_window_native.py --analyzer`（tool session36622，目录`m2/native-analyzer`），源码UI冻结；259材质/282引用、完整分页/状态/两主题宽窄dock验收。已有Overview/Material/No-match截图实际查看通过基本布局，最终gate未出，不进入M3。fixture超时900s，避免将长UI验收误判为actor失联。
- 此轮最终FAIL仅 `native dock resize 850x800` timeout；16 checks PASS覆盖核心查询/导航/筛选/材质256分页/引用282分页/窄Dark-Light几何一致。最终`summary.json`保留FAIL，Editor0/Blender1（失败cleanup停止actor），restoration全true、owned均退出。不是完整M2 PASS。
- 实际view_image已看Overview、Material、NoMatch、Dark520Overview、Light520Materials：无重叠、旧详情清理、选中/disabled正常；宽/详情下部尚待补验收。testagent正在修driver mousedown后等待输入帧，并准备限定tail补测，避免重复已过矩阵。未修改产品Dock源码；当前不进入M3。
- tail `m2/native-tail/summary.json` PASS23 checks：mousedown后等待0.2s、分轴outer edge真实resize，520×620和850×800两主题几何、channel/reason/reference图、关闭重开、legacy回退、断连重连新revision、小Sync成功End/增量、插件卸载重载、无额外Analyze/Sync。Editor/Blender exit0，restore全true，owned进程退出。
- tail显式引用前轮16项独立PASS并验证binary/Add-on哈希一致；未把原FAIL覆写为PASS。原生输入driver修复无需产品构建，未修改Dock源码。
- 主代理实际图审窄/宽两主题及通道/节点证据/引用区域，基本normal/selected/disabled布局可读无重叠，详`m2/visual-review.md`。keyboard Tab focus/held pressed图未测，不宣称通用主题完全一致或shader parity。UI内部Registry调用次数未独立计量，分页行为与每帧预算由实际状态+源码确认。
- M2 Gate PASS，进入M3；保留首次失败证据和上述验证边界。

### 2026-12-13 / M3 实施与收尾验证中
- 新增任务专属 `analysis_opportunities.py`：受限数学常量、literal RGBA MIX端点、匹配真实active/render UV、单位Mapping四类保守证明，以及明确组合；其余TextureFactor/UVTransform/Normal/2D/Partial为candidate，不给伪造removal数字。
- 所有反事实通过共享 `_RequiresBakeForObject(...,material_requires_bake=predicate)` 重算其它槽/atlas传播；不修改生产predicate/节点/UV/identity partition。保留显式BAKE和未知阻塞，所有引用释放后才移除logical identity。候选pattern与未来转换实现分离。
- 元数据新增实际UV名、sampler/projection、image可用性、完整坐标来源/Mapping参数和Mix clamp。review修正legacy MixRGB属性`use_clamp`及Mapping上游instancer标志，防错误证明。The Shed大量Reroute坐标用生产 `_shader_source(...,with_socket=True)` 同一遍历解析，默认生产行为不变。
- M3原生fixture最终 `m3/native-proof/blender-final23.log` PASS23 scenes/211 checks，覆盖独立阻塞/组合、显式BAKE、atlas释放/保留、shared identity、clamp、实例坐标、sampler、linked、Reroute/Group命名UV、生产route与只读状态不变。
- timing适配只消费既有报告，不采集时间；最终纯Python41 checks PASS（`m3/timing-final/summary.json`），严格run/source/exporter/quality/mode/resolution/稳定identity，multi-identity batch保留整体inclusive wall、不均分，验证全部batch后只返回Top10。
- 实际历史 `blp1/shed-subset-01/diagnostics/f9497843-0f9f-4349-87b1-61fbdce04b88/blender_summary.json` 缺 verified correlation，mode=cold是测量标签，不是Full；不绑定本snapshot，UI/report unavailable。
- M3 `build-debug.log` PASS，EXCLUDE_FROM_ALL smoke目标PASS，`control-smoke.log`2258 checks PASS；C++/UI冻结待真实TheShed原生query/capture。
- 第一轮 `m3/the-shed-final` 图分析PASS且1257 identities，但report依赖清点把16个UDIM pattern误标missing（实际source texture paths无missing）。修report按真实image.tiles展开，保留原报告；同时完善Reroute/Group证据后正在生成最终 `m3/the-shed-final-r2`（session8901已结束，当前新session见工具记录）。不要拿首轮hash/机会数当最终值。
- testagent复用shed_control_actor/native扩展最终真实Editor查询/机会交互/两主题截图，预计与headless r2两次实际分析counts/opps对照；不运行TheShed FullSync。
- 最终headless `m3/the-shed-final-r2/run.json` PASS/reports_valid=true，418个真实依赖文件逐项SHA、missing0，源前后SHA均fe6294…c6e1。123 materials/404 source images/1081 source-prototype rows/28467 instances/1289 bindings/1257 known Full identities/unknown0；Full route9direct/112bake/2mixed，Preview123approximation且native材质bake0（World排除）。
- Reroute/Group解析后的真实机会：IDENTITY_MAPPING affected102materials/993identities，可证明消除下界174、剩1083；COMBINED_IDENTITY同174，不相加。2D862/Partial233/NormalStrength208/UVTransform12/TextureFactor8均candidate，removal=N/A。本样本常量折叠/IdentityMix端点/独立显式UV没有匹配，不能照demo推荐。
- 独立子代理源码review未发现false-proof blocker：严格UV/sampler/instancer/clamp约束、默认production路径未改、atlas共用判断、shared identity所有引用释放后才移除；identity partition保持原规则，收益是工作量下界不是实测秒数。
- 实际native第1轮`m3/shed-native`：只因ratio JSON往返1ULP exact比较FAIL；整数counts/opportunities完全相同，修driver只允许该派生ratio≤2ULP，计数/ID/机会仍exact，离线正负控通过。15s退出grace不足，实际最终0；改45s有界等待。
- 第2轮`m3/shed-native-r2` 11项数据/API/独立process稳定性/filter/inspect PASS，FAIL仅固定±480滚轮使机会row中心678↔198反复越过viewport255..619；root与UI代理独立定位driver overshoot。无产品scroll改动；cleanup两端0、restore无error。
- 只修driver自适应±240步进并记录实际几何，正在`m3/shed-native-r3`补验（session92347已结束，当前新tool session见工具记录）。Addon/Cpp冻结，未重复编译、不做FullSync；前两轮FAIL原样保留，M3尚未Gate PASS。
- 第3轮最终 `m3/shed-native-r3/summary.json` PASS30 checks：两次独立process实际Analyze的Full/Preview counts/opps一致、API过滤/inspect与报告一致、真实机会点击→Materials、两主题Overview/Material/Channel图、完整旧树精确row/parent/sourceID、源/418依赖/DB/资产文件/实体均不变。21个forbidden producer entry guard全部0。Editor/Blender均0、owned退出、restore全true、cleanup_errors空。
- 主代理实际view_image审查最终The Shed机会表174/N-A、真实筛选102源材质、selected334-ref材质和通道区域：窄dock滚动正常、文本/选中/禁用状态与两主题可读，没有叠盖/假数据。此为原生诊断UI验收，不是材质渲染parity。源码独立review与M3 fixture支持proof边界。
- 最终 `final-regression/sync-modes`26项PASS；`final-native-regression` M0 native37 + M1原生矩阵PASS，含当前M3集成后的只读/异常恢复；无需再次构建或重跑大场景。
- M3 Gate PASS。5项建议按报告：单位Mapping/匹配UV（174下界）、二维纹理图（862候选覆盖）、Partial Channel/Surface（233）、Normal Strength（208）、UV Transform（12）。不同项重叠，后四项N/A不是消除数；本样本不优先推荐零命中的demo规则。
- 所有中断/FAIL证据保留；本任务没有实际执行材质/World bake或Shed FullSync，也未改变导出策略。完成后按仓库规则归档整个ExecPlan目录，后续只等待用户审核。
- 最终receipt：`F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/final-receipt.json`；写入前重新核对当前源码/Addon、三项binary、JSON/MD/packet报告及原始blend SHA一致，所有恢复已完成。最终The Shed图审另记 `m3/shed-native-r3/visual-review.md`。
