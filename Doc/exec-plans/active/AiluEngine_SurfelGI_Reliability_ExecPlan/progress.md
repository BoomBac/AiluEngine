# Surfel GI — Progress

## Current Milestone

**M6 — Passed（2026-11-17，限定原夹具/预算/视觉scope）。** 有界two实现与原矩阵通过；single/M5兼容性对照已修复为相同输入的完整native HDR路径。
三组AB/BA/AB均为原ROI平均HDR差0%，上游RGBAHalf/最终color逐bit相同；64帧input hashes一致，实际variant不同。+10% reference以8.815911%正确触发原1%门槛FAIL（EXPECTED_FAIL）。
原独立population1.018361681% FAIL和所有中间无效控制仍保留；不以新结果追认原图或承诺独立运行可复现。生产GI/格式不改，Engine SHA仍77b09ad...。
M5限定范围Passed；M4技术Partial、120Hz FAIL和scoped waiver不改。M7 NotStarted，本轮在M6 gate停止；计划仍active。

## Progress

| Milestone | 状态 | 证据 / 下一动作 |
| --- | --- | --- |
| M0 | Passed | 局部梯度重建 + 独立显示照度响应滤波；完整证据见下 |
| M1 | Passed | owner/layout/生命周期、600 次真实 ECS 复用、Editor oracle、13 native 用例、静态/细节回归通过 |
| M2 | Passed | 545 锚点/264 独立房间历史；动态 39/54 tick 达到 90%；静态与细节原门槛通过 |
| M3 | Passed | 2026-11-11；真实三帧率、预算、原配置静态/细节、M1/M2 与 shutdown 回归通过 |
| M4 | Partial | 核心覆盖/双视图/有界 cache 通过；真实 120 Hz 几何与补充验收证据未闭合，详见最终验收表 |
| M5 | Passed | v12原门槛、完整HDR、静态/细节/M1/M2/预算/实际时间暴露通过；限定视觉/退化范围见下 |
| M6 | Passed | 原two/稳定性/生命周期/成本通过；修复后同输入完整native HDR三组0%，负控制EXPECTED_FAIL；旧未匹配人口FAIL保留 |
| M7 | NotStarted | M6已Passed；本轮停在gate，尚未进入性能/集成阶段 |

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

### M5 最终验收 — 2026-11-14

| Gate | Final v12 evidence | Result / scope |
| --- | --- | --- |
| Shader / build | 46 DXC含DDGI两分支；标准build-debug；Engine SHA 7a0026e88c996336... | PASS；匹配cohort，非GBV/Release证明 |
| M0静态/运动 | 三轮768x384、各800连续帧；同位median 0.905383、max 0.970092；motion worst 0.220464 / median RMS 0.076263；dark0 | PASS，原门槛/ROI/曝光 |
| M0同帧细节 | 六姿态12项minimum 99.7133% | PASS，原95%门槛 |
| 遮挡/颜色/退化 | 13 native；parallel/partition/groove/backface steady及揭露前120帧漏光0；color纯红；off/negative为0 | PASS；negative为EXPECTED_DEGRADATION |
| 独立参考 | corner 95.4492%, board 101.3144%, grazing min 81.3817%；512²/1024² convergence≤0.5% | PASS，原≥80%；误差/profile/边缘宽度保留 |
| 连续面/instance/submesh | 对称8pixel条带最大新增jump 0.03622% | PASS，原1% |
| 生产完整HDR双视图 | 0.529842% / 0.335382%，32帧/order/camera | PASS，原1%，不是order-only归因 |
| 冻结顺序控制 | 2048x24点记录128捕获逐bit相同；两路HDR0%；非emissive接收区GI有效 | PASS，私有冻结oracle，非生产pause API |
| M1/M2历史 | M1 13项；1687 opaque anchors / 844 independent room points保留 | PASS；独立probe与实际退出码 |
| M2动态响应 | sun 29 / sky 32 reference ticks达90%；object对重建池参考误差 3.5577%（描述值）；shader恢复完成 | PASS，原≤60tick，非实测60FPS性能 |
| M3预算/M4首次暴露 | updates≤256/rays≤1024；turn 1.9966s=96.2158%；blocker 1.9904s=96.3135% | PASS，wall time，原≥95%/2s；不覆盖M4原120Hz FAIL |
| 图像检查 | 已检查真实PNG/原始HDR/profile/接缝/颜色；corner ROI外有条带降级，计数及contact保留 | 限定检查完成；不宣称全图无伪影 |


## Decision Log

- D001 / 2026-11-08：用户要求整理执行计划、逐步修复；本轮只创建目录式计划，不继续修改实现。
- D002：跨 extraction、GI、RT proxy、调度与验证，采用 README + progress + 单阶段文件；每阶段可独立验收。
- D003：原单文件的未达成目标进入 M0，不以动态功能优先级为由绕过未通过阶段，也不追认旧 milestone Passed。
- D004：按“静态门槛 → 几何身份 → 光照失效 → 时间/预算 → 覆盖/多视图 → 重建质量 → 两次反射 → 性能集成”排序。
- D005：新增 owner 路径只依赖 Engine extraction；primitive 数组序号不当作稳定对象身份。
- D006：连续光照变化需有限响应历史；局部失效不能仅凭对象包围盒漏掉远处被遮挡/被反射影响的点。
- D007：多次反射明确列入 M6，默认单次模式保留兼容；不将功能缺失和已复现 bug 混为一类。
- D008 / M0：当前 fixed shader 三次独立池初始化的同位 RMS 为 1.5597 / 1.3752 / 1.4214。
  冻结曝光、spacing、六-cell 下限、800 帧路径与额外 HDR 细节 ROI，见本轮 frozen-rois.json。
- D009 / M0：测试局部切平面梯度重建，校正点分布变化导致的加权采样中心偏移；跨 cascade 合并矩后再拟合，保留不足/退化样本回退。
  不扩大查询/滤波范围。初版三次同位指标通过，但细节 ROI 未通过；残差门控实验也未满足完整门槛，均保留失败证据。
  当前测试基于采样中心距离/协方差的边界保护，避免在单侧邻域中过度校正；尚未验收。
- D010 / M0：边界保护、紧支撑核、二阶拟合均未同时通过。原生 GPU 诊断显示细节 ROI 的有效样本数仅约 2–4，
  原线性门槛（2–4）过早介入；当前测试更保守的 4–6 样本门槛，保持原滤波范围和核。
  32K/64K 每点参考直接追踪固定位置，确认该区域存在真实照度差异，不放宽细节标准。
  增加同帧同池旧/新 shader 对照，消除独立采样初始化噪声；不修改冻结 ROI 或 5% 阈值。
- D011 / M0：最终采用有效样本数 4–6、协方差条件数 0.01–0.15 的线性重建门控，跨 cascade 合并统计量；
  用加权方差约束代替硬 min/max，避免极小权重成员改变外推范围。未增加六-cell 范围、样本数或新 GPU 字段。
- D012 / M0：仅空间修正仍有偶发 >0.40 帧间跳变；64 帧几何过渡也未通过，已回退为原 32 帧。
  网格成员和快速查询/全量遍历 GPU 对照未发现该路径的漏查，未据猜测修改 CommonPasses 或网格流程。
  最终对显示 `_irradiance` 使用 0.25/update 响应滤波；`_sampled_irradiance` 的无偏累积和继承 donor 数据不变。
  三次最差帧对降至 0.183 / 0.187 / 0.180；该时间常数仍需 M3 转为时间语义。
- D013 / M0：最终细节夹具在同帧同池比较原常量重建/未滤波目标与新重建/滤波输出，含本轮两处修改。
  六姿态、两个冻结对比全部 ≥95%，最小 97.535%；原生 GPU 九项重建夹具及放大 1000 倍的小权重连续性夹具通过。
- D014 / M0：当前匹配基线/修复使用同一新 Debug binary pair（仅加入 CPU 签名 scope）；保留旧 1.306868 绝对门槛。
  当前匹配同位中位数改善 18.275%；相对旧 2.613736 数值降低 51.982% 只用于旧门槛闭合，不混为跨 binary 的严格 A/B。
- D015 / M1：保留 ScenePrimitive 的完整 64-bit ECS handle；Scene 使用现有弱 lifetime token 区分克隆和地址复用。
  同一 GBuffer draw 输出 R32_UINT primitive_index+1，0 为无可信身份；不借用 Editor picking，不跨像素采样身份。
- D016 / M1：SurfelSurfaceOwners 为 feature-owned CPU 映射，key 为完整 entity/submesh/component kind，slot 复用带 generation；
  geometry revision 结合现有 DrawGeometryId、mesh identity、buffer 内容版本和 skin version。无新全局 registry。
  刚体锚点/法线在 local space；owner update 在网格查询前执行，包括暂停手动放置时。删除/disable/revision 直接失效。
  非均匀缩放使用逆转置法线及 Frobenius 尺度比；镜像、退化/非有限 transform 暂显式失效重采样。
- D017 / M1：owner/primitive-owner 表采用 `SetPersistentData` 保留不可变上传版本；普通 frame upload 在跨帧静态复用时失效，
  此失败已通过 GPU 池逐字编码读回确认并修正。当前平移 27 个存量点的最大误差 3.60e-7。
  材质 ID、property/draw-state revision 也保守进入几何 revision，防止 cutout/cull 编辑后旧点留在已消失的光栅表面。
- D018 / M1：CPU identity smoke 已通过 600 次复用；Editor 平移/旋转/非均匀缩放/父层级的锚点与法线 oracle 已通过，
  删除/镜像/退化后无旧 owner 有效点。GPU 蒙皮、场景切换和 M0 静态回归仍在最终验证中，未标 Passed。
- D019 / M1：保留完整 InfoQueue 后，mesh replacement 复现两条 #527；BuildAS 仅为 GPU skin stream 声明读取，遗漏普通
  vertex/index 输入。补齐这些输入的 tracked read，原用例 1400 帧错误数 2→0。只修改 D3DContext 的 BLAS 输入状态分支。
- D020 / M1：首组静态中位数 1.325644 超过 M0 的 1.306868，保留 FAIL。静态 owner 不变时取消多余的 pool write/dispatch，
  pending owner 更新只在快照变化时执行，并跨资源/PSO 等待保留；随后两组中位数 1.291564 / 1.296679 通过原门槛。
  新 identity attachment 在 graph reset 时清空；没有本帧 GBuffer 的视图跳过 coverage/candidate，不复用旧图的身份。

