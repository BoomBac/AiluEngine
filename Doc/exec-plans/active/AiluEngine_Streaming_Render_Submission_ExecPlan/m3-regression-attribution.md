# M3 follow-up — Remaining regression attribution

## Purpose / Scope

2026-12-07用户要求继续归因本次回归。P2只诊断，不迁入新的优化；回答缓存生产收益差异及两个Pass的剩余耗时来源。

## Non-goals / Architecture Constraints

保留生产快照缓存、逐draw owner、draw数量、GPU/fence语义。轻量封包和合批暂缓。
临时cache bypass调用完整CaptureBindingSnapshot，不跳过版本/owner检查。临时三个cpp按原字节hash封存/应用/恢复，独立F目录封存诊断DLL。

## Baseline / Target Outcome

P1真实六轮：PickBuffer-0.695ms，DynamicMotion-0.35875ms，后者未达5%门槛。
同一诊断DLL用cache off/on/on/off/off/on交错，保持原4K冻结场景，180warmup+300完成帧，保留全部数据及环境门禁。
输出实际命中/冷失效/冲突/版本失效/不可缓存计数，draw录制分段、DynamicMotion外部查找/variant成本及材质版本捕获成本。
区分当前gross成本、cache开关净差和实际M1新增路径，不把未测旧阶段的当前总量当作历史净增量。

## Relevant Files

Engine/Src/Render/CommandBuffer.cpp、Features/CommonPasses.cpp、Material.cpp；源与binary证据均在
F:/AiluEngine/TestArtifacts/GeometryRegressionAttribution_20261207_01。

## Milestones / Current Milestone

P2：诊断源码/调用链、临时计数与分段、受控采样、恢复与结论。不进入M4。

## Progress

- [x] 读取P1及早期阶段证据，封存当前三个生产cpp和dirty diff。
- [x] 确认真正旧M1为0737b9e2上的dirty构建，baseline source/tracked.patch可核对，不能用c1d7e972替代旧M1源码。
- [x] 构建并封存诊断DLL，按hash恢复三个生产cpp；默认build-debug恢复构建通过。
- [x] 同DLL cache off/on/on/off/off/on六轮通过；按300完成帧复算。
- [x] 按0737b9e2及dirty patch复原隔离M1源码，30份source hash一致；旧新采用相同插桩边界，再做六轮匹配诊断。
- [x] 匹配诊断六进程1800完成帧通过；场景、draw、材质绑定及变体有效输入一致，两侧私有PDB配对验证通过。
- [x] 对材质剩余和未改函数所在阶段完成匹配VS采样与精确PDB栈审计，保留未闭环机制。

## Decision Log / Surprises & Discoveries

DynamicMotion每对象还有FindPass和MotionVector variant构造；variant复制std::set并计算hash。
完整旧函数复核确认M1已包含CurrentBufferDataVersion捕获与112-byte binding条目；新增行是persistent-upload标志汇总。
早先将diff上下文误读为新增getter的假设撤回；getter/复制/初始化只作为当前gross成本，不算历史新增。
诊断计时/计数在各CommandBuffer owner内累计，只在销毁时落CSV，避免逐draw日志或全局锁。

## Validation

诊断build/原源码恢复build、场景与完成帧/draw计数、缓存事件完整性、环境拒收、phase调用计数、原始CSV与分位数复算分别记录。
所有时间包含插桩扰动，嵌套项不相加；正式P1 A/B结果保持有效且不与诊断时间混池。

### 同DLL缓存开关

完整有效队列为`capture-manifest-02.json`与`captures-02/`，初始队列因门禁误将PickBuffer额外2个几何draw排除而拒收，保留原证据。
DynamicMotion命中7992/8000、PickBuffer7994/8004；每帧只有8/10次冷捕获，collision/revision/uncacheable均0。
几何阶段平均减少0.874/0.883ms，append/commit平均增加0.131/0.120ms。生产缓存没有因256槽容量或失效退化而丢掉原型收益。
这一诊断未复现“DynamicMotion几何段收益只有PickBuffer一半”；不能把P1两侧不同总Pass差值直接当作几何段收益。

### 真正M1源码与当前缓存版的匹配诊断

`matched-capture-manifest.json`为PASS_DIAGNOSTIC，顺序M1/current/current/M1/M1/current，每进程180warmup+300完成帧。
M1是原0737b9e2+冻结dirty补丁的源码复原，使用本机当前工具链及只读第三方源；不是原封存binary逐字节重放。
仅将M1的Application编译期资源源根规范为原主树根，以匹配原基线shader/plugin发现路径；共同场景和配置来自原冻结夹具。
两侧均Debug、/Ob0 /Od、Profiler与断言ON、D3D debug layer OFF；当前诊断保留P1缓存。
额外核对vcxproj：均v145、EnableFastChecks、stdcpp20、MultiThreadedDebugDLL；M1 FSR=0/current=1是固有版本功能差异，所有六轮无FSR profiler pass，不能表述为所有宏完全一致。
原生运行与环境门禁全部通过，全部完成帧scene_draw_count=8064、4003实体、SceneView=768x384、PSO miss/skip=0。
DynamicMotion每帧4000个Scene draw，12000个binding、8000个data version、1344000 binding bytes；关键词0、布局元素16000、deform0、variant hash sum0，两侧一致。
PickBuffer还含2个非Scene几何draw：12004个binding、1344672 bytes、8000个data version，两侧一致；不是draw数量或输入变重。

