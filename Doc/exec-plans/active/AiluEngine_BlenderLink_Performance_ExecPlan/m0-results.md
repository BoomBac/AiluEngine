# M0 实测记录 — 生产端中止与 Engine 前缀诊断

## Outcome / Current Milestone

2026-12-12，M0 **BLOCKED / 未通过验收**，未进入 M1。用户明确停止等待 Blender 生产，转测 Engine；随后保持资源路径身份的真实前缀回放发生 GPU device removal，并以 `0xC0000005` 退出。GPU cohort 已停止，没有继续启动小前缀或其他原生测试。

已建立真实失败窗口的耗时、工作量、持久化、场景维护与内存证据；没有完整 The Shed Full Sync、完整前缀成功、稳定吞吐收益或实际视觉验收结论。

## Scope / Architecture Constraints

- 仅实施 M0 诊断与现有 runner 扩展；没有 M1–M4 优化。
- 保持 AUTO 2048、CPU Cycles、必要场景更新、默认渲染线程/Graphics Jobs/VSync、纹理解码及 mip 生成、资产持久化。
- 原始 `.blend` 不保存；仅使用隔离副本与工程。原始 SHA256 前后均为 `fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`。
- 不补造 FullSyncEnd，不 prune 未完成快照；只回放实际收到的完整消息。所有下表 scope 为 **inclusive wall time**，父子范围不能相加，累计逐包 queue wait 不是同步 wall time。

## Baseline / Relevant Evidence

| 项目 | 实际配置或证据 |
|---|---|
| Source HEAD | `c7ecc1487f834477b93a334eb9775cba8112740a`，工作区包含本次未提交变更及独立的用户文档整理 |
| 输入 | `I:/Downloads/the_shed/the_shed.blend`，246,839,458 B；运行时使用 F: 隔离副本，OS 文件缓存未控制 |
| Blender | `D:/blender5.0/blender.exe`，5.0.1，实际加载 Tools/Blender 源码；安装版 add-on hash 另有记录，没有宣称 GUI/安装注册验收 |
| Engine | Debug Editor；multithread rendering=true、graphics jobs=true、VSync=true；GPU 为 RTX 5070 |
| 最终测量 Plugin SHA256 | `4891d843a6fe97a8925060ba8dee2f14b6cafaca564f7b07753873aeea8ecd78` |
| Engine DLL SHA256 | `cd3d53db7812b63310dcc1a874115cb4307812cd358bee76ce746e512ee7fe5a` |
| 生产证据根 | `F:/AiluEngine/TestArtifacts/BlenderLink_Performance_M0_20261212_01/` |
| 正确路径身份的 Engine case | `F:/AiluEngine/TestArtifacts/blp0/e2/scene_0/summary.json`、`engine_debug.log`、`diagnostics/`、`memory_samples.jsonl` |
| 独立派生内存报告 | `F:/AiluEngine/TestArtifacts/blp0/e2_memory_derived/`；原始 e2 文件未改 |

独立 bpy 清点：1112 objects / 612 meshes / 124 materials / 416 images；当前场景 1072 mesh objects、2,839,632 evaluated triangles，depsgraph 28,467 instances；392 个外部依赖均存在。场景数据块数量、求值实例数量和最终导入数量不是同一统计口径。

## Blender Production — USER_STOPPED_INCOMPLETE

19:17:37 HKT 按用户指令终止 owned Blender；PNG worker 随后退出。没有导出 End。

| 最后安全检查点 | 实际观测 |
|---|---:|
| 已经过生成时间 | 4312.377 s（71.873 min），仍未完成 |
| Bake batches / 已完成 batch | 747 / 746 |
| Cycles passes | 2840 |
| 已触达 source materials / bake identities / direct identities | 93 / 747 / 5 |
| Target images / dummy images | 2841 / 886 |
| Target + dummy 像素累计 | 15,632,171,008 |
| Cycles Bake 累计 | 3014.067 s |
| 材质分析 / bake identity 计算 | 2.563 s / 0.253 s |
| PNG submit owner wall / drain owner wall | 225.206 s / 21.281 s |
| World 导出 | 10.689 s |
| 最后资源 | `Ivy_Instance_1.050:color` |

