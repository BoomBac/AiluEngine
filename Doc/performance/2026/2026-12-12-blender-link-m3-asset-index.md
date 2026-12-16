# Blender Link M3：持久化证明、批次恢复成本与按填充率接入

## 问题与背景

Live Link 的 Texture、Material 和 Mesh 经正常 AssetEditor 保存。资产正文可以变化，顶层索引却只记录 GUID、规范 URI、类型。原实现每次 SaveCandidate 都备份和重写全库。M0 已在真实导入确认这项成本；不能用省掉正文、源文件、Residency 或场景更新来优化。

测试输入为 The Shed 的固定双对象副本，保留原图、World 和 AUTO 2048。基线是 `F:/AiluEngine/TestArtifacts/blp3/b/scene_0/summary.json` 的同进程 cold/warm 两轮。后续 replay 使用其逐字节相同的 `export/packets.bin` 和9个原始依赖路径；不是整景性能结论，OS 文件缓存未受控。

## 根因与分析过程

Catalog 注册、durable 正文、durable 索引、Registry publication 是四种事实。Create-only 行可能被不相关的 whole-index 保存带进索引，自己的正文却还不存在，不能仅凭 Catalog/索引命中或 IsDirty=false 省写。另一个风险是先写索引再 CommitCandidate：发布失败必须恢复磁盘，内存持久化证明也不能提前安装。

对于新资产，合批可减少索引重复处理，但完整多文件恢复引入路径校验、备份、SHA-256、journal 和清理。最初32项批次的索引写入128→4次，完整 API wall 却增加44.5%。因此先分解新增成本，再决定接入，而不是以 DB 计数代替吞吐验收。

诊断依次发现：额外逐文件 FlushFileBuffers 超出现有 Save 合同；逐次 CryptAcquireContext 成本；同一文件重复完整 hash；随后是每文件 GetVolumePathName/GetDriveType/GetVolumeName 查询资格的固定开销。所有调优保留了首次完整 hash、文件身份稳定检查、恢复证据和真实保存流程。

## 实现机制与性能原理

### 1. 有证据的索引省写

AssetEditor 按挂载域保存轻量 persisted-index proof：GUID/URI/type、正文 fingerprint、DB 路径和 fingerprint。Windows fingerprint 为 volume、file ID、size、write time；不是内容安全哈希。load 和新保存正文都核对 Header format/GUID/type，读取前后身份必须稳定。Create-only 行不自动获得证明。

SaveCandidate 只在 durable 身份可信且索引字段相同时省略 DB Remember/serialize/replace；正文、sidecar、依赖、Residency、saved revision、publication 和通知照常。proof 在文件事务和发布成功后安装；外部常规变更、删除、mount/reset 或失败恢复使其保守失效。缓存维护分配失败只丢证明，不把已完成保存误报失败。

收益是省去 K 次无变索引更新原有 O(KN) whole-index 工作，不是跳过内容保存。对新建 N 个独立资产，每 B 项合批将累计索引处理约 N²/2 降为 N²/(2B)，仍不是整体 O(N)。

### 2. 共享单项流程的 bounded batch

`CreateAndSaveBatch` 复用 PrepareCreate/PrepareSave/PersistPreparedSave/PublishPreparedSave/AcknowledgePreparedSave。只接受顶层 Texture2D、Material 和无子资产 procedural Mesh，依赖须已在批次外 durable+published。默认32项/64MiB prepared bytes，硬限128项/256MiB；cap 包含正文、sidecar、源和索引，不是 decoded 纹理总内存上限。

全部文件和 pending index 完成后，按请求顺序提交 owner，最后一次通知真实成功组。发布失败保留成功前缀，恢复后缀并按需要重写 prefix index；不伪造跨 owner Registry rollback。恢复/cleanup 不完整会阻止后续持久化，直到显式受控恢复。没有跨 Tick 开放事务，也没有 Registry 全量副本。

DB 旁的私有 journal 记录受限 owned 路径、old/new full SHA-256、size、存在性和角色。最终 marker 前，新进程恢复旧文件和索引；marker 后验证并清理。同 owner 的 incomplete 记住真实成功前缀。未知字节或必要备份缺失时拒绝索引加载，保留证据。对已有可信索引更新，journal 的 DB 行只读，不重新引入 DB 备份/序列化/写入。

