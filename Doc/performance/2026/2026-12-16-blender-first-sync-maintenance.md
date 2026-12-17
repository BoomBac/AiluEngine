# 首次全量预览的驻留维护合并与免 SHA 路径

日期：2026-12-16。状态：实现与静态收尾完成；用户要求“不需要测试”，本轮未构建、未运行测试或原生场景。
证据等级：源码分析；实际耗时收益未测。历史数据只用于说明问题，不代表当前新实现成绩。

## 问题与根因

PS16-11 的 The Shed preview_ready 为 93.892s，驻留维护累计 12.968s，其中观察 12.857s，490 次全量扫描共检查 321640 条记录，
只淘汰 8 组。导入不断发布资源，Catalog/Residency epoch 不断变化，“无变化就跳过”的条件无法有效避开全量观察。
同轮主线程源 SHA 796 次、读取 3.716GB、累计 17.975s。此前 worker 局部诊断中前后两次 SHA 也占约 27% 服务时间。
这些区间嵌套或跨线程重叠，不能将它们直接相加后从 93.892s 扣除。

全量预览已经通过 staging Scene 集中提交几何，但资源仍逐项发布。为减少驻留扫描，不需要把资产发布全部推迟到最后。
另外，首次冷批次没有可信的跨批内容缓存需要复用，用户明确假定此时源图不修改；原来仍为每次输入计算完整内容证明，成本偏重。

## 驻留观察合并

AssetSystem 提供 owner-only、显式 u64 token 的 Begin/EndResidencyObservationBatch。token 集合支持嵌套，ID 不在同一 owner 生命周期重用。
无 payload 预算时，批次内普通 Trim 只标记待观察并返回；发布、版本、依赖、dirty pin 仍立即更新。
最后 token 结束后在下一个正常 Tick 扫描一次，避免在发布通知、析构或 Plugin 的结束回调里直接进入淘汰和 GPU 同步。
force 与已启用预算的路径保留既有扫描行为，未将合批当作禁用回收或隐瞒内存压力的手段。
批次起止清掉旧 grace 观察，防止批内 demand 变动沿用旧计时导致提前淘汰；代价是未保护资源的常规回收可延后到批次结束。
Unmount/shutdown 清 token，旧/重复 End 无操作。

Plugin 从成功 FullSyncBegin 持有 scope，直到 End 已应用、几何就绪并已 Present、全部预览材质绑定完成。
End 本身不代表纹理异步工作结束。后台原图派发也使用同一完整条件，避免几何已显示但材质仍待绑定时抢占 worker。
失败 Begin、Apply 失败、材质失败、reset、断线、scene/mount 变化均结束 scope；token 结束只恢复观察，不宣称资产事务回滚。

## 首次冷预览免 SHA

首次 Begin 尝试消费冷批次机会，失败不会让重试持续绕过校验。只有 Preview 模式启用免 SHA，Full Transfer 和后续同步保持严格行为。
冷输入键使用批次 GUID、规范路径、导入设置/用途，批内可去重；不将空 digest 当作内容 hash，也不写跨批复用事实。
源文件 FILE_SHARE_READ 租约保留到预览就绪或失败清理，阻止这段时间写入/删除；这是用户“源图不修改”假设的实现约束。
已有 Mesh 非 SHA 去重继续用完整字节匹配验证，Mesh/Texture 的跨批 snapshot SHA 在冷路径跳过。
冷版本路径用新 GUID 命名，避免无意义的 key SHA。后续增量仍严格；每个待绑定材质保存自身策略，防止 End 后的增量误用冷批 key。

worker 三种显式策略：

| 策略 | 输入约束 | 输出证明 |
| --- | --- | --- |
| kSha256（默认） | caller 的 64 位十六进制 SHA | 前后两次 SHA 匹配预期，verified=true |
| kReadLease | 仅 preview，预期 digest 为空 | 无 SHA，digest 为空、verified=false |
| kComputeSha256 | 仅原图，预期 digest 为空 | worker 新采集并前后核对 SHA，verified=true |

所有策略保留读租约、文件身份前后比较、头部/维度/格式限制、内存重估和 artifact 结构检查；sRGB 区域缩图内核完全未改。
后台原图的 kComputeSha256 证明该任务读到的新快照，不声称它与更早的无 hash 预览已有强内容等价证明。
没有对外部源变更做跨批 mtime 替代 SHA 的缓存承诺。

## 保存与 World

AssetCreateRequest 的 allow_unverified_external_source 仅允许瞬态 CreateDeferred 登记无 digest 的外部源，默认关闭。
PrepareImmutableSource 拒绝保存仍无证明的 deferred source，必须先由完整原图准备取得真实 SHA 并重发布。
World 的两张生成图已同步加载为预览，随后复用相同 PreviewTexture 队列在 ready 后取得严格原图证明并沿同 GUID 更新，
避免 World 留下永久不可保存的无证明条目。环境消费者继续按 GUID 引用；World 的未完成状态也参与保存门禁。
磁盘格式、协议和 GPU 资源退休契约没有改变。

