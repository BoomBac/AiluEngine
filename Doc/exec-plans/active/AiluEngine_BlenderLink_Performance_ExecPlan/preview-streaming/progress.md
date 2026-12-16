# Progress

## Current Milestone / Progress

M4-P1 定向门槛通过，进入 M4-P2（2026-12-16）。已接入 CPU 预览、AssetLoader external ticket、Plugin 分阶段发布与保存门禁。
代理完成 Loader/Importer 与 Plugin 异常边界审查，并独占实现负例脚本，现无活动写入者。定向 Debug Editor、Plugin 与两个 smoke 均编译链接通过。

## Decision Log

- 2026-12-16 用户确认旧 94.006s 数据来自另一台机器，应忽略其性能对比；以 `PS16-02/s/scene_0` 为当前机器基线。

- 用户选择允许低分辨率先可用、原图后台补齐；Full Transfer保持原合同，R8仍不做。
- external ticket属于同AssetLoader Impl，不伪造Catalog GUID；worker结果不捕Plugin对象，避免DLL卸载后析构。
- 常规并发/bytes限制加明确单件大图上限；metadata估算不等同codec/OS硬内存保证。
- Save Assets在升级未完成/失败时明确阻塞；不能将preview artifact和原图source/settings混存。
- 原图 mip 与 Import 共用 WIC 初始化门闩；预览非 WIC 任意比例缩图用 TRIANGLE，精确双轴 2x 用 BOX。
- 原图升级的纹理发布与材质重绑定可能部分成功；保存门禁不能仅依赖 committed 标记，失败和 preview-only 状态都需保留。
- 原图保存配方使用 16384 上限，避免默认 2048 设置在重导入时缩图；Full Transfer 设置保持原合同。
- 材质升级副本通过 Engine 的 CreateInstance 创建，避免 Plugin 控制块超过 DLL 生命周期。
- 保存门禁与提交标记按实际场景消费者匹配旧 preview snapshot 的弱引用，兼顾部分升级失败和旧记录残留。

## Surprises & Discoveries

DecodeExternal目前不应用_max_size，预览必须新增真正的缩图路径。已有局部上传限mip0，不是完整streaming。
94s运行的14.2s材质导出没有packed PNG转换phase，但包含RecordingLink同步hash/copy，不能归因于PNG编码。
原生验证先后发现默认 2048 保存配方错误和 Plugin MakeRef 材质卸载后访问违例，均已窄修并重编验证。
长 stage 名称生成 261 字符的 `.pending-<guid>` 复制路径，现有 CopyFileW 路径失败；短 stage 复测通过，该通用资产路径问题列为 Known Follow-up。

## Validation / Blockers

旧94s报告为异机历史证据，不作为本机比较基线。P1 证据目录：`F:/AiluEngine/TestArtifacts/PreviewStreaming_20261216-01/`。
首轮 Editor 构建通过，后续因误用 `BlenderLiveLink` target 停止（MSB1009）；已改用实际 `AiluBlenderLiveLink`。
4096x2048 三角色隔离 Blender fixture 生成与原生 runner dry-run 通过。
TextureExternalPreviewSmoke PASS 39 checks；ExternalTexturePrepareSmoke PASS 57 checks。
`native`：512 preview、full 同 GUID 替换及 pending-save 拒绝通过，但 source recipe 校验失败；保留失败证据。
`native-fixed`：source/recipe 通过，退出访问违例（Plugin 控制块）导致总体 FAIL。
`native-lifetime-fixed`：preview/full GPU ready、同 GUID 替换、pending-save 拒绝通过；Editor/Blender 均退出 0、配置恢复，
但长测试路径 source copy 失败，总体 FAIL。
`nl/scene_0/summary.json` runner PASS：512x256 GPU-ready preview、4096x2048 原图 GPU-ready、同 GUID/不同 ObjectId 替换、
pending-save 拒绝和 saved-original source SHA256/recipe 均通过。Editor/Blender/Observer 退出码均 0，所有共享配置恢复，原生 D3D error 0。
observer 总体仍 INCONCLUSIVE（首帧未暴露、preview capture bracket 跨升级）；runner PASS 不是完整 P1/视觉 PASS。
无性能或视觉通过结论。性能机制与边界记录：`Doc/performance/2026/2026-12-16-blender-link-progressive-textures.md`。

## Next Step / Outcomes