进程中断恢复与断电耐久性不同。写入保留原 atomic helper 的 stream flush/close、完成的 CopyFile 和原子替换，不额外逐文件 FlushFileBuffers；最终 marker 前没有成功返回/组通知，进程死亡后旧 Registry 不再存在，因而不必每项 publication 都写一份 journal。初始清单前备份准备、atomic helper 内部 pending 窗口仍可能留下 orphan，不通配清理。

### 3. 局部 hash proof，而非省略验证

每次 batch/recovery 有自己的非拷贝 RAII CryptoProvider，每份 hash 对象仍独立创建/销毁。每调用最多4096条 proof，首次完整读取 SHA-256；后续每次仍检查路径/属性、打开实际文件并读取前后 stamp，仅 volume/file ID/size/write time 均不变才复用 digest。新 recovery 的 cache 为空，未知内容仍必须拒绝。

仅本地固定 NTFS/ReFS 可以复用，目录资格按绝对父目录+volume serial 缓存，文件系统资格再绑定真实 volume GUID/serial。网络/FAT/未知文件系统、无效 file ID、校验/分配失败都回退完整 hash。它降低同一同步事务重复读取和 OS 查询，不能检测保留全部 metadata 的恶意内容伪造，不能跨批次假定文件不变。

### 4. immutable source ownership 与低填充策略

插件不再在资产事务外 overwrite 共享源。资产层以短 ASCII 前缀、SHA-256 前128bit locator、size、原扩展创建不可变文件；验证仍用完整 SHA-256，已存在时还需逐字节一致。内容变化创建新路径，旧引用保持原字节。Texture 文档记录实际 source URI；procedural Mesh 仍使用正常 `.almesh`。

自然 material/World 组仅2–5项；真实样本每轮3组9项，按32容量只有9.4%填充，不能把128/32 CPU收益套在它上面。最终策略是低填充默认 `CreateAndSave(const AssetCreateRequest&)`：共享上述源准备/原子无覆盖 copy，再进入原 SaveCandidate。后续失败允许留下完整但未引用的 immutable 源，不覆盖/删除共享源；正文/index/publication 仍按原单项事务，不能宣传 full batch 的组中断恢复保证。组调用首个失败即停止，缓存只记录真实成功前缀，FullSync 失败要求 resync。

只有达到32项或显式 `AILU_BLENDER_ASSET_BATCH=force` 才走 full journal。32是已验证的满组策略，不是推测出的性能交叉点；当前自然组未达到。force 仅在独立负向正确性 cohort 使用，Engine counter 必须证明实际走 full batch，不能混入默认性能结果。没有为提高填充率重排协议或跨 Tick 攒资源。

## 效果与验证

### 独立 CPU 与失败恢复

`AssetPersistedIndexSmoke` 50 checks、既有 `AssetPersistenceSmoke` 118 checks、dependency43/registry259/BlenderPersistence smoke 均通过。新资产正文359B、DB183B/备份20B；同 durable 更新仍写正文359B、推进版本，DB写入/备份为0且 bytes/mtime 不变。

batch07directory 的982项覆盖128/32、每项身份/依赖/事件、trusted updates、真实文件/索引拒绝替换、真正第三项 publication stale、真实成功前缀、incomplete 阻止继续、cleanup failure、受控 pre/post-index 强杀和启动拒绝坏恢复。另在同一次调用内修改 sidecar 等长字节并推进 mtime，证实旧 proof 失效、全 hash 重读、未知字节 fail-closed；恢复 expected bytes 后能幂等恢复旧状态。CPU Material payload loader 本来禁止 graphics type，测试核对实际 JSON/header/catalog/metadata 与 native MeshArtifact，不伪称 GPU payload reload。

四个 fresh-root 交错 trial 为 single0/batch0/batch1/single1，各128个 Mesh、一个先前 durable Material、相同 numeric-only observer；完整 API wall 包含 journal/保存/发布/清理，排除输入构造和事后 oracle。