下表使用三进程各300完成帧的均值再平均，单位ms，属于插桩gross时间差。六个不重叠阶段加outside余项可加和，嵌套细项不可再次相加。

| 阶段增量 current−M1 | DynamicMotion | PickBuffer |
| --- | ---: | ---: |
| pool获取/typed构造/未提交RAII | +0.367724 | +0.248025 |
| VB+IB几何绑定 | +0.539330 | +0.520274 |
| draw字段设置 | +0.005763 | +0.000305 |
| PushMaterialState全部 | +0.510165 | +0.823381 |
| 追加/缓存commit/owner release | +0.208175 | +0.247251 |
| 上述阶段之外 | +0.882999 | +0.176880 |
| 总Pass | **+2.514157** | **+2.016117** |

总Pass P50分别21.8438→24.4434ms、7.7173→9.69335ms；六轮重复区间分离，超过原5%门槛。
材质IsReady嵌套平均增量仅+0.110707/+0.103228ms；buffer version捕获+0.008721/−0.000040ms未明确变化；binding分配+0.056774/+0.027722ms。
因此不能把剩余2ms回归归为原子ready检查、版本getter或binding尺寸增加。112-byte条目和72-byte版本旧新一致。
DynamicMotion额外outside增量中，FindPass约+0.331374ms、variant约+0.365062ms；两函数主体未改、输入形状相同，当前只证明所在阶段耗时增加。
尚未证明该部分是指令布局、数据局部性或其他机制，不能从源码未改推断其耗时不变，也不能反向把全部差值归为某个新安全检查。

`matched-analysis.json`保存所有重复值、means/P50/min/max、计数和完整可加和校验；两侧ready DLL及精确PDB与symbol验证记录单独封存。

### VS补充定位

首轮驱动误用`--profile-capture 900`超过Profiler缓存上限，M1在初始化前拒绝参数，未开始VS采样；保留`vs-capture-manifest-rejected-01.json`及`vs-captures/`。
重采使用`--submission-profile-capture 180 900`，仍为同一对带局部诊断的封存程序与精确PDB，VS CPU Usage各30秒，100Hz；在新的双侧ready后完成。

最终有效完整队列为`vs-captures-02/`及`vs-capture-manifest.json`，两侧正常退出0、900完成样本、场景/draw/输入/环境门禁与插件恢复通过，两个并行聊天已收到RELEASE。
无新增构建；离线解析复用已构建的DiagSessionProfiler。旧/新CPU样本6142/6190，按timestamp+TID匹配栈6028/6161，覆盖98.14%/99.53%，lost_events均0、实际采样间隔10ms。
Engine_d.dll与Editor.exe均为精确GUID/DBI age的SymPdb3，无mismatch，实际加载PDB字节与封存副本一致。

- CommandDraw构造的inclusive样本35→54，当前可见新增shared_ptr<GPUBuffer>及_Ptr_base默认初始化；支持构造路径变重，不等于已测出各成员净毫秒数。
- 当前geometry native owner vector上下文78个inclusive样本，71个含Debug iterator bookkeeping、28个含critical-section例程；旧源无该路径且0样本。新增owner保留有真实CPU成本，不能为优化而省略GPU lifetime owner。
- FindPass旧/新76/81个inclusive样本，iterator27/33、heap21/15；variant417/402，heap198/195、iterator68/64。堆和Debug迭代器成本在旧版已存在，不是本次新增的全部回归。
- 材质CaptureDrawState417/374个inclusive样本，其ready子调用3/31；PushMaterialState的refresh子调用0/9。能确认路径差异，尚不足以解释完整材质差值。
- Profiler Start/End上下文65/143个inclusive样本，额外调度/marker会影响Debug诊断；不据此分配精确因果份额。

以上分类存在嵌套，CPU采样不含精确CSwitch/ReadyThread等待证据，两个版本帧率也不同；不能相加或用原始采样数比值当per-frame耗时增量。
`RESULT.md`与`final-verification.json`给出PASS_BOUNDED_DIAGNOSIS，机制归因仍PARTIAL：材质未细分余项+0.333963/+0.692471ms，以及DynamicMotion未改查找/variant的增量机制尚未隔离。
录制并发负对照或含ReadyThread/CSwitch的trace可验证Debug共享锁影响，这只是后续实验方向，不是已确认根因；本轮不再叠加生产优化。

## Known Follow-ups / Outcomes / Resume Protocol

阶段诊断及匹配VS栈审计已验证，完整机制归因仍PARTIAL，见上节未闭环项。主树source-manifest.json为RESTORED且默认恢复构建通过；隔离M1工作区保留诊断源码用于复现。
先检查专属source-manifest.json状态；任何后续恢复必须先校验当前文件仍等于本任务诊断hash，不覆盖其他修改。
M3仍PARTIAL，M4未开始。