`object_materials=4221.192s` 与 `bake_batch=4198.973s` 包含上述烘焙等成本，不能再与其相加。`bake_output_pixels` 实际含义是 non-dummy target 像素，不等于最终编码图片像素。634 mesh packets 为生成端计数；接收端实际完整前缀含 633 条 mesh，不能用生成数冒充已收到。

终止前单次 process lifetime 观测：Blender CPU=10440.063s、peak working set=3,455,770,624B；encoder CPU=132.047s、peak working set=61,964,288B。CPU 是进程累计 CPU，不能当作 wall 或纯 encode CPU。原始 `blender_partial.json` 保持 `generating`；runner 因断开记 FAIL，停止原因由 `producer-user-stop.json` 明确记录为用户中止，没有改写成自动崩溃或 sender_drained。

## Replay Workload — Preserve Resource Identity

正确输入：`F:/AiluEngine/TestArtifacts/blp0/in2/packets_prefix.bin`。

- SHA256：`27d0065983242e6ffb3c9a8a79773a7e414cda8c3b16b65d68fed3916e48f749`。
- 217,587,079 B，2507 条完整消息，seq 2–2508；Begin=1、End=0；633 mesh、750 material、1103 object metadata。
- 2453 个原始路径一对一对应 2453 个目标路径，包括 2451 纹理及 2 world 路径。同源路径才复用目标路径；相同 bytes 可使用不同名 hardlink，**不合并路径缓存身份**。
- 独立核对 kind/seq、非 JSON payload 逐字节一致；material/world 除已声明的路径改写外所有字段一致；依赖逐文件 SHA256 核对通过。
- 原始收到流、旧 portable 流、前缀和依赖 manifest 均保留。`e1` 曾按内容合并不同路径，会改变 Engine path cache 命中及持久化工作量，已标 `PREP_PATH_ALIAS_CONFOUND` 并中止，不能用作性能基准。

## Engine Apply / Persistence / Maintenance — Failed Window

e2 从应用 Begin 起记录到退出前约 **131.792s**；最终只观测 1394 条 Apply、最后 seq1395：全部 1103 object metadata、126/633 mesh、156/750 material。未完成全前缀，未执行完成后的 5s maintenance settle/IPC 成功确认。

| Scope | Count | 累计 s | 口径 |
|---|---:|---:|---|
| Live Link Apply | 1394 | 100.426 | 所有实际 Apply，包含下级成本 |
| Material parse/bind | 156 | 90.280 | 包含纹理加载和保存等 |
| LoadExternalTexture | 500 | 81.660 | 含 source decode、mip、artifact/staging/submit |
| DecodeExternal | 500 | 74.815 | LoadExternalTexture 子范围 |
| GenerateMipMaps | 500 | 55.642 | DecodeExternal 子范围；没有禁用 mip |
| Source decode | 500 | 9.958 | DecodeExternal 子范围 |
| Mesh upsert | 126 | 9.863 | 含 publish/persist 等 |
| PersistMesh | 126 | 7.933 | Mesh upsert 子范围 |
| SaveCandidate | 757 | 14.797 | handler、依赖、sidecar/document、database 等 |
| SaveDatabase | 757 | 3.189 | serialize=1.633s，write=1.520s |
| Backup Remember | 1615 | 0.714 | cleanup/rollback=0.119s，757 个实际备份 |
| CopyTextureSource | 498 files | 0.793 | 539,527,659 B，保留正常 source copy |
| TrimResidency | 230 | 12.678 | 80,003 records scanned，249 groups evicted |
| Scene UpdateGpuScene | 230 | 10.043 | 230 次实际 rebuild；累计处理约4.268GB triangle数据与0.915GB BLAS数据，非当前驻留量 |
| Scene RebuildBVHTree | 230 | 1.662 | 230 次 TLAS rebuild completed |
| Scene UpdateBounds | 230 | 0.045 | 保持原行为 |
| Material rebind | 156 | 0.117 | 扫描172,068 records，46 users rebound |

所有这些是激活线程的 wall scope，包括正常 Editor 维护。纹理/保存范围嵌套于 Apply；Frame maintenance 也存在父子范围。工作线程、GPU busy/完成时间、物理 GPU budget/驻留未建立。

