# M6 — 有界两次漫反射

## Purpose / Entry

M5 Passed。为多次颜色串染/较深室内加入明确的两次漫反射能力。
这是功能扩展；保持单次模式可选且默认兼容，不借此扩大到镜面路径、玻璃折射、焦散或无限反射。

## Relevant Files

surfel_lighting.hlsl、gi_ray_lighting.hlsli、共享 surfel query helpers、SurfelGI.h/.cpp、Scene::SurfelGIComponent 配置源 header（若需持久化）。
修改反射前读 reflection-codegen.md；新增 UI 前读 Editor UI 合同。
验收工具：Test/SurfelVisibilityGpuAcceptance.cpp、Test/PrepareSurfelSingleCompatibility.py、Test/AnalyzeSurfelSingleCompatibility.py。

## Implementation

1. 定义反射阶数与能量域：命中面直接光/发光/天空反射、第一阶 surfel 照度、第二阶反馈的确切含义。
   统一 scene-linear 照度/辐亮度、Lambert albedo/PI 与采样 PDF；相机 pre-exposure 不得进入持久照度池。
2. 上一帧只读第一阶场与本帧写入分离，通过显式 ping-pong/快照和 RG Read/Write 管理。
   第二阶只能读取第一阶贡献，不能读“第一+第二阶总和”再累加，从而偷偷变成无界多次反馈。
3. 把有需要的世界空间查询提取为 Engine shader 共享函数，不能让 ray-trace 路径依赖 Deferred GBuffer 的隐式状态。
   继承 M5 可见性、M1 owner/generation 与 M2 失效域；过期或不可见样本不得进入反馈。
4. 保持 direct environment 的既有 IBL 职责，明确第二阶天空反射路径，防止在直接 IBL 和 GI 中重复计能。
5. 单次/两次切换、场景变化、布局变化和设备资源重建正确失效相应阶的历史；禁用模式不保留无主资源。
6. 在实施前冻结两次模式额外 ray/dispatch/memory/GPU-ms 预算，提供明确可回退的单次模式。
   新持久属性缺省为现有单次行为，验证旧 .almap 和 round trip；正常 codegen，不手改生成代码。

## Validation / Acceptance Criteria

- 单次模式与 M5 基线匹配：固定控制 ROI 的平均 HDR 相对差 ≤1%，无新增反射能量。
- 黑材质/无发光/无光控制无自发增亮；关闭光源后反馈按 M2/M3 响应消退，不保留自激历史。
- 漫反射颜色串染、两次间接照明凹室与白色高反射率夹具：固定参考 ROI 的稳态能量与匹配“两次”参考均值误差 ≤10%。
  参考必须显式限制反射阶数并匹配 sky/material/light，不用任意曝光拟合误差。
- 至少 3000 帧反馈稳定性：无 NaN/Inf、持续能量增长或周期振荡；对材质/灯光变化和移动遮挡仍保持正确失效。
- 一/二次切换、reload、scene switch、resize 无跨代历史和资源泄漏；资产兼容测试和 Debug/shader 检查通过。
- 实测新增成本不超过预先冻结预算；不能以降低公共分辨率或减少 baseline rays 隐藏扩展成本。

## Exit

记录明确反射阶数、能量/单位、分阶历史及失效规则，更新 rendering 架构。
性能上界、参考误差与兼容性均通过后 M6 Passed；否则保留单次模式和失败证据，不宣称完整多次 GI。


### M6 compatibility repair — Passed (2026-11-17)

报告：`F:/AiluEngine/TestArtifacts/surfel_reliability/m6/repair_single_20261117_01/report.md` / `acceptance.json`。
原ROI [192,96,320,160]、512x256、native R11G11B10及平均HDR≤1%不变；本次修复对照输入控制，生产GI算法/能量/输出格式不改。

| Gate | 新证据 | 结论 |
| --- | --- | --- |
| M5/current完整native显示链对照 | 3个独立population、AB/BA/AB、32帧/path；HDR差0%，RGBAHalf与最终color全捕获逐bit一致 | PASS，原1% |
| 输入同一性 | 64连续帧的geometry/lighting（含history/cursor/epoch）/state/query-grid/bounds/camera/normals/R32 depth copy逐byte相同；实际variant不同 | PASS，排除只比较helper或误用同variant |
| +10% reference灵敏度 | native HDR差8.815911%、gather差9.090967%，原1% energy gate为FAIL | EXPECTED_FAIL；证明能检出真实差异 |
| 新host普通two分支 | 原独立参考最高RGB误差1.227305%、184 captures全finite、lighting/gather有效 | PASS，未影响默认分支 |
| 构建/编译/runtime | 最终build-debug、matching host；52私有DXC；5个最终native/6155帧exit0/InfoQueue available1/errors0 | PASS；非GBV/replay/performance采样 |