- D021 / M1：最终 C++ 版本的 sealed_static 同位中位数 1.307861 仍超过 1.306868，严格保留 FAIL。
  将拟合淡入上界 6 调至 5，保留最少 4 个有效样本、条件数/外推/方差保护及原查询范围；未改变 ROI、曝光、密度、rays 或预算。
  static_fit5 三组中位数 1.238639 通过，paired_fit5 同帧同池相对 M0 已验收 shader 的细节最低 96.989% ≥95%。
- D022 / M1：最终 smoke 按真实 ECS FIFO 回收策略累计 855 次创建、600 次实际索引复用，串用 0；不假定删除后立即复用同一索引。
  最终 native 13 用例/1400 帧、InfoQueue errors=0、自然退出 0；Debug build 与所有相关 DXC 入口通过。

- D023 / M2：有限范围点光/聚光/矩形光用旧/新范围加 GI 最大射程界定接收点；不透明材质用旧/新表面 bounds 加最大射程。
  几何/变换/alpha/cull 可影响远处方向光阴影，采用全域重新估计而不清零；方向光/天空也全域重新估计。
  无安全范围、变化区域溢出采用有原因的全域 fallback。场景/采样配置/计算 shader 版本不兼容和重新启用仍全清。
  静态历史保留无偏均值；受影响点进入有界响应均值，与累计成熟度、继承种子及独立序列游标分开。

- D024 / M2：复用 lighting 64 字节布局中的 padding 为独立 sequence cursor 和 history count。静态均值继续累计；受影响点保留显示值，
  进入最多 64 rays 的响应估计，不清零成熟度/采样游标。该估计是指数加权，不再称为无偏静态均值。
- D025 / M2：ComputeShader 常量缓冲容量为 1024 字节，区域上限选 16（超出则全域 fallback）。首轮诊断 shader 保留字错误产生无效 capture，
  marker 校验拒绝这些图像；随后有效 native_encoded 11077 帧、InfoQueue 0、exit 0。方向光近零间接光的夹具不构成响应验收，改为斜入射重测。
- D026 / M2：双房间 native_encoded 中房间 B 的 264 个点在材质/局部灯/连续局部灯变更期间全部保留身份、累计样本与独立游标；
  天空初测第 22 个参考帧达到 90%，最终参考/回归仍在进行。M2 不标 Passed。

- D027 / M2：最终审查移除普通不透明材质 radiometry 对 owner generation 的连带失效；owner 与照度分类共用 surface-visibility revision。
  alpha/custom 属性、shader/keyword/cull/surface type 仍使几何失效，材质替换的 custom/alpha 情形包含 material ID 防止 revision 数值相同串用。
  异步统计增加按点平均的有效样本历史保留比例（1024 定点，避免大池 uint 求和溢出）。新增双房间各自非零点光，重验非零历史。
- D028 / M2：修正默认方向 -Y 后，4-ray 屏幕 GI 阶跃初测方向光 41 帧、天空 54 帧达到 90%；挡板外 ROI 与重建池参考误差 1.729%。
  这是 material-owner 最后修正前的分层证据；最终 binary 的对应回归仍在进行。M0 首轮和 M1 回归保留版本标识，不直接跨 binary 冒用。

- D029 / M2：增加 shader unavailable / reset pending 的 query gate，避免重新启用或失败重编译期间显示过期历史。
  验证夹具显式制造私有 shader 编译失败，再恢复；GI-only 输出带独立像素 marker，区分正确关闭 GI 与未写入的黑图。
  这是必需 shader 兼容性路径的补充，正常 ready 路径不变；最终验收使用新 binary，不跨版本泛化。

- D030 / M2：shader 编译失败用例最初错误地假定没有可用 shader。源码 `ComputeShader::Compile` 明确保留此前 Ready 状态，
  DX12 也仅在编译成功时替换 PSO/blob；失败后的非零 GI 是旧兼容程序继续执行，不应判为过期历史泄漏。
  原 analyzer 失败保留；补充短用例直接检查失败前后 fingerprint 相同且 Ready，成功新版本/恢复时仍验证必要全清。
  这修正的是额外夹具假设，未调整 90%/60 帧、600 tick、M0 静态与细节门槛。真正 kernel unavailable 的 query gate 仍保留。

- D031 / M2：sealed_static 同位中位数 1.283023 通过，但 sealed_detail run2/after 遮挡对比仅 79.230%（对照为 M0 已验收 4–6 重建），
  低于冻结 95% 门槛，严格保留 FAIL。当前测试保留 80% 的 4–6 冗余支持门控，仅混合 20% 的 4–5 早期拟合；
  不改 ROI/射线/曝光/密度/滤波范围。此项是回归中暴露的沿用重建质量问题，尚未验收，M2 不能标 Passed。

- D032 / M2：80% 4–6 + 20% 4–5 门控已通过 static_blend20：同位中位 1.290371、最差 1.335118；运动最差 0.208490。
  detail_blend20 六姿态×两种对比最低 99.480%，原阈值未变；失败的 79.230% 对照仍保留。最终新门控的动态复测正在闭合。
  shader_lifecycle 实测失败重编译的 artifact fingerprint 不变且 Ready，545 点每帧 sample count/cursor 均增加 4；成功新版本/恢复各全清一次。

- D033 / M2：最终 Engine SHA 5be42a94… 的 gather_blend20 14255 帧、938 HDR、InfoQueue 0/exit 0；
  方向光/天空分别 39/54 tick 达 90%，第 60 帧附近为 96.743%/95.589%；挡板外 ROI 相对重建池差 1.995%。
  原 M1 native/Editor oracle、分类与 600 reuse smoke、Debug、DXC、原 M0 静态/细节门槛均闭合；M2 Passed。
  受影响点的有限历史有噪声平台：固定静止段 ROI 均值 CV 为方向光 0.602%、天空 5.562%，不宣称无限收敛或性能收益。

- D034 / M3：从已有 per-scene `_DeltaTime.x` 读取墙钟快照，feature 每 graphics frame 累计一次 4096 tick/s 时间。
  首帧/缺席后恢复不补跑，dt 限 [0,0.25] 秒；半径为 `0.97^(60*dt)`，出生/退休为 32/60 秒。
  显示与响应均值分别使用 `1-0.75^(60*point_dt)`、`1-(15/16)^(60*point_dt)`，point_dt 来自该点最后实际更新时刻。
- D035 / M3：每帧保留 ceil(B/2) 个活动列表位置用于背景轮转，余量为新点/失效、高误差可见点、普通点三级有界队列。
  队列游标由 GPU 保存；不排序全池、不同步读回、不增加旧资产预算倍率。固定 N 上界 ceil(N/F) 在结果前冻结。
  容量 512/2048 的真实 eligible 数为 279/803；B=32/128/4096 的预算上限与固定列表年龄检查通过。
- D036 / M3：lighting stride 64→80 bytes，增加上次更新时间、GI 更新序号、相对变化量与序列 epoch；FrameState 20→64 uint。
  geometry 仍 96 bytes，原 frame word 改为 transition tick；无资产 schema/反射选项变更。不能与旧 binary/shader 混用。
  GPU 512 探针验证 20-bit 分块扰动、uint32 游标回绕以及同次 8-ray 更新内跨回绕的 epoch carry；不是四十亿 ray 耐久测试。
- D037 / M3：新生/全清点的年龄从首次 eligible 调度起算；history 与 budget callback 分开更新字段和 frame stamp，
  避免异步返回顺序把新统计覆盖为 0。初版 timing60_4_full 的统计缺陷保留，不用于预算验收。
- D038 / M3：static_v1 缺私有 AssetDatabase 导致材质无法加载，图像配准拒绝；补齐私有数据库后 static_v2 重测。
  sequence_probe 临时 shader 使用 HLSL 保留字 linear，marker/编码检查拒绝；先 DXC 再重跑 sequence_probe_v2 通过。
  这些是保留的无效夹具，不冒称生产回归通过或用黑图证明正确。
- D039 / M3：最终 static_v2 三次同位中位 1.271237、最差 1.279169；最差运动帧对 0.248960，暗斑 0，
  detail_v1 六姿态×两项对比最低 95.500% ≥95%。M1 native 13 用例/1400 帧通过，M2 历史 545 锚点/264 独立房间点保留。
  79,464 点/帧检查证明 sample_count 按实际 4 rays/update 递增；重新启用后最后捕获仅 148 samples，未凭时间达到 256 成熟度。
- D040 / M3：final_m2_gather 14,255 帧、InfoQueue error 0/exit 0；方向光/天空 28/35 reference tick 达到 90%，
  对应观测墙钟约 0.663/0.816 秒；挡板外 ROI 对重建池参考差 0.713%。灯/物体各 602 tick，全清次数均维持 1。
  这是 M2 既定 reference-tick 回归，不是实际 60 FPS 或跨帧率验收。
- D041 / M3：原两房间目标 30/60/120 的实际频率不符。修正 native driver 的 deadline 抖动累积，并追加 384×192、
  88 点轻量夹具后测得 30.0169/60.1034 Hz，但光照 t50 为 0.1317/0.5616 秒、t90 为 0.4649/0.6284 秒，未达 ≤20%。
  初始池/序列相位及有限历史参考仍存在混杂，不能据此断言只有噪声，也不能追认 PASS。120 组仍只有 70.3039 Hz。
  原始失败、同 rays/frame 对照及诊断关闭 Debug layer 的结果全部保留；M3 Partial，未开始 M4。

- D042 / 2026-11-09 / M3 原因排查（未改生产代码）：raw30/raw60 的 88 个点位置/法线集合完全相同，但仅 10 点槽位一致；
  对应点的起始 cursor 差 16–44 rays。主射线扰动依赖 slot，次级选灯仍用 render frame/ray_index；对照没有固定整条样本流。
  reference 实测 flags=21、history_count=64，累计 7600+ samples 并非这些样本的全历史平均；原 ROI 尾段 CV 为 7.0%/12.3%。
  GPU 逐点 time/history/display 递推与公式误差极小；仅替换辐射输入的私有确定输入对照，30.008/59.874 Hz 的
  t50=0.1989/0.2210 秒、t90=0.6325/0.6379 秒，差异在 20% 内。该诊断绕过 Monte Carlo 输入，不是真实 GI 验收。