该失败窗口经历严重内存提交/换页压力；scope 不是纯 CPU 吞吐，不能外推完整前缀耗时或稳定优化收益。

持久化实际计数：database 757 次，扫描407,266 entries、写287,660 entries、序列化75,685,786B；backup=75,486,379B。已埋点 atomic/file writes 1615 次、178,530,649B，另 source copy 539,527,659B。它们是对应 API 的逻辑字节覆盖，**不是全部物理磁盘流量**，最终目录大小也不作累计写入量。

Tick 230 次，其中229次超32ms软预算，累计 overshoot=93.399s、最慢Tick=1.844s。单个同步 Apply 不可抢占，预算没有保证32ms帧耗时。队列 coalesced=0、overflow=0；未记录 Apply/file-write/texture-unavailable 失败，但这不足以证明 GPU/渲染正确。

## Memory / Failure Boundary

- Editor private 峰值 **51,935,993,856B（51.94GB）**；peak working set **20,541,140,992B**；系统 available RAM 最低 **85,647,360B**。
- 同一个采样时刻的最高 commit pressure **99.6329%**：81,659,310,080 / 81,960,185,856B。峰值 commit bytes=89,699,696,640B，其当时 limit=90,641,121,280B；不能除以退出后的最后 limit 制造超过100%的比值。
- 日志记录 `D3D12: Removing Device`、`reason=0x887A0007`，随后 `GpuCommandWorker stopped: GPU device removal is not allocation completion`；Editor exit=`3221225477 / 0xC0000005`。
- 首次故障前未找到能指向具体操作的 allocation failure、`E_OUTOFMEMORY` 或有效 DRED fault/breadcrumb。内存压力与 reset 均有证据，**直接因果、内存保留 owner 和访问异常栈尚未定位**。
- 配置虽有 `_enable_rdc=false` 与 DRED=true，实际日志显示 RenderDoc 包裹 device、DRED=false、dummy InfoQueue。这限制 validation 阴性证据；不能因没有 D3D12 validation error 就排除资源/lifetime 问题。
- 请求因内存压力停止时，进程已异常退出；`Get-Process 51368` 返回 not found，未执行 kill。runner cleanup 对已退出进程直接返回；本次 AV 不是 runner 强杀造成。所有 owned case process 已退出，共享状态 restoration 报告全成功。

## Decisions / Known Follow-ups / Next Step

1. 当前数据支持优先关注 Blender 重复高分辨率烘焙工作量，以及 Engine 同步 decode/mip 和内存增长；材质分析2.563s、反向扫描0.117s、数据库3.189s均有实际计时，不凭源码直觉当主瓶颈。
2. 先定位/恢复 M0 的内存与 GPU 正确性 gate，再谈收益。不得以降低2048、禁用 mip/场景更新、跳过持久化来绕过失败。进一步异步 decode/owner publish 属已列 follow-up，需要先更新计划范围，不能在 M0 中直接重构。
3. 保存前缀与依赖可复用。没有完整 The Shed Native/End、同条件重复、实际图像/视觉验收；不做完整耗时外推或性能提升百分比。
4. 已发现两个独立问题：长原子保存临时路径失败（264字符时失败，短路径正常，未捕获OS错误码）；把多轮 Full Sync 一次性回放时，现有 queue coalescing 跨 Begin/End 抹掉第一轮对象/mesh。两者保留失败证据，未借机扩大生产重构。
5. 新增诊断的边界错误已修：Tracy 跨 DLL 编译定义、bounded 字段/消息种类、best-effort Python采集异常、动态 commit-limit 配对报告。Debug构建、CPU smoke、纯Python诊断故障注入通过；最后Python修正没有重新启动原生程序或覆盖旧源码hash证据。

## Validation / Resume Protocol

来源 hash、Debug build、CPU诊断 smoke、Blender source fidelity小测试、receiver小fixture有独立 PASS；e2 GPU/native 验收为 FAIL。测试准备、syntax、capture transport、图像分析、视觉验收不能互相替代。

恢复时读 README、progress、M0 与本报告，再读实际失败日志和当前 diff。保持在 M0，不重启长 Blender 生产，不继续当前 GPU cohort，不进入 M1；先处理上面的实证 blocker 和测量能力限制。原始失败/中止数据不可覆盖。