Engine仍77b09ad802eca6786caf787663148e4d04543da13de0bb2e050b84fb2230e09f，生产Engine源码与v7 seal一致。
最终host SHA51d075dc82bc685f091630c33c7428b936b086691c2ff443fc230da7c7b69113；测试源码在source-final/manifest.json，所有run保留as-used source/binary记录。
新增Prepare/AnalyzeSurfelSingleCompatibility.py；native mode为single-compatibility-ab/ba。私有shader从frame500冻结写入、query tick40960；M5入口来自封存源码，共享helpers须逐字相同。
原1.018361681%独立population比较仍记FAIL；新的受控native gate闭合兼容性，不追认原图通过，也不承诺独立运行无噪声或R11蓝通道量化已消失。
v7原能量/3000反馈帧/动态/持久化/生命周期/资源/成本证据仍绑定各自旧host与相同Engine/shader，不冒称全部在新test mode重跑；原同输入primary integrand零差异也保持独立证据层。
首次D32/S8捕获缺失标TRANSPORT_INCOMPLETE；第二轮pragma置于kernel之前导致同variant，guard拦截为INVALID_CONTROL。两批均保留，不计Engine质量PASS。
最终使用已有R32 CopyDepth副本，并确保kernel先声明再注册variant；生产/隔离shader全部恢复且hash一致。ordinary原生图像已检查；未保存用户scene/layout，无本任务native残留，保留无关dirty work。
M6仅按原限定夹具/预算/视觉边界Passed；M4技术Partial/120Hz FAIL/scoped waiver不改，M7 NotStarted，整个计划仍active。以下v7/诊断checkpoint均为历史记录。

### M6 v7 checkpoint — history (2026-11-17)

**Partial**；报告：`F:/AiluEngine/TestArtifacts/surfel_reliability/m6/resume_20261117_01/report.md` / `acceptance.json`。

| Gate | 实测结果 | 状态 |
| --- | --- | --- |
| single/M5原固定ROI、32 control帧 | 平均HDR差1.018361681%；RGB差0.940970%/0.940970%/1.174506% | **FAIL**，原≤1%不变 |
| 封存M5/current同输入配对 | query/primary estimator三次native误差0，旧版信号非零 | 诊断PASS，不覆盖端到端FAIL |
| 颜色 / .99白 / 凹室 | 最高约1.5%；三轮凹室最差5.70493%，moving8.76487% | PASS，原≤10% |
| black / source-off / 材质 | 全图0；t90=.7503s、tail0；红→绿→红响应 | PASS |
| 3000同相机连续反馈 | engine600..3599；全finite；max drift .129732%、periodic .043356% | PASS，预冻结5% |
| 实际持久化/生命周期 | .almap save/reload、旧资产default、Prefab instantiate/refresh、mode/reload/scene/resize | PASS；1831帧；实际512x256→768x384→512x256 |
| 资源/成本 | 重复off738/on742稳定；四池off0/default72MiB；新增filtered GPU median1.711496ms≤8ms | PASS，非total GPU residency/raw p95/Release |
| build/shader/smoke/native | 完整build-debug+matching hosts、50DXC、四CPU smoke；18 native均exit0/InfoQueue available1/errors0 | PASS，非GBV/replay |

Engine SHA `77b09ad802eca6786caf787663148e4d04543da13de0bb2e050b84fb2230e09f`；v7-source及每run的binary/shader snapshots保留。
仅E1进入反馈；triangle-emitter原NEE样本作signed校正；合成时max(E1+E2,0)，不逐阶max(E2,0)。two camera/feedback支持1/1.5，single4/5。
实际.almap显式document/serializer/handler及Prefab映射补齐，正常codegen。四池288bytes/slot；同1024updates/8192primary rays、max age7测成本，人口/cadence/gather差别单列报告，不宣称反馈免费。
v6重复凹室最高11.8354% FAIL保留；v7修正signed截断偏差后重跑，不用旧通过repeat覆盖失败。
已检查raw、production Deferred与temporal曲线；凹室局部条带保留，不作全图/任意生产mesh视觉认证。
隔离shader已逐文件恢复生产，source seal mismatch0，当前及M5隔离03场景SHA仍19ae71ae...；未保存用户scene/layout。