- D043 / M3 CPU 诊断：VS CPU Usage + 匹配 Engine/native PDB 已采集/解析。约 14 ms CPU frame 超过 120 Hz 的 8.33 ms；
  兼容性检查每帧重新 hash 完整 shader artifact，存在反复 SetComputeParameters/Debug profiler 成本；每帧两次统计读回和 HDR
  capture 的 worker 还会 yield 等 Fence。Renderer::BeginScene 标准路径会重新启用 SSAO/Fog，一次 SetActive(false) 没有完成夹具隔离。
  栈覆盖 92%，系统模块未解析部分保留；inclusive 采样不相加、不作 Release 性能收益。生产代码与上一轮封存 SHA 一致，私有 shader 已恢复。

- D044 / 2026-11-09 / 修复进行中：次级选灯和天空随机种子使用绝对 sample cursor / epoch；compute artifact 身份在成功编译/加载时
  缓存，保持原 hash 与失败编译兼容路径。新的单进程配对夹具固定槽位、初态 2048 rays、参考无偏 16384 rays，隔离无关 passes，
  在原 ROI 外编码 GPU 状态核验实验输入。协议详见 m3-time-and-budget.md；证据目录 fix_20261109_01，阈值不变，旧 FAIL 不覆盖。

- D045 / 修复开销与复测：placement 公共 compute 参数改为每视图首个执行 pass 绑定一次，Dispatch 仍保存独立 snapshot。
  手动暂停放置且无 owner/grid 工作时，在最后一次池变更后的 deferred-free drain 完成后，仅执行 frame-state clear；资源重建重新置 pending。
  没有删除活动维护、GPU ownership 或 fence。paired_v1/v2/v3 保留；v3 实测 120 目标仅约 103.10 Hz，尽管 t50/t90 差异约 3.23%/5.16%，
  仍不算三帧率通过。采集改为预热末尾 32 帧加完整阶跃，避免不必要预热 capture 和逐帧累计 manifest 重写负载。
  最终 drain 优化后的 paired_v4 与新几何专项进行中；此前各版本二进制与运行证据不得混用。Debug/native targets 已重新构建。

- D046 / paired_v4：同池 88 点、初始 2048 rays、参考 flags=17/history=16392–16640；真实 29.9997/60.0007/120.0107 Hz，
  各 8/4/2 rays，t50=0.1998/0.1999/0.2165 秒（最大差 8.36%），t90=0.8329/0.8334/0.8333 秒（0.061%），通过原 ≤20% 光照门槛。
  三组各 4 rays 对照也保留，不能按等 rays/sec 解读。InfoQueue unavailable，不能冒称 DX12 0 errors。
  geometry_*_v2 的 30/60 Hz 出生/半径曲线差异 <6%，500 ms pause 被 clamp 到 0.25 秒，cut/返回全程 finite、半径/查询界最大比 <1。
  单线程全放置 120 目标仍只有约 75 Hz；继续验证正常多线程提交，M3 未 Passed。geometry_30 的首次重建池并立即私有采集 exit 3 保留，
  未作为有效曲线；新几何夹具先分配空池，再启动出生，并在 query unavailable 时不读取池。M0–M2 回归正在运行。

- D047 / 当前最终修复迭代：零 coverage threshold 时跳过必为空的候选生成；无 spawning/debug 消费者时不生成 coverage。
  两套 prefix 的 local/blocks/finalize 合并各一个 RG pass，保留全部 dispatch 与 UAV barriers；frame clear/prepare 与 flush/reset 同样合并。
  UAV→indirect 转换仍跨 RG pass 显式声明。几何专项使用独立单平面＋挡板、16-grid fixture，8/4/2 rays 与真实 30/60/120 目标，
  birth 固定批次后暂停生成，radius phase 仅禁新增点、保留生产维护/迁移/网格。offscreen 使用已有 EndFrame/fence/worker 路径，不伪造 delta。
  原全放置/多线程/offscreen 未达标数据全部保留；光照房间/ROI、M0 条件、预算与阈值未改。
- D048 / 回归进展：M1 native 13 用例/1400 帧、M2 history 2231 帧、lifecycle 651 帧、full 14255 帧均 exit 0 / InfoQueue 0。
  M2 sun/sky 35/37 ticks，挡板外 ROI 差 2.99%；失败编译保留原指纹，修改与恢复精确切换指纹。细节最低 99.69% ≥95%。
  static_v1 的同位中位 1.260933、暗斑 0、静止最大 1/255；第二轮最差运动帧对 0.664521 >0.40，记录 FAIL，正在同条件完整重跑三次。
  geometric_30 首轮无效即刻重建采集 exit 3、runner 进程结束后的 exe 短暂占用也保留；runner 仅版本改变时复制并作有界重试。

- D049 / 2026-11-10 / Resume：先补读上一轮 22:16 report，其 static_v2 与 old-secondary 对照均 FAIL；原 progress 截止 D048 未完整反映该结论。
  同一 28de Engine、ROI 外逐帧编码 camera/VP/dt；按真实 VP 投影到原世界 ROI（墙前表面 z=1.8497000456）。
  旧配准与真实 VP 数值几乎一致；原线程/VSync 配置的三次最差 RMS=0.451107 / 0.839846 / 1.098571，最差 dt=0.134111 / 0.114141 / 0.115455 秒。
  单线程+VSync off 诊断组最差 0.199918 / 0.335903 / 0.376636；两个配置同时变动，尚不作单因素归因。并发分析可能增加负载，不作最终验收数据。
- D050 / CPU：VS CPU Usage 已采集，Engine/native PDB 校验通过；栈覆盖 95%，总体叶子符号解析 45%（系统符号未下载）。
  capture 读回后逐字节统计非零/max-byte 的诊断扫描调用链约 12.9% 进程 CPU 采样；其字段无运行消费者。
  移除该扫描，保留 memcpy、Map/Unmap、footprint 校验、callback 与 session/frame/bytes 日志。不是 Release 优化收益认证。
- D051 / RG：Grid 与 QueryGrid 的 clear/count/三个 prefix/fill 分别合并为一个 Build pass；每套 6 dispatch + 6 barriers 顺序与编辑前逐项相同。
  合并所有原 read/write 声明；后续 UAV-to-SRV/indirect 转换仍由跨 pass RG 声明承担。相关 owner、池布局、shader、ray budget 均未改。
  实验性 384x16 crop 未闭合 120 Hz；首轮材质跨 shutdown 导致 exit 0xc0000005，后修正为 exit 0，最终移除该无收益测试分支，源码保留在 artifacts。
- D052 / 观测：新增 geometry-sampled 模式，仅半径观测每 1/2/4 等固定 frame_interval 取样（最终试验上限 20 Hz），所有生产帧照常执行。
  出生/大 dt/cut/return 仍逐帧读回；空池先运行维护/网格 60 帧预热 PSO，再回到原出生协议。分析检查声明 interval 与 shader/capture engine_frame，
  actual_hz 从完整 frame 跨度除以真实墙钟，不把观察频率当作渲染频率。30/60/120 目标实测半径 30.0034 / 59.9980 / 117.1282 Hz，
  birth t50/t90 最大差 11.86% / 0.33%，radius 12.52% / 3.59%；120 cadence 仍未通过。限帧器最多落后一个周期就丢相位，现改为有界两个周期，待复测。
  `control_no_vsync` 启动未进入 capture；保存 loader hard-error 栈，不将其推断为 GI 或已确认音频问题。finally 曾遇 exe/DLL 退出后短暂占用，已手工恢复最终 binary pair。

- D053 / 单因素诊断：同一当前 Engine/Editor/plugin 的原多线程+VSync 三次最差 RMS=0.540686 / 0.511250 / 0.489981；
  只关 VSync 仍为 0.402714 / 1.542379 / 0.823958；只改单线程为 0.209554 / 0.208395 / 0.239935。
  原配置最差帧 dt 约 0.11 秒，故不是 VSync 单因素。所有配置/真实 VP/逐帧 dt/连续 800 帧保留。
- D054 / 根因：static_cpu_profile 的 301 帧 CPU blocks 显示 15 次 90–102 ms 的 RenderPrepare.BuildPrimitives → JobSystem::Wait(JobGroup)，
  GPU worker 同时 WaitForMain 约 99–110 ms。源码中 frame waiter 的 WorkOnce 可偷取 capture Job，而该 Job 在 GPU map 后同步执行 CompleteReadback 的编码和文件 I/O。
  移动 CPU 编码/落盘至已有 Core::ThreadPool；数据为自持 CPU snapshot，不带 Scene 或 GPU 对象。Session 跟踪有界 in-flight futures，ready future 定期清理，
  reserve tracking storage 后才发布任务，queue/encoding 失败写 capture FAIL；注册/shutdown 单独互斥，Enqueue 不持 status mutex，防止满队列死锁。
  EngineRuntime 已先 drain GPU/JobSystem；Service Shutdown 在 session lock 外等待 encoders 后清表，background pool 仍存活。
- D055 / 修复初测：Debug build exit 0。完整逐帧 geometry_120_async_full 半径实际 120.001872 Hz、pause dt ≤0.25、所有半径/query 比 <1、cut 旧点 0、自然 exit 0。
  static_async 原配置三次同位中位 1.282545，运动最差约 0.19–0.21；原 ROI/曝光/spacing/rays/budget/相机脚本/0.40 阈值不变。初测使用带最多四周期调度债的实验 native。
- D056 / 简化最终协议：既然完整观察路径已达 120，删除 crop/sampled/额外预热与 pacing 实验，恢复本轮起始 Test 源文件（逐字 SHA 一致）。
  实验源码/所有 FAIL/协议错误组留在 artifacts；新 final native 要重建后重新跑真实 30/60/120 与回归。不得把 sampled 版本证据混为最终原驱动证明。
  旧 Engine 28de 与本轮 full build 后的仓库 BlenderLiveLink DLL 混版导致 0xc0000139；loader 堆栈/模块名保留，当前配套版本能启动。