P1 最终证据：`F:/AiluEngine/TestArtifacts/PS16-02/`。`n3` 原生 replay 取消/替代 PASS，旧快照 cancelled 且无 End，
新 768x768 源 full-ready；旧 512x256 绑定在新 Begin 后保持稳定，捕获前后 GUID/ObjectId/尺寸一致。
`p` 真实 Blender 正例 PASS：GPU-ready 预览、同 GUID 原图替换、pending-save 拒绝、完整源/recipe 校验通过。
`preview-pixels-final.json` 和 `full-pixels-final.json` 各 12 项独立颜色/投影检查通过，分别覆盖连续三帧；进程退出 0、配置恢复、D3D error 0。
此前 `n2` 发现旧 preview-only 记录阻塞替代快照 full-ready，已改用实际消费者+弱 snapshot 门禁，并通过 `n3/p` 回归。
P1 验收针对受控 fixture；冻结预览图像不证明正常路径最早显示帧，也不代表全场景 shader parity。
当前读取 `m2-shed-readiness.md`，复测 The Shed 的分阶段就绪；20s、完整 M4 及最早显示帧仍 OPEN。

### P2 本机基线 / Next Step

`PS16-02/s/scene_0/summary.json` runner PASS（只表示完成关联/恢复审计）：End 确认 204.806s，首次 preview_ready 观测 209.068s，
可处理纹理升级结束 457.193s；预览失败 84、原图升级失败 0，full_resolution_ready=false。Editor/Blender exit0，12项共享状态恢复，D3D error0。
本机 i7-8700 / GTX1050 / Debug，完整录制、RPC 采样、无 GPU capture。旧机器 94s 不比较，不据此声称收益或回归。
P2 的 20s 门槛未通过。下一步：同机 CPU decode/resize/mip probe 补足 worker 成本，再做无录制对照；详细指标和约束见 m2。
本轮进程已全部退出；不继续依赖正在运行的 Editor。通用长路径、最早显示帧、完整源视觉与离线重开仍是独立 follow-up。

### P2 下一小步实现状态 / 用户测试门禁（2026-12-16）

已实现 Importer 的 resize/mip/pack 阶段及 `TexturePrepareProbe` CPU 诊断 executable；不改过滤、并发、预算与发布行为。
probe 线程局部 collector 与结果完全由自有 worker 持有；源 proof/header estimate 分开测量，无 GPU/Editor/实际 Loader 排队结论。
当前产物目录 `F:/AiluEngine/TestArtifacts/PS16-03/`。首轮新 target C1083（RapidJSON include path）已窄修；
已启动的最终 Debug 构建退出 0（TexturePrepareProbe / TextureExternalPreviewSmoke / ExternalTexturePrepareSmoke），静态 diff 检查通过。
用户随后要求“本轮实现完后等待我指令再开始测试”，之后明确授权“开始测试”。本轮测试已完成，不自动扩大到下一优化或整场景对照。
`PS16-03/decode.log` PASS 39 checks；`prepare.log` PASS 56 checks（本轮实际日志值，合计95）。
`probe/samples.json` 和 `analysis.json` PASS：8 cases、每条 preview/full 路径3次，共48 samples，独立源 hash复核均未变。
真实 4K 颜色图预览总 wall 中位数2973.872ms，其中源解码854.659ms、resize1526.870ms、mip33.998ms、两次源hash550.145ms。
同文件 linear 对照：总1685.727ms、解码832.249ms、resize310.576ms。该对照用于定位成本，后续优化仍须保留 sRGB 线性光过滤语义。
4K法线预览总2274.644ms，解码1169.998ms、resize366.053ms、两次源hash715.223ms。
旧 EXR 失败案例在6次调用中均按预期拒绝，不算成纹理导入成功。全部测试进程已退出，未启动Editor/GPU。
阶段为inclusive wall，独立中位数不相加；仅3次，首个4K sRGB预览范围2918.71–5466.49ms，有明显波动，无Release/整场景收益结论。
第一小步完成。下一步按 m2 做同二进制无录制对照，之后再选择过滤/预算/其他优化；本轮不改算法和预算。

### 剩余测试授权与最新范围（2026-12-16）

用户授权继续完成剩余测试；随后明确不重建完整录制组，并要求先不管后台升级、专注 preview_ready 速度。
保留旧 `PS16-02/s` 为本机参考，但其 Engine DLL 与当前部署不同，不能把差值全部归因于录制开关。
当前测试目录 `F:/AiluEngine/TestArtifacts/PS16-04/`；`nr` 无录制/默认采样已 PASS，首次preview_ready 197.968s，End确认197.784s，
Blender generation106.862s；`light` 同二进制无录制/轻量采样正在运行，使用 `--preview-only`，预览就绪即收尾，不等待全部原图。
轻量模式仅改测试harness：RPC history_limit=1且request_id单调、所有timing samples保留、完整checkpoint最多每5s及结束写入；生产算法/预算未改。
后台升级和post-refinement结构/GPU捕获已从本轮范围移出，不自动启动；已有原图链证据保留。当前目标仍是预览就绪速度。