剩余仅single/M5原端到端gate：需相同geometry/lighting history、frame timing、pool输入的匹配native HDR对照；原ROI/≤1%不变。
配对shader零差异只作诊断，不能代替整条字段/历史比较；不调物理能量拟合历史图、不挑选通过repeat。M6未Passed，M7 NotStarted，M4原Partial/120Hz FAIL及scoped waiver保留。

### M6 single/M5 failure diagnosis — 2026-11-17

只排查，生产源码/二进制未变；M6仍Partial，原1.018361681% FAIL不覆盖。
报告：`F:/AiluEngine/TestArtifacts/surfel_reliability/m6/resume_20261117_01/diagnosis_single_20261117_01/report.md`。
- 已确认独立场不一致：原eligible均值1402.72/1395.84；新同binary三次固定复测相对M5为+.553655%/-.176789%/+.024027%，全部报告；含原v7的同版本跨度1.197263%。
- 输出量化是刚好越线的直接因素：灰色ROI每组262144点，R=G且B100%等于R截为5-bit尾数；R/G差.940965%，实际RGB均值差1.018358%。不是float32求均值误差，不换成R/G验收。
- 无损实际池读出：local600两组1409/1411有效点，共同1409槽位无一位置相同；position集合只重叠253，ROI内receiver anchors43/45。slot又影响primary scramble。
- 实测responsive比例0，history中位3480/3544，并非64-sample EMA卡住。原M5/current配对shader误差0仍仅为诊断，不代替端到端gate。
- 5新native/6155帧均exit0/InfoQueue0；source seal一致，隔离shader已恢复。下一步匹配geometry/slot/history/sequence/time，并同时采RGBAHalf gather和最终R11颜色，区分字段差异与量化；原ROI/1%不变，不调能量拟合历史图。

## Resume checkpoint — 2026-11-17

状态：Partial；最终结果见v7 checkpoint，后续旧checkpoint只表示执行历史。
前置 M5 为限定范围 Passed；M4 原技术 Partial、120 Hz FAIL 与用户仅放行 M5 entry 的记录全部保留。
证据根目录：`F:/AiluEngine/TestArtifacts/surfel_reliability/m6/resume_20261117_01/`。

### Source-derived energy contract

- 现有 `SurfelLightingUpdateCS` 在 cosine hemisphere 方向命中表面后求 emission + Lambert direct-light radiance，
  再独立求该命中面的 reflected sky；主射线 miss 为零。`irradiance_sample = incoming_radiance * PI`，与 cosine PDF 相消。
- M6 的“单次”指该既有 GI estimator，而非把现有天空反射路径删去后重新定义反射次数。
  持久第一阶场 E1 保持 scene-linear irradiance；第二阶 E2 只允许在命中面查询上一帧 E1，转换为
  `clamp(diffuse_albedo, 0, 1) * E1 / PI` 的额外 outgoing radiance，再由外层 cosine estimator 积分。
  查询输入禁止是 E1+E2；显示/Deferred 消费才合成 E1+E2。直接 IBL 不新增，camera pre-exposure 不写入任一阶。
- 参考必须按上述既有 emission/direct/reflected-sky 项与显式一次 E1 传播逐项匹配，不能以笼统 max-depth 数值推断同阶。
  黑色/无源、颜色串染、凹室、高反射率均需独立参考与固定 ROI；当前尚未生成两次参考。

### Ownership / data-flow constraints confirmed

- `SurfelGIFeature` 拥有池，placement 会创建、继承、回收 lighting；不能只在 lighting update 处新增一个无人维护的槽位数组。
- 第一阶只读快照还须校验 owner/generation/transform 与槽位复用，不能仅凭 index 对齐上一帧的 pool。
- `surfel_query.hlsli` 已是世界空间 helper；仍通过全局 shader binding 读取 pool/lighting/query grid/time，
  以及 `surfel_visibility_bounds.hlsli` 的保守 certificate 和最多 16 次 exact segment fallback。
  RT consumer 必须显式绑定和声明相同依赖；缺证书不能当作无遮挡。
- M2 `_lighting_domain` 是单段 reach 的局部域；第二阶传播会越出该域。首版应保守失效二阶域，
  不把只失效第一阶视为二阶历史正确性的证明。
- 资源/模式/reload/scene 失效与 feature shutdown 必须同时覆盖快照和二阶历史；单次默认不能暗中保留额外长期分配。

### Validation so far

- `cmake --build --preset build-debug`：exit 0；当前包含用户已有 Launcher/EngineRuntime 工作；未修改该工作。
- 同 preset 显式重建 `SurfelVisibilityGpuAcceptance`、`SurfelTemporalSmoke`、`SurfelLightingChangesSmoke`、
  `SurfelSurfaceOwnersSmoke`：exit 0。隔离运行 Temporal / LightingChanges / SurfaceOwners / RhiStateMapping：均 exit 0。