- D057 / 2026-11-11：后台化后原驱动真实 120 Hz 已闭合。20% 门控在新 cohort 中细节 93.8938% FAIL；10% 门控细节通过但运动最差 1.562061 FAIL。
  两组全部保留。最终 12.5% 使用独立三次完整路径，静态与 12 项同精度细节全部通过；不改 ROI/阈值/密度/滤波范围/预算。
- D058：最终 paired_fit125 等 rays/sec 三帧率、geometry_*_sealed 完整逐帧驱动全部通过 ≤20%；预算/池探针在拟合前返回，compute/common 不变，
  版本适用范围显式封存。M2 的 elapsed-time 回归添加 full-60hz 实际限帧，43/43 reference ticks，不冒称恒定实时性能。
- D059：最终 build-debug、39 DXC、四个 direct smokes、M1 native、M2 history/lifecycle/dynamic、样本/epoch、正常 shutdown 和图像复核通过。
  isolated scene 因 profile 正常退出保存 debug coverage，快照保留并恢复原 SHA；私有 shader/config 恢复。M3 Passed，停止，不进入 M4。

- D060 / 2026-11-11 / M4：当前仓库已记录 M3 Passed，早期 memory 的 M3 Partial 已过时；以当前计划与最终封存为准。
- D061 / M4：RenderPipeline 的普通相机共用 `_renderers[0]`；Renderer serial record/execute 一个 view 后才开始下一 view。
  原实现 lighting 每 frame 一次，但 maintenance 的 dt=0 不能防止第二视图改变 cascade/radius/recycle。
- D062 / M4：保留 renderer-owned 单 scene 池；从 Prepared FrameViews 取得按 RuntimeId 排序的值快照，固定网格中心为相机位置包围盒中心。
  几何维护每 graphics frame 一次，radius 取各视图最细需求，调度的 visible 优先级使用视锥并集；出生预算跨 view 共用。
- D063 / M4：已有 lighting 第一个 ray 的可信 front-face hit 产生下一 frame 候选，固定 4096×32 bytes，无附加射线。
  记录 M1 owner/generation 与 local anchor/normal，再经同一 claim/commit、occupancy、pool 和 shared spawn budget。
  donor 必须同 owner/generation；不同对象亮面不能成为 seed。初版尚未证明静态回归满足。
- D064 / M4：ComputeDispatchSnapshot 内部 cbuffer 只有 1024 bytes；视图参数上限冻结为四个普通 2D views，超出时该 frame 显式禁用 Surfel 查询/更新。
  不修改通用 snapshot 大小；probe request 和 cubemap 都排除。此为声明的能力边界，未将更多视图判为通过。

- D065 / M4：v1 离屏候选没有保留屏幕容量，2048 点池饱和后转身严格圆盘覆盖从 baseline 84.84% 降到 19.58%；保留 FAIL。
  v2 增加离屏 quarter-pool 上限与压力回收；v3 修复 quota 拒绝仍耗用 frame birth token，用 CAS 只预留成功出生预算并在失败时归还。
  离屏出生每 frame 最多使用 authored spawn cap 的 1/4，不再阻塞后一 view 的屏幕候选。
- D066 / M4：共享 grid center 必须同时绑定给 deferred query，不能让查询继续用当前 `_CameraPos` 重建索引。
  双视图加入 1 m eye offset，避免同原点对向测试隐藏这个错误；query/placement 使用同一中心，未修改滤波范围。
- D067 / M4：严格 footprint coverage 和 reconstruction support 分开统计；query support 100% 不能替代圆盘覆盖 ≥95%。
  私有 probe 的前 193 行记录 24-word 池，底部保留实际 HDR。独立 pinhole/analytic box mask 不取决于 shader coverage 或亮度。
- D068 / M4：静态 tile priority 可反复选中同一已被 spacing 拒绝的像素，导致覆盖停滞。按 frame 轮换 blue-noise 坐标，保留原
  noise strength、spacing、radius、pool/spawn/ray budget。仅轮换时冷态覆盖约 96.94%，但转身约 92.08%（容量 FAIL）。
  最终把旧视野点也纳入有界离屏 cache；进入任一 prepared frustum 时 promote，离开时按 quarter-pool 与压力淘汰。
  最终连续转身 0.5002 s / 2.0007 s 的严格覆盖 95.764% / 96.484%；未放宽 95% 门槛。
- D069 / M4：新增原生 `SurfelCoverageGpuAcceptance`，前 600 帧连续 capture；Scene B 的 room/eye 整体上移 10 m，
  A/B/A2 的有效点 y 范围独立检验；cube preview 六 faces 均排除 GI。独立 blocker 模式在第一次渲染前创建遮挡片，1081 帧才 disable，
  所以被挡表面此前从未通过该相机的 depth 暴露。保留冷启动、往返、teleport、3000 帧探索与 32-frame/order 对照。
- D070 / M4 regression：旧 M2 oracle 把所有独立房间点假设为 flags=Valid（忽略 Scheduled）；ray-hit/donor 出生使部分初始点
  合法带 Inherited，原断言失败被保留。修正为与各点初始 flags 精确比较（仍仅忽略 Scheduled），不允许新 Responsive/Urgent 或历史丢失。
  1676 锚点保持，840 个独立房间点保留位置、identity、累计样本、cursor/history；native 2230 帧 / InfoQueue 0 / exit 0。

- D071 / M4 最终：候选轮换 + 全部旧视野点进入有界 cache，使当前 binary 转身 0.5 s / 2 s 严格覆盖 95.654% / 96.3745%；
  blocker 完整隐藏投影用 64×64 像素中心积分，1.985 s 覆盖 96.338%。未使用 query support 100% 代替 footprint 95%。
  首次转身前的 109 个背面点全部有 ray-hit 出生标记；不是预先看过再称离屏积累。
- D072 / M4 cadence：几何最初 120 组 shrink=116.4318、安静独立复测=110.92195 Hz，均保留 FAIL。使用 D:/VS2026 的 VS CPU Usage
  session 193 采集并校验 Engine/host PDB，报告见 geometry_cpu_current_02。采样热点为 RHI record、JobSystem wait、manifest 等，
  不是 Release 结论，也未仅凭 sampled CPU 断言主线程 wall 等待根因。绑定关闭的 hit 入口后省掉无访问的 queue/owner 图依赖并显式绑 null，
  shader/CPU pending count 同时禁用；最终 shrink=113.46038、return=103.47664 Hz，仍未解决。Profiler session 已停止。
- D073 / 版本：0996b95c... 的 M0 static/detail、M1 native、M2 dynamic、M3 配对 light/geometry 原始结果单独保留。
  最终 afb0dcb9... 在 dormant-hit guard 后完成当前 M4 coverage/order/blocker、M2 history、40 DXC、四个 smoke 和 Debug build；
  本轮未宣称所有旧组都在最后 binary 重跑。M4 因 cadence 与补充证据仍为 Partial，不开始 M5。

## Surprises & Discoveries

- M3：已有 per-scene `_DeltaTime` 来自 TimeMgr 墙钟；旧 native driver 的 `UpdateScenes(1/60)` 不等于实际 60 FPS。
  当前带 Debug layer 的 native 目标 30/60/120 组实际约 26/50/60–70 Hz，不能用配置值通过跨帧率验收。
- M3：异步 history/budget readback callback 不保证到达顺序。预算统计单独保留 `_budget_frame`，history callback 不能整体覆盖 snapshot。
  初版 `timing60_4_full` 的新预算字段为 0 是统计覆盖错误，保留但不作为预算证据；该组图像/capture 单独有效。
- M3：运行的 native executable 会占用其原始 PDB；并行重链接同一 target 曾报 LNK1201，磁盘空间充足。
  退出测试后 `build-native-03-retry.log` 重建成功。后续 native target 先退出再构建，不通过删除锁定 PDB 处理。

- M0 SurfelData 为 60 字节；M1 当前扩为 96 字节，candidate 为 72 字节、owner 为 160 字节；旧 binary/shader 不能混用。
- M1 `_object_id` 为 owner slot，配套 generation/local anchor；不再恒写 0。旧值仅属于封存的 M0 baseline。
- M0 诊断时 CalculateLightingSignature 同时包含 transform/material/light/environment 等，变化后重置整个 lighting pool。
- M2 封存版本的渐变半径、32 帧过渡仍按更新次数计算；M3 已改时间语义，但跨帧率验收尚未通过。256 样本成熟度保持真实 ray 计数。
- `Doc/exec-plans/TEMPLATE.md` 当前不存在；本目录按仓库要求显式补齐所有规定栏目。
- 独立初始化的弱遮挡对比受点布局影响，不能直接相除推断细节损失；固定 ROI 的同帧反事实对照解决此混杂。
- 原生 R11G11B10 输出在恰好可表示值附近有一个量化阶跃；差值先在 GPU 放大再读回可验证实际重建连续性。
- 现有 query debug readback 全为零，不作为候选数证据；使用 GPU 输出实际候选数。该诊断缺口留 M7。
- Editor Reparent keep-world 对旋转+非均匀缩放的现有分解会改变 local quaternion/scale，超出 Surfel scope。
  已封存实际 property snapshot；M1 oracle 使用操作后的 CPU 场景状态，不把预期作者值误当成实际 world transform。
- 独立 native fixture 在初始化后切换 graphics worker 曾丢失资源就绪条件并产生全黑 capture；必须从配置启动为单线程，
  检查 GPU 编码 marker，不能仅按退出码/transport 判 PASS。失败产物保留。
- CPU/GPU 共用 skin cache 的热切换试验曾保留旧输出；最终分别用 CPU 和新建 GPU cache 验证变形/revision。
  热切换未在 M1 修复或认证，保留 `native_single_init` / `native_final` 供后续集成调查。
- cutout 恢复 120 帧后点数 11（切换前 23），无旧 generation 复活；这是后续覆盖/预算验证基线，不声称相同密度立即恢复。

## Validation

### M0 历史验收

M0 最终证据：[报告](F:/AiluEngine/TestArtifacts/surfel_reliability/m0/20261108_01/report.md)、
[数值](F:/AiluEngine/TestArtifacts/surfel_reliability/m0/20261108_01/summary.json)、
[完整画面对照](F:/AiluEngine/TestArtifacts/surfel_reliability/m0/20261108_01/final-contact.png)。