| Debug CPU fixture | 单项中位数 / 范围(s) | 32项批次中位数 / 范围(s) | 解释 |
| --- | --- | --- | --- |
| batch02 | 1.057025 / 1.055446–1.058604 | 1.526894 / 1.516794–1.536994 | 回归44.5%，不能以计数判胜 |
| batch04 | 1.090515 / 1.081349–1.099680 | 1.052072 / 1.043895–1.060248 | 移除额外目标 hard flush |
| batch05provider | 1.163891 / 1.096438–1.231344 | .933542 / .895292–.971791 | provider 局部复用 |
| batch07directory | 1.067303 / 1.063499–1.071106 | .877880 / .865535–.890224 | 目录资格 memo 后约17.7%下降 |
| batch09single（最终） | 1.105984 / 1.105766–1.106202 | .931747 / .927916–.935578 | 最终生产代码约15.8%下降，1002检查通过 |

这些是各轮同二进制 single/batch 对照；跨轮环境/缓存不受控，不把各轮差额当作严格单因素收益。索引工作量为128→4次、8384→324 entries、1,393,731→53,860写字节、1,372,465→32,594备份字节；正文106,532B、Mesh sidecar149,888B一致。batch07首批 hash hits536/miss268、读375,468B/复用729,670B；目录资格260 hits/8 misses，qualification8.754ms。

### 真实 Live Link 与视觉边界

before cold/warm SaveCandidate105.701/119.408ms，DB13/13次；原材质源复制另约15ms，World复制未独立计时。早期 a2 的小组 batch172.796/177.189ms，加普通保存38.284/37.206ms；a3 即使局部proof优化后仍135.103/136.395ms，加普通保存36.620/35.699ms。此结果促成默认小组 fallback，不能宣称这些真实运行加速。a3 DB7/2只是工作量下降，不能替代 wall gate。

a2 的所有11个 Material/Texture 文档语义及源字节、22个 TextureArtifact descriptor/subresource/pixel section 签名与 before 精确一致。实际保存后 fresh Editor 重开，geometry/binding identity通过。原 Still01 camera 看不到两个对象，纯黑 GBuffer/天空一致不是材质视觉验收：早期47项比较报告保留，追加覆盖审计明确 FAIL。

后加独立由 wire geometry/bounds 计算的螺丝/木板近景，实际 coverage 在导入及重开均通过；木板 GBuffer逐字节一致。screw a3/reopen03共同内部239,585px，少量像素帧间最大差.227451，严格stationarity仍FAIL（P99为0也不能替代阈值）；原帧、warmup、实际pose、严格失败报告全部保留。当前正在检查变化位置，不为了过验收放宽阈值。

最终 `build-final-small-group.log` 整合 Debug 通过。新 single fixture 首轮误认为 source-backed Mesh 会生成 `.almesh` 而 FAIL429；实际 handler 对已有外部 source 保留其 URI，仅无 source/almesh source 产生 native sidecar。修正 oracle、只重编测试后 `batch09single/report.json` PASS1002。它证明 single source identity/复用/变内容/失败 orphan/过期 revision；不把 CPU 测试当作 Texture GPU reload。

最终默认策略的两次独立同流运行 a4/a5 均完成两轮实际 End 并正确清理。`ab-default-work.json`39检查、`asset-parity-a4.json`14检查及22个Texture payload签名通过；`reopen04`实际身份/几何/绑定通过。独立force的`negative02`19项通过，覆盖断连无End不prune、无Begin拒绝delta、两图索引拒绝替换、World第二正文写失败零发布及逐例完整重同步恢复。negative01业务全过但正常observer退出ack竞态导致总FAIL，测试Wait修复后重跑，不改原失败。

| 同流默认策略 | before cold / warm | after a4/a5中位 cold / warm |
| --- | ---: | ---: |
| DB次数 | 13 / 13 | 13 / 2 |
| DB entries | 104 / 189 | 104 / 31 |
| DB写字节 | 25,785 / 48,057 | 25,785 / 7,878 |
| SaveCandidate ms | 105.701 / 119.408 | 88.718 / 89.362 |
| 新source等非candidate开销 ms | 原材质copy约15，World独立时间缺失 | 66.438 / 55.287 |
| after保存+源总scope ms | 不可直接按原SaveCandidate对比 | 155.156 / 144.648 |
| Apply ms | 1068.150 / 1068.390 | 1121.877 / 1083.254 |
| Apply减LoadExternal ms | 141.435 / 144.724 | 167.235 / 155.989 |