- 当前 binary/shader 已复制至独立项目/runtime；原场景与旧 M5 项目未用于写入。
  `baseline_parallel/binaries.json` 绑定新 cohort；不能引用 M5 7a0026... 的 runtime/visual 结果为本 cohort 的通过证据。
- GPU baseline_confirm：exit 0、1231帧、InfoQueue available=1/errors=0；184个 capture manifests。
  原始 baseline_parallel 的异步启动退出码未保留，不作退出码证明。`baseline-costs.json` 仅为平滑 GPU timing，不是 raw p95。

### Next action

完成 `bounce_two` 原生采集和独立参考比较，然后完成其余 M6 原 gate。
原 M6 全部 acceptance criteria 保持不变；当前代码/构建不等于 GPU 图像、3000 帧稳定性或新增成本 PASS。

### Implementation and frozen budget

- 新持久 bool `_two_bounce` 默认 false；正常 codegen 只新增该属性，不手改 generated code。
- E1 保留既有 80-byte layout；E2 独立 32-byte 有限历史。额外 E1快照80 + geometry快照96 + E2历史32 + 合成池80 = 288 bytes/slot，默认容量额外72 MiB。
  单次模式不创建这四个池；模式变化重建池并失效历史。快照/更新/合成显式 RG 访问；合成池只供显示查询，placement/donor 仍使用 E1。
- 当前图内 lighting 与 gather 共用一次 M5 visibility bounds build；不跨 graph 保存 RGHandle。
  E2 查询仍使用全部 certified 支持和每次查询最多16个 exact segment fallback；未知支持丢弃，不隐式放行。
- 任一 M2 change domain/第一阶 reset 保守清空全二阶历史；槽位 identity/transform/锚点变化或无真实 E1 history 也清空该槽位 E2。
- `budget.json` 在生产实现前封存：额外 primary rays=0；每个现有 primary ray 最多16个可见性线段；额外2 dispatch；288 bytes/slot；
  同512x256/RTX5070/Debug/固定设置稳态窗口，新增平滑 GPU pass 时间中位数≤8ms。不得降低 baseline rays/分辨率或更换曝光掩盖成本。
- 完整当前 `build-final-source.log` 与 `build-hosts.log` exit0；当前45个 Surfel compute DXC 变体通过（含两次 inline/software），
  不是之前 M5 的46项完整 shader矩阵。`runtime-current` 四CPU smokes均exit0；当前版本见 current-binaries.json/current-shaders.json。
- `Test/SurfelMultibounceReference.py` 独立解析有限quad求交，严格 E1 emission + 一次额外 Lambert 传播；固定ROI [128,64,320,192]、步长16、96 receiver。
  262144 samples/receiver：E1均值RGB 0.62494150；E2 RGB 0.07201261/0.00900158/0.00900158；总量0.69695411/0.63394308/0.63394308。
  半样本→全样本变化≤0.01543%，参考收敛通过；尚未判定 native 误差。
- Native fixture `bounce` 为白地板、向下发光面、无发光红墙；可选argv[7]=single/two/two-black，argv[8]指定采样截止帧。
  长运行会捕获最后3000个连续帧；仍需检查 manifest 的实际 engine_frame 与 HDR finite/stability，不能只按请求帧数判通过。

### Checkpoint update — candidate v4 and scene persistence

- 单次 runtime 变体曾因两组 multi_compile 未提供 `_` 空选项而不存在：首轮 `bounce_single` 全零/无lighting pass无效，保留证据；现已补齐四种实际组合。
- 发光网格属于 UnifiedLights 的 triangle-emitter NEE：初版直接反馈 E1 会重复计能。现从原 NEE 样本返回 triangle-emitter radiance 并在 E2 样本中减去 PI 倍的同一项，
  不重采样光源、不增加 shadow ray。参考也明确分为 emission + 一次漫反射（既有 E1）+ 第二次漫反射（扩展），并匹配正面发光/背面遮挡。
  v1/v2错误参考与原FAIL保留，不能拿它们证明通过。
- 原凹室 floor-only 参考未处理相机被隔板遮挡：实际固定ROI看到的是隔板背面。新增解析相机最近面及朝向相机法线，ROI/spacing/曝光/10%门槛未变。
  正确参考下 v3 绿通道10.0092179%仍为FAIL，不四舍五入通过；原数据保留。