| 层级 | 结果 |
| --- | --- |
| 源码 / 布局 | PASS；新增本地统计量，不改池布局、序列化、ownership 或 RG 资源 |
| DXC / Debug | PASS；29 个 compute 入口 + deferred pixel；`cmake --build --preset build-debug` exit 0 |
| Capture | PASS；最终 3×800 连续运动帧，全部覆盖往返及尾段；每端 32 PNG + 1 原生 HDR |
| 同位 | 1.242675 / 1.255057 / 1.353714；中位 1.255057 ≤1.306868，最差 ≤1.468584 |
| 运动 | 每次配准相邻整体 RMS 0.087339 / 0.087194 / 0.084808；最差帧对 0.187270 ≤0.40 |
| 静态 / 暗斑 | 最大相邻变化 1/255；原暗斑阈值像素全部为 0 |
| HDR / 细节 | finite；同位 HDR 中位 0.007802 →0.006523；同帧细节最低保留 97.535% |
| 图像检查 | 完整起终点及三组最差帧对已检查；挡板/直接阴影/红色间接光保留。不是用户交互主观验收 |
| 成本基线 | GPU pass 快照、301 帧 CPU profile、点数/候选数/逻辑内存/FPS 已记录；不宣称优化收益 |
| 恢复 | 隔离进程已关闭；私有诊断 shader 恢复；原场景 SHA 未变，未保存场景/用户布局 |

旧证据保留：

- [诊断](F:/AiluEngine/TestArtifacts/surfel_blocker_diagnosis_20261108/report.md)。
- [修复及限制](F:/AiluEngine/TestArtifacts/surfel_continuity_fix_20261108/report.md)：Debug/DXC/capture/image 检查完成。
- 同位 RMS 1.4686，对原比较 2.6137 改善 43.8%，**未达到 50%**；注册帧间变化改善 54.4%，最差帧对改善 86.3%。
- 原 ROI 尖锐暗斑阈值像素数 0，其他场景、动态灯光、多视图、性能和 SR 仍未专项通过。

每次执行补充：源码/二进制 SHA、唯一 artifacts 路径、测试配置、命令与退出码、数值门槛、PASS/FAIL/BLOCKED、视觉范围及恢复结果。
原始图像和日志留在 artifacts，不粘贴到此文件。

### M1 最终验收

完整证据：[报告](F:/AiluEngine/TestArtifacts/surfel_reliability/m1/20261108_01/report.md)、
[静态数值](F:/AiluEngine/TestArtifacts/surfel_reliability/m1/20261108_01/static_fit5/metrics.json)、
[同帧细节](F:/AiluEngine/TestArtifacts/surfel_reliability/m1/20261108_01/paired_fit5/result.json)。

| 层级 | 结果 |
| --- | --- |
| CPU / 布局 | PASS；96/72/160 字节；600 次实际 ECS reuse（855 creates）、重排/实例/submesh/revision/scene lifetime |
| DXC / Debug | PASS；30 compute kernels + GBuffer VS/PS alpha/deform + deferred PS；build-debug 与两个新增 test targets exit 0 |
| Editor GPU oracle | PASS；平移/旋转/非均匀缩放/父层级，最大锚点误差 3.193041e-7、法线误差 1.051845e-7；删除/退化/镜像旧贡献 0 |
| Native GPU | PASS；CPU/GPU 蒙皮、disable/re-enable、mesh replacement、Scene B/A2、cutout；13 用例/1400 帧，自然退出 0 |
| DX12 | PASS；上述 native 在 Finalize 前保存的 InfoQueue error 数 0；RhiStateMappingSmoke 通过，不代表 GBV/RenderDoc 验收 |
| 静态 capture | PASS；三次独立初始化、各 800 连续运动帧、端点各 32 PNG + HDR，无缺帧且覆盖全路径 |
| 同位 / 运动 | RMS 1.354226 / 1.238639 / 1.228315，中位 ≤1.306868、最差 ≤1.468584；运动中位 0.087410 ≤0.16，最差帧对 0.220200 ≤0.40 |
| 静态 / HDR / 细节 | 静态相邻最大 1/255，暗斑 0，HDR finite；六姿态×两个细节对照最低 96.989% ≥95% |
| 图像检查 | 完整静态起终点/最差帧对、暂停放置后挡板移动的 debug disks 已检查；用户主观交互验收未代替 |
| 恢复 / 版本 | 原场景 SHA 未变、诊断 shader 恢复为生产版本、私有进程关闭；binary/source SHA 见 report 与 sealed-source manifest |

最终 C++ binary 的几何验证与 fit5 静态验证分开记录；fit5 仅改变重建拟合权重，不改变 owner/pool/layout。
早期全黑 capture、未保存 InfoQueue 的结果、失败静态组与 oracle 假设失败均保留，不覆盖或追认 PASS。

### M2 最终验收

完整证据：[报告](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/report.md)、
[汇总](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/summary.json)、
[静态画面](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/static_blend20/final-contact.png)、
[动态 GI](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/gather_blend20/contact.png)。

| 层级 | 结果 |
| --- | --- |
| CPU / Shader / Build | 分类及 600 次真实 ECS reuse PASS；31 compute + GBuffer VS/PS + 最终 deferred PS PASS；build-debug 和显式 test targets exit 0 |
| 局部历史 | PASS；普通不透明材质改变后 545 个锚点全部保持；264 个独立受光房间点保留完整样本历史和连续 cursor |
| 连续变化 | PASS；灯与物体各 602 tick，capture 各跨度 600；全清次数不随逐帧变更增长；几何采用有原因的全域重新估计 |
| 阶跃响应 | PASS；默认 4 rays、预算覆盖全池、60 Hz 固定模拟步，方向光 39 tick / 天空 54 tick 达到高样本变化量 90% |
| 挡板外影响 | PASS；固定 ROI 对重建池参考相对差 1.995%，未靠停止更新得到稳定 |
| Lifecycle | PASS；重新启用、新 compute artifact、恢复各按需全清；失败重编译保留兼容 artifact，545 点仍逐帧新增 4 rays |
| Native / DX12 | gather_blend20 14255 帧；sealed_history 2231 帧；shader_lifecycle 651 帧；均 InfoQueue error 0 / exit 0；不是 GBV/RenderDoc |
| M1 regression | native 13 用例/1400 帧、Editor 几何 oracle 全部 PASS；最大锚点误差 3.193041e-7 |
| M0 regression | 三次同位 1.232433 / 1.335118 / 1.290371，中位 ≤1.306868、最差 ≤1.468584；运动最差 0.208490 ≤0.40；静态 1/255、暗斑 0 |
| 细节 | FAIL 的 79.230% 保留；最终 80% 4–6 + 20% 4–5 门控重新验证，最低 99.480% ≥95%，ROI/曝光/密度/rays/范围不变 |
| 恢复 | 原场景 SHA 未变；私有诊断 shader 恢复、任务进程关闭、版本和失败记录封存；未保存测试 scene/layout |

动态响应以固定 1/60 模拟步、全覆盖预算为条件，不是墙钟 60 FPS 性能认证。有限历史后的天空 ROI 均值 CV 5.562% 如实保留。
CPU/HLSL lighting stride 仍为 64 bytes；两个原 padding 改为 history count/sequence cursor；FrameState 14→20 个 uint。
`accepted-source` 为最终代码；早期 `sealed-source` / `final-source` 不覆盖，所有 capture group 按自己 binary/shader 解释。

### M3 最终验收（2026-11-11）

完整证据：[报告](F:/AiluEngine/TestArtifacts/surfel_reliability/m3/resume_20261110_01/report.md)、
[汇总](F:/AiluEngine/TestArtifacts/surfel_reliability/m3/resume_20261110_01/summary.json)。

| Gate | Final evidence / threshold | Result |
| --- | --- | --- |
| Debug / shader / smoke | build-fit125-debug.log exit 0; 39 DXC entries; 4 direct smoke exit 0 | PASS |
| Geometry true cadence | Original full-consecutive driver; birth/shrink 30/60/120; 120 Hz shrink 120.005482 Hz | PASS |
| Geometry t50/t90 | birth spread 12.4855% / 0.0577%; shrink 4.6008% / 2.9686%; each ≤20% | PASS |
| Lighting true cadence | 29.99663 / 59.99866 / 120.01872 Hz; equal rays/sec 8/4/2; 4/4/4 controls retained | PASS |
| Lighting t50/t90 | 0.2336/0.2499/0.2579 s and 0.5337/0.5333/0.5246 s; spreads 10.4024%/1.7347% ≤20% | PASS |
| Static endpoints | 1.322924 / 1.300973 / 1.302685; median 1.302685 ≤1.306868; max ≤1.468584 | PASS |
| Continuous motion | 3×800 frames; all gaps 0; worst pairs 0.185961 / 0.254627 / 0.277891 ≤0.40; median RMS ≤0.16 | PASS |
| Static / detail | adjacent max 1/255, dark pixels 0, HDR finite; 12 equal-precision paired detail checks min 97.57945% ≥95% | PASS |
| Budget / fairness | capacities 512/2048, eligible 279/803, budgets 32/128/4096; 12 cap and fixed-list age checks | PASS |
| Samples / epoch | 219942 point-frame checks, re-enable max 148 < maturity 256; 512 GPU boundary probes | PASS |
| M1 regression | 13 native cases / 1395 frames, InfoQueue errors 0, exit 0; 600 ECS reuse smoke | PASS |
| M2 local history | 545 anchors unchanged; 264 independent points retained, 2231 frames, InfoQueue 0 / exit 0 | PASS |
| M2 dynamic | sun / sky 43 / 43 ticks ≤60; outside-blocker ROI difference 1.79399%; 14238 frames, InfoQueue 0 / exit 0 | PASS |
| Shader lifecycle | compatible artifact survives failed compile, success / restore fingerprint transitions; 651 frames, InfoQueue 0 / exit 0 | PASS |
| Pause / cut | dt ≤0.25 s, finite radius within query bound, cut old points 0; original consecutive GPU observations | PASS |
| Shutdown / CPU diagnosis | normal exit 0 mid capture; 301 frames, wait max 0.9439 ms vs 101.8171 ms before, >50ms waits 0 vs 15 | PASS |
| Image review | endpoint, worst-motion and dynamic contacts inspected; bounded artifact review | PASS |