## 权衡、验证边界与收益预期

收益来自减少重复全库观察和首次内容证明，而不是降低图像质量、越过结构检查或把工作标记成提前完成。
租约在导入期间会阻止外部改写对应纹理；ready/失败后全部释放。初始冷资源不进入跨批内容缓存，后续严格同步可能需要重建复用事实。
启用 payload 预算时仍走原检查，因此不能宣称任何配置都只有一次扫描。正常无预算路径的目标是将数百次观察合并到阶段边界。

静态审查修正了提前启动原图、End 后增量策略混用，以及非法 Begin 遗留旧 scope 三处边界。
已补充 AssetResidencySmoke、ExternalTexturePrepareSmoke、AssetDeferredCreationSmoke、BlenderLiveLinkReuseSmoke 回归源码，
覆盖嵌套/旧 token、force/预算例外、策略非法组合、linear/sRGB 字节对照、租约拒写/拒删、无证明保存拒绝和严格重发布。
这些测试未编译或运行，不报告通过；没有本轮二进制/运行产物、内存观测、图像验收或新 preview_ready 数据。
按用户最新指令在实现与文档收尾后停止。20s 目标仍未验收，历史 PS16-11 的 93.892s 不作为新部署成绩。

## 后续编译与单次原生观测

用户随后明确授权编译并测试快速预览效率。2026-12-16当前HEAD为`67012413f672a63192066e57fea8bf0224d349c4`，保留工作区其它优化。
build-debug定向Editor、Engine、AiluBlenderLiveLink通过；仅补齐既有颜色分级UI两处遗漏的空tooltip实参以解除编译阻塞。
相关驻留、external准备、deferred保存和复用CPU回归通过（分别214、161、PASS和110检查）。

The Shed原生单次首次owner `preview_ready`为**18.172795s**，sender drained且Engine End应用为18.177946s，进入本次20s预览就绪目标。
使用仓库add-on operator、可见Debug Editor、timing-only、轻量RPC和preview-only；启动、复制、依赖hash准备及录制IO在窗口外。
OS文件缓存不受控。未做GPU首帧读回或图像分析，不将owner readiness称为最早显示帧；异机历史94秒不参与性能对比。

实际计数支持机制生效：冷预览378项读租约免源hash、292项read-lease worker ready，587次延期观察，trim累计0.010909s。
场景集中提交/GPU Scene重建各一次，World direct一次。Blender生成13.905s、排空0.653s；Engine Apply累计3.009s，
Mesh upsert2.520s、RenderFrame累计8.269s。worker/渲染/父子区间重叠，不能相加解释总耗时或独立机制收益。

预览待绑定材质为0，84个EXR预览纹理不可用；结束时294个原图仍待升级，未等待其完成，full_resolution_ready=false。
Editor/Blender均exit0，12个共享文件恢复，原源及全部依赖保持，原生日志无Apply/commit/queue/D3D错误。
单次Debug目标达成不扩展为稳定Release性能、全部材质质量、完整保存/重开或M4通过。

证据：`F:/AiluEngine/TestArtifacts/PE16-n01/s/scene_0/summary.json`及`preview_readiness.json`；
`F:/AiluEngine/TestArtifacts/PreviewEfficiency_20261216_01/verification.json`保存11项审计、CPU结果、二进制SHA与证据hash。

## 可迁移经验与源码索引

批量导入应区分发布与维护边界：依赖可见性可以即时，而昂贵的全库观察可在明确稳定点合并。
首次建立资源与复用既有内容是两种不同证明需求；免校验模式要有明确输入假设、隔离身份和保存门禁，不能伪造可信 digest。
异步任务的策略必须跟随任务数据，不能仅靠当前全局阶段推断，否则跨 End 的增量会使用错误身份。

- `Engine/Src/Framework/Common/AssetSystem.cpp`、`Engine/Src/Assets/AssetSystemImpl.h`：驻留 token、观察、卸载关闭。
- `Engine/Inc/Assets/AssetLoadTypes.h`、`Engine/Src/Assets/AssetLoader.cpp`：验证策略和结果证明。
- `Engine/Inc/Assets/AssetEditor.h`、`Engine/Src/Assets/AssetEditor.cpp`：瞬态注册和保存保护。
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`、`LiveLinkPreview.cpp`：冷键、租约、就绪与原图调度。
- `Plugins/BlenderLiveLink/Src/LiveLinkPersistence.cpp`：状态和 World/材质保存门禁。