- v4仅将二次命中处E1查询主/fallback支持尺度改为2/2.5，以降低宽 camera footprint 对局部阴影的混合；camera默认查询仍4/5。
  试验前冻结 feedback-v4-contract.json。`alcove_v4`原门槛最大8.8736%，`bounce_v4`/`white_v4`均通过；不是最终binary cohort的完整验收。
- v3 非零颜色反馈已完成3231帧 native / 3000连续 captures：InfoQueue0/exit0、全HDR finite，漂移与周期分量通过预冻结5%限值。
  此结果不转移到v4；最终候选正在重跑。
- 生命周期host首次链接LNK1201：磁盘剩余约378GB；运行副本引用原PDB造成占用。所有本任务native自然结束后重试链接通过，未删除PDB或终止其他进程。
- `final_lifecycle`在651帧正常返回失败，因为无scheme路径被解释为engine域；应使用`project://Surfel/03_Shadow_Blocker.almap`。
- 检查真实场景持久化时确认：通用component reflection round-trip不足以证明.almap。SceneSurfelGIComponentDocument及EntitySerializer/SceneAssetHandler有显式映射，
  已补齐 `_two_bounce=false` 文档缺省和双向映射，并增加真实CreateAsset/SaveAsset/ReloadAsset测试；需正常codegen/build后再验收。
  旧场景原SHA仍为19ae71aee190c51f644eff5b4952af182a867764811d2ec57debe0738849ce50；不保存到该资产。
- 当前必须等待正在运行的旧cohort矩阵结束再构建文档映射改动，避免PDB占用；之后用新的source/binary seal完成最终矩阵，不进入M7。

### Current checkpoint — v6 local-query candidate

- 最终生产DLL曾封存为 `02f538f5d3688bfd8d7553fcd2e7226b66e8710aefcb593bfbd0ea76d3b95445`（final2/final3相同）；
  final3 host只增加当前图buffer尺寸采集。各运行都有自己的binary/shader seal，不将host变更冒充同一producer。
- 真实.almap保存/重载、Prefab instantiate/refresh、旧场景default single、完整1831帧生命周期都已在该版本通过；InfoQueue available=1/errors=0/exit0。
  反复mode循环registry alive-or-retired稳定为off740/on744；实际图引用的四池off=0、4096容量=1179648 bytes、8192容量=2359296 bytes。
- 默认262144容量实测四池75497472 bytes=72MiB，single-large为0。相同8192 primary rays/window下反馈阶段新增平滑GPU median4.67154ms≤8ms；
  camera gather因不同空间重建尺度成本不同，单独列出，不把whole-mode节省说成反馈免费。结果见final3-default-costs.json / final3-pool-memory.json。
- final3颜色/白色/黑控制通过，但独立凹室再次FAIL：RGB误差2.8268%/10.9719%/10.4133%。旧final2三次通过不能覆盖该失败。
  所有原数据保留；source/binary/不同placement人口与age见各timeline。
- 单独single E1凹室控制误差12.1729%/17.2122%/16.6782%，确认宽重建本身已有显著曲率/阴影混合误差。
  v6仅将two模式camera和feedback的primary/fallback尺度收至1/1.5；primary世界半径下限对齐原guide半径1.5*base cell。
  single仍4/5，ROI/spacing/曝光/10%/射线/内存/dispatch预算不变；试验前封存local-query-v6-contract.json。
- 当前正执行v6标准build-debug与匹配hosts。完成后先跑三次凹室和颜色/白色，全部通过再完成最终3000帧、default容量、生命周期、关闭发光与单因素moving遮挡。
- host已加入Mode=moving：黑隔板从红墙后x2.5在frame901移至x0.5；光源/相机/材质不变，最终几何精确对应reference_alcove_camera。
  生命周期额外采500/525/550/551帧验证实际resize尺寸；未读取后续M7文档/实现。
- HDR analyzer新增R11G11B10 exponent31检查，避免旧TAA decode将Inf/NaN误作大有限数；当前正常样本最大值约1.3，不含该编码。

### Signed composition checkpoint — v7

- v6三次凹室中两次FAIL：最大通道误差11.3521% / 11.8354%；原数据保留，缩小query本身未解决偏差。
- 二阶NEE control variate为有符号估计，原compose逐点max(E2,0)会把噪声负值删掉产生正偏差。v7改为max(E1+E2,0)，不修改参考/ROI/曝光/样本数/预算。
- v7三次独立凹室全部通过，最差通道5.70493%；白色最高1.45498%。50 DXC变体、匹配DLL四CPU smoke通过。
- 当前正在完成v7新cohort的3000连续帧、默认容量成本、black、source-off、moving、lifecycle和single/M5兼容矩阵；未标M6 Passed。