最终 binary/source SHA 与 per-group shader 见封存 manifest；lighting stride 80 bytes，M2 旧 64-byte artifact 不混用。
预算成本为 Debug/capture 负载记录；快速帧率夹具 InfoQueue unavailable，不能写成 errors=0。其他 native 组明确记录 InfoQueue。
本轮未重复完整 M1 Editor transform oracle；未做 GBV/RenderDoc/PIX、Release 性能或用户主观交互认证。
旧 cadence/static/probe/loader FAIL、20% detail FAIL、10% static FAIL 均原样保留。R/G 同精度 detail 用于验收，B10 legacy 仅诊断。

### M4 本轮结果（Partial，2026-11-11）

完整 [report](F:/AiluEngine/TestArtifacts/surfel_reliability/m4/20261111_01/report.md) /
[summary](F:/AiluEngine/TestArtifacts/surfel_reliability/m4/20261111_01/summary.json)。逐组 binary/shader/manifest 均保留；旧 FAIL 不覆盖。

| Gate | Evidence / scope | Result |
| --- | --- | --- |
| 编译 / DXC / CPU | build-debug、40 DXC、四个 direct smoke exit 0；96/80/72/32 bytes | PASS |
| 新暴露 / 恢复 | 当前 binary 转身 2 s >=96%；恢复 HDR GI 首响应 0.0499 s；独立 analytic mask + 有效点 footprint | PASS，限定夹具 |
| 第一次挡板揭露 | 1.985 s 严格覆盖 96.338%；4 s finite-history HDR reference 的相对 RMS 约 2.183%，不冒充高 SPP 真值 | PASS / 误差单独报告 |
| 双视图 / 光照 cap | 32 HDR frames/order/camera，eye offset 1 m；差异 0.3959% / 0.5382%；<=256 updates、1024 primary rays、sequence 1/frame | PASS，正常亮度 ROI |
| Scene/camera/probe | A/B/A2 y 界 [-3,3]/[7,13]/[-3,3]；camera recreate、preview 开关、六 cube faces 不参与 GI | PASS，native pipeline 范围 |
| 探索 / cache | 4200 frames 含 3000 探索；活动 <=2048、离屏 <=512、有限值；core payload 固定 1,730,092 bytes（不含 owner/RT proxy/native alignment） | 活动 PASS；物理内存独立证据待补 |
| 当前 native / DX12 | coverage 4201、order 841、blocker 1321、M2 history 2231 frames incl terminal step，InfoQueue available/error 0、exit 0 | PASS；不是 GBV/replay |
| M0 先前 binary | 同位中位 0.774031 <=1.306868，运动最差 0.199204 <=0.40，细节最低 96.54478% >=95%，3×800 连续帧 | PASS，0996b95c... 范围 |
| M1/M2 先前 binary | M1 13 native cases；M2 1676 anchors / 840 independent points，动态 37/38 ticks 达90%，14255 frames、InfoQueue 0 | PASS，0996b95c... 范围；挡板参考误差5.0605%如实保留 |
| 当前 M2 history | 1670 anchors，独立房间非零历史/flags/cursor 保留；private failed/revised/restored shader 各按 protocol | PASS，afb0dcb9... 范围 |
| M3 lighting 先前 binary | 224 same slots、初始2048 samples；实际30.00371/59.99665/119.99064 Hz，t50/t90 spread12.45%/4.2282% | PASS，配对矩阵范围 |
| M3 geometry | 曲线/pause/cut 数值正确；最终120组 shrink113.46038 Hz、return103.47664 Hz | FAIL，不能认证真实120Hz回归 |
| GUI / dark control | 实际 GameView/SceneView 开关未实测；低亮度绝对控制阈值未冻结/采集 | Pending |
| 恢复 | 私有 production shaders 恢复；isolated scene SHA19ae71ae... 未变；任务进程/VS193已关闭；用户 scene/layout 未保存 | PASS，范围见manifest |

- D074 / 2026-11-12 / 用户放行：原话“放行，可以进行m5”。允许 M5 进入，M4 保持 Partial，进入门槛 WAIVED_BY_USER。保留所有原 FAIL / Pending / binary 范围；不把豁免写成 PASS，不默认豁免 M5 自身验收。

- D075 / M5 基线：双层 opaque plane z2.95/3、emitter z0，先照亮前层，再从 z2.97 观察后层。原 gather 遮挡区 / 控制区均值与 P99 均约91.5805%，原 FAIL 保留。首次 multithread config 导致 control=0 的运行是无效夹具结果，不算黑区 PASS。
- D076 / M5 原型（已封存并撤出工作区）：每像素每次 gather 最多选8个最强兼容支持，primary + fallback 总 segment checks<=16；donor 每 candidate 最多4个，同 owner/generation/plane/history 与可见性同时满足才继承。候选总上限仍为 screen tiles+4096，donor frame 上界不是4×实际出生数。未验证支持不进入归一化。
- D077 / M5 原型（已封存并撤出工作区）：现有 graphics Material path 没有 AS binding；在 feature 内新增 compute gather，deferred 只读取当前 graph 的 RGBA16F 照度/valid texture。AS build 在 claim 前记录、每 graphics frame 至多一次；声明 TLAS/BLAS reads。RT 不可用时使用不继承的 claim，不绑定未就绪 AS。legacy 非 graph 路径保留环境/DDGI fallback。
- D078 / M5 核心限定结果：matrix_* 均 native InfoQueue available/errors0、exit0。parallel/partition/groove steady 与揭露前120帧均为0；corner/board 的 frozen reference quartile contrast ratio约100.249%/100.656%。CPU独立 emitter quadrature 为每receiver 1,048,576 samples，512²→1024²收敛检查；不是引擎 PathTracer 自证。主布局96/80/72/32不变。
- D079 / M5 follow-up：彩色 gap 的白色前层出现红色源贡献。`GIIsDirectLightOccluded` 把 finite light shadow Tmax 缩短2%，可能略过紧贴 emitter 的遮挡；正在私有 shader 配对验证，尚未据此宣称源码修复。PathTracer 有相似代码，保持为独立 follow-up，不拿它作为本夹具真值。
- D080 / 夹具范围：首次 split-submesh 只给一个 material，实际只渲染半面；保留原错误夹具及其70.7% reference RMS，不当作 query 接缝回归。已改为显式两个 materials，待重跑。negative scale 按 M1 原策略 invalid owner / GI unavailable，记录 EXPECTED_DEGRADATION，不冒充完整负缩放 GI 质量 PASS。


- D081 / 源端修复：独立 gap-color 对照确认 finite shadow Tmax 的2%缩短会略过 emitter 前遮挡；修复为从 offset origin 到实际 sampled emitter 的方向/距离并采用绝对/相对 epsilon。白色前层红贡献从1.386降至1.11697（与绿色1.11697一致），后层红3.125、green/blue0；该实验仅隔离 source helper，不代表当前旧 gather 已消除穿墙混合。Surfel/DDGI 均使用此 helper；DDGI 仅编译验证，PathTracer 相似代码未修改。
- D082 / 采集口径更正：`order_current` 与 `order_nofit` 全图读回原始 irradiance，1.6255%/46.6050% 与1.8285%/55.7226%不能直接作为 M4 完整 HDR 1% gate。关闭拟合仅排除“拟合是唯一原因”，没有证明根因。`prototype_hdr_order`/`retained_hdr_order` 最后两份 manifest 缺失，是 transport-incomplete，仅诊断，不删帧冒充完整采样。
- D083 / 原型实际回归：Coverage host 增加 `order-images`（不读取版本相关 stats）与最终捕获后的30帧排空，采样窗口/32帧/原 ROI/曝光不变。`prototype_hdr_complete` 每camera/order32帧完整、native871含排空与终止步、InfoQueue available/errors0/exit0；完整 HDR 相对 RMS2.852039%/5.096542%，原1%门槛 FAIL。全图 top8 截断在 submesh 每帧丢弃约75,478,930个兼容支持，原始照度异常值及截断的因果关系仍需受控验证；不得用提高门槛掩盖。
- D084 / 范围恢复：`rejected-prototype/manifest.json` 封存全部 compute/gather/donor 原型、资产、Engine/测试二进制。SurfelGI.h/cpp、CommonPasses.cpp、deferred、placement 从 `before/` 精确恢复（保留 M4 及原有 dirty work），四个本轮新增 shader/asset 撤出。architecture 只记录当前保留的 source helper；新 native test 以-1标记当前不存在的 visibility counters。
- D085 / 补充边界：修正后的 `final_submesh` native1201/InfoQueue0/exit0，独立冻结 seam 条带门槛通过：instance最大0.00612%、submesh最大0.02918% <=1%；negative scale 为 EXPECTED_DEGRADATION。M3 `paired_current` 222同slots、实际30/60/120Hz，t50/t90 spread5.57224%/1.33594%通过限定oracle，InfoQueue unavailable。geometry_30/60的最初两份probe为零header，保留原失败，不当作 FrameIndex未绑定或完整几何PASS。


- D086 / 最终保留版本对照：retained_hdr_complete与baseline_hdr_complete均使用同一order-images host、32完整HDR帧/order/camera、原ROI/曝光与后置排空；各871步、InfoQueue available/errors0/exit0。保留source修复版本0.730177%/1.038401%，旧helper基线0.776376%/1.243048%。第二视图均超过原1%门槛，不能认证最终全回归通过，也不能把全部波动归因于endpoint修复或改写旧M4封存PASS。原型2.852039%/5.096542%仍FAIL。
- D087 / 最终验证：默认build-debug与相关excluded hosts成功；恢复header后显式更新时间戳并完整重编译，防止copy2旧mtime让MSBuild错误复用原型对象。当前40 DXC（含DDGI两backend）通过；Temporal/LightingChanges/SurfaceOwners/RhiStateMapping四个direct smoke exit0。当前binary SHA及before差分见M5 manifest；未宣称GBV/Release/物理内存或完整Editor认证。