after总scope用`asset.save_candidate + asset.single_source.save - asset.single_source.candidate`，避免把嵌套candidate相加。虽然单独SaveCandidate及warm索引有收益，源验证带来可见固定成本，不能据此称总保存改善。原before只有一次进程、World copy缺失，且OS负载/缓存未控制，**整体保存/latency收益INCONCLUSIVE**；没有把unavailable填0。新源安全性是保留的约束，不通过删hash或重新overwrite获得速度。

最终四份独立coverage通过，但`visible-stability-a4-reopen04.json`26项中4项FAIL：screw after GBuffer最大9/255（before A/A0）、wood GBuffer before A/A4/255，wood Final2/255超过before1/255。原帧、三连续实际frame、pose、warmup及失败结果保留。a3孤立点诊断未发现最坏点共面重叠；实际target/position一ULP差及CameraController每frame weighted Lerp支持微漂假说，尚未建立GPU逐frame因果。没有修改Camera/Renderer、放宽阈值或挑golden；这项视觉gate未通过。

最终汇总为`F:/AiluEngine/TestArtifacts/blp3/m3-final-validation.json`，M3 **IMPLEMENTED / NOT ACCEPTED**。原始The Shed、固定副本、raw packets SHA重新核对不变；全部最终owned进程/配置已清理恢复，不进入M4。

## 工程权衡与可迁移经验

### 2026-12-13：不要为即将销毁的 proof cache 支付资格查询成本

复查 a4/a5 的 source-safe single 路径发现，每项保存分别创建局部 hash proof cache。冷导入时，Prepare 验证外部源并记录 proof，
Copy 完整读取新 target 后也记录 proof，随后该 cache 在进入 SaveCandidate 前销毁。第二个条目没有后续消费者，仍触发路径/目录/卷资格检查。
每轮9张图对应18次目录资格 miss，资格检查累计13.794–15.977ms；hash_file包含该时间，不能重复求和。

`IdentifyFile` 新增默认启用的 `remember_result`，普通 single 最终 target 验证关闭这一次结果入缓存；batch 后续 journal 仍需再次验证目标，保持默认。
完整文件读取、SHA256、打开句柄的前后 stamp、外部源 fingerprint、既存同 hash 文件的逐字节比较均保留。没有跨 single、Full Sync 或工程保存 hash proof。
这是减少一次无用 proof 的管理开销，不能省略首次读取数据的成本。warm 路径在 Prepare 已缓存 target，最终验证仍可命中原 proof，预期计数不变。

本次整合 Debug 构建和现有 AssetBatchPersistenceSmoke 的1002项检查通过，包括源变更、冲突、失败、重试及batch恢复。
第一轮真实原流 cold 资格 miss18→9，完整hash读取14,902,192B及9hits/18miss不变；warm miss18次及27hits不变。
这没有消除各项独立创建provider及重复目录资格的成本，不能把历史资格耗时全部视为可节省时间。
续跑证据根为 `F:/AiluEngine/TestArtifacts/blp3-resume-20261213/`。

这类问题的识别方法是画出 proof/cache 的产生、最后读取和销毁位置：若最后一次写入之后没有查询，保留验证本身、跳过无消费者的缓存维护即可。
资格判定和 proof 有效期服务于重复使用；不应在没有重复使用时引入跨操作的缓存或更宽松的信任范围。

### 2026-12-13：小组共享校验设施，保留逐项保存事务

`AssetEditor::CreateAndSaveSequential` 显式接受最多32项普通 single 事务。局部 context 在一个同步调用内共享懒创建的crypto provider及目录/卷资格；
每项开始清除文件digest，继续完整hash、stamp、源碰撞、revision及恢复检查，然后立即执行原SaveCandidate和通知。
它没有组journal、组rollback或跨项崩溃atomic承诺：失败保留已完整保存的prefix，失败项可留下完整未引用源，后项不执行。
因此可以省去重复初始化/环境资格查询，同时不跨项信任文件内容、不跨FullSync保留cache，也不改变资产发布和失败语义。