- D088 / 2026-11-12 / M5 diagnosis-only：AB658–720与BA778–840相隔120 local frames且GI持续积累，order与time混淆；818背墙anchors的slot/position/radius逐帧完全一致，但SPP中位36→92（成熟阈值256），最大照度11.7068→5.0199。同池CPU replay逐帧匹配native raw ROI误差median1.0363%/max1.1029%；native/CPU top8早晚差46.4352%/46.4423%，全支持12.4514%；冻结照度只变成熟度50.1883%，冻结成熟度只变照度15.7805%，两者固定0%。支持有效数约334–400被截为7.8–8.0，证实低SPP + maturity参与top8选点/权重是主要复现机制；各百分比非可相加责任，也不是完整HDR1% gate，且未单独隔离rank switching。
- D089 / 完整HDR时间控制：原型在未交换顺序的AB窗口内部first16/last16差异3.01327%/2.71517%，BA内部1.55949%/1.08398%；稳定性FAIL真实存在，但不能直接称为order-only bug。actual601–840 cadence为原型43.8227Hz、保留49.7130Hz、旧helper52.7280Hz，目标60不是实际60；这是Debug双视图capture记录，不作生产性能结论。诊断报告与脚本：F:/AiluEngine/TestArtifacts/surfel_reliability/m5/diagnosis_20261112_01/report.md。未改Engine/shader/test实现、未构建或启动新GPU运行，M5仍Partial。


- D090 / 2026-11-12 / 用户要求“修复这个问题”：本轮恢复compute/donor基础接线，删除gather top8截断与receiver相对权重的sample maturity。新增graph-local GPU indexed-position bounds完整二叉层级；完整negative traversal可证明segment无遮挡，leaf相交/64-node预算耗尽均unknown，继续受primary+fallback总16 RT checks限制，未证实贡献不入重建。宽支持矩/核/半径不变，donor仍4/candidate。预算预冻结于 F:/AiluEngine/TestArtifacts/surfel_reliability/m5/repair_20261112_01/budget.json。44 DXC与首轮build-debug通过；native/HDR/遮挡与统一回归执行中，尚未认证修复或M5 Passed。


- D091 / 2026-11-13 / repair宽支持v1：完整HDR差0.606184%/0.466964%通过原1%阈值（初版binary）；随后最终2D-dispatch binary原生12夹具全部exit0/InfoQueue0，parallel/partition/groove遮挡均0，但独立参考corner/board对比度保持73.42996%/28.51782%，低于80%，FAIL保留。基于当前GPU bounds的宽支持重建不能直接作为最终修复。
- D092 / repair guidance v2：保留宽支持及16 RT cap，新增16个仅按几何排序且逐一确认可见的guide，缓存其visibility以避免重复RT；component-wise median只引导Gaussian range权重（sigma=max(reference_max*0.2,0.001)），不截断其余已验证贡献，不按SPP重新排序。参数先冻结于budget-guidance-v2.json，44 DXC通过；guided_corner/board最末manifest缺失，属于transport-incomplete，不能判细节门槛。Visibility native host补末次采样后的30帧排空，原569–600/601–720/1169–1200采样窗口不变；正在重跑。
- D093 / 环境构建范围：build-native-final包含四个native host成功；完整build-final-debug因当前既有RenderGraphTextureWindow的Renderer预览接口缺失与SetSnapshot调用不一致失败，未修改该UI工作。修复binary固定为596983869aa40d97...，sealed-bin/manifest.json冻结后续cohort，避免其他构建覆盖。M5仍未整体验收。

### M5 历史原型/撤回记录（2026-11-12；不代表当前v12）

完整 [report](F:/AiluEngine/TestArtifacts/surfel_reliability/m5/20261112_01/report.md)，二进制/源码适用范围见各组 `binaries.json`、`shaders/` 和最终 manifest。原型结果不转移至恢复后的当前实现。

| Gate | Evidence / scope | Result |
| --- | --- | --- |
| 初始漏光 | baseline_parallel_sync mean/P99均91.5805%；control有效 | FAIL / 保留基线 |
| 原型核心遮挡 | parallel/partition/groove steady与揭露前120帧均0；InfoQueue0/exit0 | PASS，原型限定 |
| 原型细节 | corner/board参考对比度保持100.249%/100.656%；独立1024² area quadrature | PASS，原型限定 |
| 原型边界 | backface0；grazing对比度98.0463%；instance/submesh seam <=0.02918%；color红源纯度 | PASS，限定夹具；镜像仅退化 |
| 原型 M0 | 显式768×384，3×800连续；median endpoint0.831027、motion worst0.212622、detail最低98.29196% | PASS，早期原型binary；错误640×384运行INVALID |
| 原型 M1/M2 | M1 13 native cases/1396含终止；M2 history1673 anchors、828独立points保留；dynamic首90阈值sun36/sky46 ticks | PASS，限定旧binary；sky尾5均值88.0396%非持续90%认证 |
| 原型 M3 | paired 222同slot、t50/t90 spread5.57224%/1.33594%；InfoQueue unavailable | PASS，配对oracle；geometry零header保留 |
| 原型 M4暴露/预算 | cold96.6919%，recovery0.5s95.5811%；blocker约2s96.6553%；updates<=256、primary rays<=1024 | PASS，限定夹具；age19不能直接套固定列表16 |
| 原型完整HDR双视图 | prototype_hdr_complete 32帧/order/camera；2.852039% / 5.096542% >1% | FAIL，原型不保留 |
| 原型成本 | final_submesh 512×256：filtered Debug gather median2.75737ms、claim0.47153ms；见filtered-costs.json | 成本记录；无Release/120Hz性能认证 |
| 当前编译/最小测试 | build-debug + excluded hosts、40 DXC含DDGI两backend、四个direct smoke exit0 | PASS，限定当前源码/binary |
| 当前完整HDR双视图 | retained 0.730177%/1.038401%；旧helper基线0.776376%/1.243048%；各32完整帧/order | camera2均FAIL；非完整全回归认证 |
| 当前保留改动 | source shadow endpoint + native fixture/排空 | 不等于 M5遮挡重建PASS |

## Blockers

M6兼容性gate已通过新的同输入完整native对照闭合；原1.018361681%未匹配人口FAIL保留，不再将它解释为已证实的single能量回归。
M5规定验收项已闭合；有限预算下的条带退化、unsupported布局/负缩放限制保留，不能扩大为全图视觉认证。
M4仍无法通过原真实120Hz几何回归；Editor UI/低亮度绝对HDR/独立physical-fence内存补充证据仍未闭合，原FAIL和user waiver全部保留。

## Next Step

本轮在M6已完成gate停止；M7 NotStarted。后续按README/progress和对应M7文件恢复，不转移M6的native正确性为性能/集成通过。
M4原120Hz与缺失证据、有限预算视觉退化及所有旧FAIL保留。

## Outcomes

M0–M3封存Passed；M4 Partial（进入M5门槛WAIVED_BY_USER）；M5 v12按原门槛Passed，带已记录的有限预算视觉退化/支持范围。M6 Passed（原two/预算与修复后的同输入native compatibility gate，保留旧FAIL和视觉范围），M7 NotStarted，整个计划仍在active。

## Repair checkpoint — 2026-11-13

- D094：GPU conservative bounds certificate + 全兼容支持重建消除 top8 重建截断；宽支持v1完整HDR为0.606184%/0.466964%，但corner73.42996%/board28.51782%对比度FAIL。随后guidance v2完整HDR第二视图1.0205% FAIL；v3 board80.222%仅为边界试验，均不追认最终验收。
- D095：v4使用8个几何guide的median及3%范围核，最终封存pre-PCH DLL `7b4c80f4dcbdd2309c06aab419fe44e5e63e2bcf3232091629d59e9f9a73551a`：完整HDR0.909279843%/0.593360846%；corner100.134338%/board83.236486%/grazing103.655866%。这些局部PASS不替代M0。
- D096：v4 M2 sky step60tick内未达90%，tail86.1851% FAIL。v5引导置信度使用min(actualSPP,active_history_count)，避免响应性history已截为64却继续相信累积SPP；sun34/sky53tick，tail100.2475%/91.2672%，object参考误差0.312688%，native14255/InfoQueue0/exit0。`dynamic_history_confidence`保存原始证据。
- D097：D093完整Editor构建失败已定位为旧Engine PCH（2026-11-06）与当前RenderGraph接口不一致。只将F盘build tree中单个cmake_pch.pch移入artifact备份后，标准build-debug完整通过（`build-refresh-pch.log`）；重建四个GPU hosts与CPU smoke成功（`build-matching-hosts.log`）。未改动另一任务的UI源码。旧7b4c队列保存在`pre-pch-bin`，新匹配DLL SHA `7a0026e88c996336815e292da8cf30c0070e341dad4767a02b79e2eca9f96367`，二者证据不混用。
- D098：新PCH匹配Editor的v5原M0三轮FAIL：同位1.846478/2.442255/1.760318，中位1.846478>1.306868；运动worst1.565393/2.003507/1.833390>0.40。原ROI/768x384/800连续帧不变。`detail_matched`同帧同池12项最小保持12.1848%，FAIL。capture运输完整，不能以旧局部夹具PASS覆盖。
- D099：隔离关闭guide range权重而保留完整visibility，`static_unguided`同位1.062661/0.684565/0.713089，中位0.713089；运动worst0.299079/0.211634/0.201414，原M0数值门槛PASS。确认硬guide引入失稳；不能把该控制当作细节已修复。v6仅在隔离项目改为所有certified近邻的连续C1参考，未知guide仍至多8并共享16精确查询上限；预算与新半径先写入`budget-guidance-v6.json`，待原M0/细节/局部遮挡验收。
- 补充边界：`blocker_current`末次manifest缺失为TRANSPORT_INCOMPLETE。修正host增加30排空帧后`blocker_complete`完整；1111帧实际0.7316s覆盖95.8984%，1199帧2.7946s96.2402%，末1320帧实际5.7057s96.5332%。旧分析标签4s不可当作实测4s；首次暴露指标须按实际时间选择。Debug512x256 gather中位6.07–8.67ms仅属该测量范围，不是Release/120Hz认证，bounds build未单独计时。