Plugin的小ready group默认使用它；`AILU_BLENDER_SOURCE_GROUP=single`保留独立source-safe单项作为诊断对照。32项fullbatch/force路径不变。
两分支都执行完整源安全合同，不能用这组A/B追认旧M2基线缺失World copy计时的总成本。

同一二进制、同一raw packets及依赖，按single/sequential/sequential/single交错运行，各两次独立Editor、每次cold和同会话warm。
`source-groups-ab01.json`的110项输入/清理/工作量检查通过；完整保存边界为`texture_group_save + save_candidate - single_source.candidate`，
组scope包含prepare、源校验/复制、候选保存及局部context销毁，只补加组外candidate，避免重复累计inclusive scope。

| 条件 | 独立single中位/范围 | Sequential中位/范围 | 本fixture实测 |
| --- | --- | --- | --- |
| cold project | 151.534ms / 142.818–160.250 | 131.398ms / 124.781–138.014 | 中位下降13.29%，观察范围分离 |
| same-session warm | 139.698ms / 132.565–146.830 | 127.388ms / 125.414–129.361 | 中位下降8.81%，观察范围分离 |

每cycle provider acquire9→3；目录资格miss cold9→3、warm18→6。qualification phase count仍包含cache-hit调用，不能误报为查询次数。
hash bytes14,902,192、miss18、cold9/warm27hits、必要decode、DB13/2、正文/source/backup字节在两分支完全相等。
非decode Apply的实测范围也下降；warm whole Apply范围重叠，不能宣称稳定端到端收益。fresh process不是cold OS cache。
这些是小fixture的Debug测量，不是完整The Shed或Release throughput结果。

新整合build通过，AssetBatchPersistenceSmoke PASS1012，包括通知间同size/mtime源变更、真实索引失败prefix、未执行后缀、orphan重试和超限拒绝。
当前128Mesh CPU同binary四次trial：single中位797.491ms（765.384–829.597），batch32中位674.525ms（666.747–682.302）；计数/字节合同不变。
相机幂等修复后原26项严格近景及fresh重开通过，机制详见`2026-12-13-stationary-camera-interpolation.md`。旧失败记录及原基线不可比限制保留。

### 2026-12-13：验证实际 runtime 配置后的同 binary 机制复验

此前比较脚本记录了仓库配置，但没有验证进程实际加载的 EngineConfig 路径。后续 `native-small01` 的保留日志显示实际加载运行目录配置并初始化
RenderDoc v1.43，而 summary 的另一配置来源却写 `_enable_rdc=false`。因此上述历史 151.534→131.398ms 等实测数字保留，
但不能据旧 summary 把该 cohort 声称为已验证无 capturer；这项 provenance 缺口也不能用于确认旧崩溃或内存峰值的原因。

新报告为 `F:/AiluEngine/TestArtifacts/blp4-20261213/m3-source-groups-final.json`。四个 fresh-project 阶段分别为
`source-single01`、`reuse-disabled01`、`reuse-disabled02`、`source-single02`，中间还交错了另外两轮 M4 enabled 控制，
每阶段包含相同 raw packet SHA 的 cold 和同会话 warm。当前二进制、addon hash、有效配置及输入两臂相等，M4 resource reuse 均显式 disabled。
只临时关闭实际配置的 RDC/PIX，两项均为 false；`engine_config_load_verified=true`，run/summary 对账、完整清理与原配置恢复通过。
比较脚本只准入这一明确的 capturer-isolation 改动，不允许其它配置修改混入。

本轮 **118 项输入、工作量和清理检查全部通过，但 performance/status 为 FAIL**。完整保存边界仍使用上述公式，没有改变旧阈值或筛除样本。