- D100：连续引导试验保留全部失败：v6有效支持8..16门控使board仅29.1680%，M0配对细节最小93.9144% FAIL；v7去掉该门控，board98.6889%通过，但引导带宽跟随surfel radius收缩，同位中位2.284215、运动worst0.442286仍FAIL。不是只修一次跳变即可验收。
- D101：v8引导带宽固定为1.5*base_cell_size，位于原重建范围内，不随camera refinement收缩；连续C1参考累积所有certified支持，未知guide最多8，共享原16ray cap。隔离三轮同位1.357795/1.040221/1.055837，中位1.055837≤1.306868且最大≤1.468584；motion RMS0.101261/0.097067/0.100914，worst0.256351/0.199892/0.205200，M0数值PASS。board control80.1545%/blocked98.8614%，独立参考PASS。paired M0细节及其余必需回归仍在执行，v8尚未进入工作区。
- 新匹配队列CPU直跑：SurfelTemporalSmoke、SurfelLightingChangesSmoke、SurfelSurfaceOwnersSmoke、RhiStateMappingSmoke全部exit0。现有44 DXC shader变体尚未包含v8；不能提前移用旧shader编译结果。

- D102：v8最终配对弱遮蔽细节FAIL（最小46.0987%），不能以运动/board PASS结束。v9用certified宽支持梯度重建与固定带宽局部参考的相对残差控制范围核：smoothstep(5%,15%,residual)乘active-history confidence，宽支持在同一第一遍查询中累积，第二遍前清空矩；无额外ray预算。`detail_continuous_v9`三轮12项最小96.9536% PASS。`continuous_v9_board`独立参考control84.6355%、blocked118.4094%，blocked相对RMS4.44776%，仅表示该夹具门槛；最终M0/全矩阵/完整HDR/动态尚未完成。

- D103：v9三轮完整M0同位中位0.813465、motion worst0.334612 PASS；同帧细节96.9536% PASS；移入源码后44 DXC与完整build-debug PASS，新旧匹配DLL同为7a0026...。最终`repaired_*`13 native均exit0/InfoQueue0；parallel/partition/groove/backface漏光0、颜色隔离、off/negative降级、instance/submesh条带原1%门槛通过。corner98.5545%/board120.6968%独立参考通过，但grazing79.2340%/79.2469% FAIL（门槛80%）；`hdr_repaired`两路1.0975483%/1.1076465%>1% FAIL。不能标M5 Passed；原失败目录不覆盖。
- D104：v10隔离试验将3%细节重建所需实际active history提高为1024..4096，并将局部残差介入改为3%..10%以保留grazing的弱曲率；几何/可见性/query bounds/固定ROI/全部验收阈值不变。前者避免低SPP场在相隔120帧的完整HDR窗口内逐步锐化；后者须重新验证M0弱遮蔽细节，不能预判成功。当前工作区仍v9，v10预算先封存于artifact。

- D105：v9私有冻结顺序oracle完整：`frozen_order_repaired`128份capture的2048×24 point records逐bit相同（仅header GPU frame变化；word15专门记录cascade），包含query读取的位置/法线/半径/flags/cascade/SPP/history/照度；AB与BA两路完整HDR均0%。这证实该控制下无提交顺序差异；不覆盖生产持续更新窗口的1% FAIL。初次decoder误将下方完整HDR当nibble数据而报encoding错，改用原coverage pool的top193协议解码后验证，原捕获未变。

- D106：v10提高history后完整HDR通过（第二路0.368202%），但M0配对最小75.4078% FAIL、grazing79.6568%仍FAIL。保持原门槛，没有通过更换曝光/ROI/参考处理。
- D107：私有GPU诊断`fit_diagnostic_grazing`在冻结grazing ROI测得宽拟合conditioning约0.248、fit weight=1、局部残差中位2.783%；因此不是低拟合权重导致。`fit_diagnostic_m0`参考经常缺失，不能将未形成的局部参考用作细节证据；诊断图只含条件数/拟合权重/残差，不算真实图像验收。
- D108：v11改为固定世界guide带宽1.5base + 连续effective-count8..16 + actual-active-history1024..4096置信度，删除v9残差门控及额外宽矩计算。恢复原非inherited支持的连续maturity权重；仅不做硬top-k/SPP rank，并非禁止原平滑权重。预算先封存`budget-guidance-v11.json`。`detail_continuous_v11`12项最小98.8725% PASS；board blocked95.5074%、grazing control81.7849%/blocked95.2076%独立参考PASS。静态/完整HDR/动态与统一最终矩阵尚待完成，工作区仍v9。

- D109：v11三轮M0同位0.902321/0.983525/0.820629，中位0.902321；motion RMS0.077116/0.075567/0.074589、worst0.195045/0.191456/0.162408，原门槛PASS，dark0。精确候选移入源码，46 DXC和完整build-debug/匹配hosts全部PASS；DLL及四个hosts的SHA与既有7a0026队列一致。最终source seal保存于`final-source`（旧v9另存`pre-v11-source`），最终矩阵前缀`final11_*`，后接`repaired_m1`/`final_m2_history`/`coverage_repaired`/`blocker_repaired`/`dynamic_repaired`，均不覆盖旧失败。

- D110 / 2026-11-14：v11最终矩阵13 native均exit0/InfoQueue0；corner82.3992%、board96.7402%、grazing最低80.8218%，原1% instance/submesh条带通过。但生产完整HDR camera1为1.1528802% FAIL、camera2为0.6796591% PASS。私有冻结顺序仍两路0%；M5仍Partial。
- D111：v11匹配队列M1 13项通过（1395帧）；M2 history 1681 opaque anchors / 828 independent room points通过（2231帧）；coverage4231帧按wall time在1.9900s为96.3257%，primary cap256updates/1024rays且每graphics frame一sequence；blocker1351帧在1.9929s为96.1670%，末reference实测6.6697s。均保留独立binary/shader snapshots。已知v11 HDR FAIL后停止昂贵dynamic_repaired，标NOT_RUN而非Engine失败，不创建该运行目录。
- D112：`v11-frozen-field-history.json`证明失败frontwall959点SPP中位64、四个接收位置几何兼容mean active history60.4..61.3；重新引入逐点maturity在未成熟场内仍导致相对权重漂移。v12只在宽几何场实际history512..1024后逐步恢复原非inherited质量权重；此前用纯几何权重，guide仍为v11足够history/有效支持规则。history scalar不贡献照度、不证明visibility，ray预算/ROI/门槛全部不变，预算先封存`budget-guidance-v12.json`。
- D113：v12隔离完整HDR0.8491605%/0.3563798% PASS；原M0六姿态12项配对最小99.7133% PASS。三轮静态/运动正在复核；工作区仍v11，v12未提前标最终验收。下一队列若复核通过使用final12前缀，旧FAIL不覆盖。
- 图像/曲线：已导出v11独立参考profile PNG/SVG/JSON，记录原ROI、每8pixel采样、error curve和匹配reference 10%-90% crossing/width；缺失crossing不伪造宽度。实际corner图在冻结ROI之外可见有界查询/范围重建的条带退化，保留contact，不声称全图无伪影或任意生产mesh视觉认证。最终版本须再次检查并明确验收范围。

- D114：v12三轮同位0.970092/0.806579/0.905383，中位0.905383；motion RMS0.073315/0.076263/0.078034、worst0.186782/0.181684/0.220464，dark0，原门槛全部PASS。v12精确候选已移入源码并封存final-source（v11另存pre-v12-source）；46 DXC PASS，标准build-debug PASS且Engine SHA仍为7a0026...，统一final12矩阵与fresh回归已启动。

- D115 / 2026-11-14：v12最终13 native原始遮挡矩阵通过；corner 95.4492%, board 101.3144%, grazing min 81.3817%；instance/submesh新增条带max 0.03622%。生产完整HDR0.529842%/0.335382%，冻结point inputs2048x24、128 captures逐bit一致且两路0%。camera1非emissive、无direct/env的有效GI信号排除关闭GI假阳性。
- D116：最终M1 13项、M2 1687 anchors / 844独立room points通过；sun29/sky32 reference ticks达90%，尾段98.3892%/94.3746%，object参考描述误差3.5577%；完整14255帧shader恢复、InfoQueue0/exit0。M3预算256/1024且同reported frame一sequence；turn1.9966s覆盖96.2158%、blocker1.9904s覆盖96.3135%，reference末帧实测8.9399s，未冒称4s。全部新cohort版本及实际帧数见final12-acceptance.json。
- D117：启动器重复覆盖相同exe遇到mapped-file锁，submesh进程尚未创建；保留final12_submesh_launch_incomplete，只在哈希不同才复制，并只续跑缺失3例。接缝首次分析transport未就绪、plot脚本未生成的基础设施错误均保留，最终完整数据复算通过；不作为Engine质量FAIL或假PASS。
- D118：源码/依赖/Editor as-run snapshots与当前checkout核对一致，生产shader无私有probe；46 DXC、标准Debug、同7a0026...cohort四CPU smokes通过。原图及profile/10%-90%宽度已检查，ROI外可见条带降级并保留计数；不认证全图无伪影、全材质、独立backend运行或120Hz性能。两隔离项目production shader已恢复，未保存用户scene/layout。M5标Passed的范围仅为原冻结gate及合同允许且已检查的有界退化；M4技术Partial不改，M6未启动。

- D119 / 2026-11-17：M6默认false、E1/geometry快照、独立32-byte E2、只显示合成；先冻结288bytes/slot、2dispatch、0extra primary、query≤16segment、default72MiB、filtered GPU新增≤8ms。实际.almap/Prefab路径补齐，正常codegen。
- D120：mesh-emitter原NEE样本作signed重叠校正；v6凹室重复FAIL后，v7仅在总和后截断，三轮凹室通过。旧失败/错误参考/无效single变体均保留。
- D121：v7最终18 native均exit0/InfoQueue0；Debug、50DXC、四CPU smoke、3000同姿态反馈、动态/资源/成本通过。single/M5平均HDR1.018361681%仍FAIL；同输入query/primary estimator诊断0不覆盖。M6 Partial，M7未读未实施；生产shader恢复和hash核对完成。

- D123 / 2026-11-17：修复验收输入控制，新增隔离shader准备/恢复与分析脚本；native读取完整pool/history/grid/bounds/camera及原生gather/color/normals/R32 depth copy。生产GI/格式未改，旧单次独立人口1.018361681% FAIL保留。
- D124：D32/S8 capture缺失及pragma-before-kernel导致same-variant两批无效控制均保留；最终3组input-matched AB/BA/AB原生HDR0%，实际variant不同，+10% reference以8.815911% EXPECTED_FAIL证明灵敏度。普通two max1.227305%，Debug/52DXC/5个最终native exit0且InfoQueue0；Engine/生产源码与v7相同。M6按原scope Passed，M7未开始。