| 指标 | Single 中位 / 范围(ms) | Sequential 中位 / 范围(ms) | 当前两次重复的判定 |
| --- | --- | --- | --- |
| cold 完整持久化 | 135.2205 / 134.230–136.211 | 137.222 / 131.157–143.287 | +1.48%，范围重叠，INCONCLUSIVE |
| warm 完整持久化 | 137.128 / 136.881–137.375 | 124.446 / 124.241–124.651 | −9.25%，范围分离，PASS |
| cold Apply 减 LoadExternal | 155.278 / 154.254–156.302 | 157.4715 / 151.038–163.905 | +1.41%，范围重叠，INCONCLUSIVE |
| warm Apply 减 LoadExternal | 157.7015 / 157.269–158.134 | 145.0205 / 144.847–145.194 | −8.04%，范围分离，PASS |
| cold whole Apply | 1046.8715 / 1037.707–1056.036 | 1067.275 / 1056.196–1078.354 | +1.95%，回归 guard FAIL |
| warm whole Apply | 1062.091 / 1059.603–1064.579 | 1038.072 / 1034.110–1042.034 | −2.26%，范围分离，PASS |

cold whole Apply 的两个范围边界仅相差 0.160ms，但现有规则确实判为分离，不能为了消除 FAIL 临时引入容差。
两次重复只给出本次观察范围，不能推导统计显著性；也不能把整体 Apply 变化全部归因于持久化内部机制。
本轮确认了 warm 保存收益，没有确认 cold 保存收益，且 cold Apply guard 未过，因此不能声称本轮整体性能通过。

必要工作量两臂相等：每 cycle 9 张 ready texture/3 组、decoded bytes 162,179,756、pixels 29,622,272、hash bytes 14,902,192；
provider acquire/release 仍 9→3，目录资格 miss cold 9→3、warm 18→6。当前 DB calls cold/warm 为 13/11，两臂正文/source/backup 字节相等。
当前集成二进制已经包含版本化 source URI 等后续变化，warm DB 次数也与历史 cohort 的2次不同；它是同 binary 的机制控制，
不能追认历史 M3 整 binary 的总成本，也不能修补旧 M2 before 缺少 World copy timing 的比较。
原始失败、历史收益及新性能 FAIL 均保留；这些小 fixture 的 Debug 结果不代表 full The Shed、Release 或 GPU completion 收益。

- 缓存持久化事实需明确证据与安装时点。保守失效比把 speculative catalog 状态当磁盘事实安全。
- 索引次数下降不等于保存更快。事务固定成本必须按真实组大小测量，先观察 fill ratio，再决定是否合批；不要为凑组扩大协议调度范围。
- SHA成本不仅来自字节扫描，provider 初始化、路径和卷查询也可能主导小文件事务。局部有界证明可减少重复，同时让独立恢复重新建立信任。
- immutable 内容路径把“替换共享文件”变成“创建新版本”；代价是失败 orphan 与旧版本占用，需要另有受控GC，不在这次任务中通配删除。
- 质量、保存、依赖、Registry版本和必要场景更新都不能成为性能开关。理论复杂度、工作量计数、CPU wall、真实导入、渲染覆盖和视觉稳定性各自声明证据等级。

## 源码索引

- `Engine/Inc/Assets/AssetEditor.h`、`Engine/Src/Assets/AssetEditor.cpp`：persisted proof、共享 prepared-save、source-safe single/full batch。
- `Engine/Src/Assets/AssetBatchPersistence.h`：局部 crypto/hash proof、owned journal 验证和恢复。
- `Engine/Src/Framework/Common/AssetSystem.cpp`：load/mount/proof 与读索引前恢复。
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`：ready group、实际策略/前缀、失败 resync/Begin恢复。
- `Test/AssetPersistedIndexSmoke.cpp`、`Test/AssetBatchPersistenceSmoke.cpp`：独立真实文件/发布/强杀/性能 fixture。
- `Test/BlenderLinkValidation/m3_*.py/.mjs`、`Test/m3_visible_capture.py`：同流、保存重开、源/payload parity、独立覆盖和严格稳定性。

原始证据均位于 `F:/AiluEngine/TestArtifacts/blp3/`，失败迭代不覆盖。ExecPlan 的 progress 保存执行状态；本文解释实际机制和证据边界。
