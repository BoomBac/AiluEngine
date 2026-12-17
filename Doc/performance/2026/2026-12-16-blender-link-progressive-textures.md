# Blender Link 渐进纹理准备与版本升级

## 问题与背景

Preview 同步曾在主线程同步解码完整纹理并生成 mip，之后才能完成材质绑定和场景提交。
旧计划的 The Shed Debug 94.006s 来自另一台机器（用户于 2026-12-16 确认），不用于本机比较或推导回归/收益。
当前机器以 `PS16-02/s/scene_0` 的本轮实测作为新基线。20s 是目标，尚无同机优化前后对照结果。

## 根因与分析

降低导入设置的 `_max_size` 不足以减少成本：`DecodeExternal` 不执行这个缩图设置。
同时把解码移至 worker 而不限制完成结果，会让主线程消费不及时形成无界 CPU artifact 积压。
原图与预览共用身份又要求区分 CPU 完成、GPU 上传完成、Registry 发布和材质消费者替换。

## 方案与性能原理

`DecodeExternalPreview` 在生成 mip 前等比缩至最长边 512。颜色使用带 sRGB 类型的非 WIC 过滤，数据保持 linear，HDR 保持浮点。
DDS 仅解压 base level 后缩图，不为临时预览重新压缩。任意比例缩图采用 TRIANGLE，精确双轴 2x 才采用 BOX。
预览输出及其 mip 的像素数量随目标面积下降；完整源解码的 scratch 成本仍存在，不能描述为按需解码或 mip residency。

AssetLoader 的同一 TaskGroup 拥有 external ticket，worker 只持有文件、设置、源 proof 和 CPU artifact。
并发最多 4 个，普通估算预算 256 MiB，单件大图可独占至 2 GiB；Ready 未释放继续占预算。
预算是基于 header 的保守估计，不是 codec/OS 硬内存保证；调用者自行保留 Query 返回的 shared artifact 也不受 Release 后的计数约束。
取消运行任务保留额度至完成回收，unmount/shutdown 取消并 drain。

Plugin 按 tick 消费结果，创建独立小 GPU 资源，等待 IsReady 后才绑定材质；End 等预览材质完成后集中提交。
几何 GPU ready 且 Present 计数推进后才启动完整源准备。这个信号不能证明指定 SceneView 最早显示的像素正确。
原图 GPU ready 后以相同 GUID、预期 snapshot revision 发布，再复制并发布使用它的材质，更新消费者。
材质副本使用 Engine 内实现的 `Material::CreateInstance()`：Registry 可在 Plugin 卸载后继续持有它，
因此共享对象的控制块/销毁代码也必须由存活的 Engine 模块创建，不能在 Plugin 中实例化 `MakeRef<Material>`。
升级失败保留可用消费者并阻止 Save Assets；该门禁还需覆盖“纹理已发布但材质重绑定失败”的中间状态。
完整图未完成时禁止把预览 artifact 与原图 source/settings 混存。原图发布时把保存配方的 `_max_size` 设为 decoder 支持的 16384 上限，
使后续正常 Import 保留完整源尺寸；Full Transfer 的设置未改。

## 工程权衡

预览额外做一次解码、源 hash、GPU 分配与材质发布，以换取完整质量之前的可用窗口。
完整源只在预览提交后进入队列，避免争抢首帧资源。主线程仍同步获取 source proof 与 header 估算，P2 需观察大场景成本。
DirectXTex 原图 mip 与常规 Import 共用一次性 WIC factory 初始化门闩，避免新增并发解码触发懒初始化竞争。
源 hash、mount epoch、场景身份及 snapshot revision 分别防止不同种类的过期结果；CPU join 与 GPU fence 不可互相替代。

## 效果与验证

定向 Debug Editor、Plugin 和两个 smoke 编译链接通过；CPU 预览 smoke 39 项、准备队列 smoke 57 项通过。
首轮原生 fixture 已观察到 512x256 GPU-ready 材质绑定、同 GUID 升级到 4096x2048、预览期间拒绝保存。
但保存配方仍为默认 2048 上限，独立 SavedTextureProof 因此失败：即时画面正确不能证明持久化正确。
本次修复保存尺寸上限后已重编 Plugin，并重跑相同 fixture。最终结果以 preview-streaming/progress.md 为准。
第二轮独立 source/recipe 校验通过，但退出在 Plugin 卸载后的 UnmountProject/UnregisterBatch 中出现访问违例。
堆栈停在 shared_ptr 控制块递减；新增材质副本在 Plugin 内 MakeRef，与其超过 DLL 生命周期的 Registry 所有权冲突。
改用 Engine 已有 CreateInstance 后再次定向构建和原生复测；不得因功能断言通过而忽略异常退出。
最终 `PreviewStreaming_20261216-01/nl/scene_0/summary.json` runner PASS：预览/原图实际绑定、相同 GUID 版本替换、pending-save 拒绝、
durable original SHA256/尺寸/配方通过，Editor/Blender/Observer 退出均 0，配置恢复且 D3D error 0。
observer 整体验收仍 INCONCLUSIVE；首帧和 preview-only capture 像素未证实，Plugin 取消/新 snapshot 原生负例未覆盖，P1 仍 OPEN。
一次较长 stage 名称使保存临时路径达到 261 字符而复制失败；短路径相同测试通过，通用长路径支持列为后续问题。
首轮 GBuffer capture 每阶段均完成 3 个连续帧；preview capture 期间已发生升级，512px capture bracket 为 INCONCLUSIVE。
后续 `PS16-02` 收尾新增独立源颜色/投影断言。四个 PNG 源颜色标记通过 manifest 的实际 view matrix 投影到已知平面世界坐标，
分别比较连续三帧的 5x5 RGB8 ROI 与源区域平均颜色，允许每通道误差 8。原图 12 项检查通过。
通过新 Begin 取消旧升级并保持已提交场景，冻结 512x256 材质绑定；捕获前后 GUID/ObjectId/尺寸一致，预览 12 项检查通过。
这是取消后仍可用预览的图像证据，不是正常路径最早首帧计时。

该负例还暴露出门禁范围错误：未能立即清理的旧 preview-only pending 记录与实际消费者脱离，会使替代快照已 full-ready 却不能保存。
仅恢复 committed 条件又会漏掉“新纹理已发布、旧材质尚未替换”的失败状态，因为 GetAssetGuid(old) 只能查 Registry 当前对象。
修复在 pending metadata 保留旧 preview 的弱引用，按实际 Scene 材质纹理指针判断门禁和 commit 标记。
这样既不强持有旧 GPU 资源，也不把无消费者的遗留记录当成未完成升级。标记使用指针索引避免逐个纹理遍历全部 pending 记录。
`n3` snapshot 取消/替代及 512 capture bracket PASS；正常升级/保存回归结果见 progress.md。
最终同一 Plugin 二进制的 `PS16-02/p` 正例回归 PASS：同 GUID 升级、原图保存及 pending-save 门禁保持通过，原图 12 项像素投影断言通过。
`n3/p` 的 Editor 正常退出，正例 Blender 正常退出，共享配置恢复。P1 受控门槛通过并进入 P2；20s 和最早显示帧仍未验收。
尚未取得 The Shed 优化后计时，也未证明 20s 首帧目标。小场景 GPU capture transport 与像素正确性分别记录。

## 可迁移经验

### 当前机器 P2 基线

用户确认异机旧数据忽略后，以 `PS16-02/s/scene_0` 作为本机基线：i7-8700 / GTX 1050 / Debug，单次完整录制与 owner readiness 采样。
触发至 End 确认 204.806s，preview_ready 首次观测 209.068s，可处理纹理升级结束 457.193s。
84 个预览纹理失败仍保留在状态中，原图升级失败为 0，full_resolution_ready=false。没有 20s 通过或同机优化收益结论。
当前记录的源 dependency hash 35.007s、copy 2.744s、geometry hash 13.027s 属于录制成本；阶段有重叠/包含，不能从 raw wall 直接扣除。
End 前 Mesh Upsert 54.180s、derived data 28.414s、preview tick 21.837s、asset trim 33.206s 也不能相加，CPU worker 内部耗时尚缺独立 probe。
本次 readiness RPC 会累计重写日志，采样负载计入原始耗时；后续轻量/无录制对照作为另一实验，不能回填修改本基线。
大比例 TRIANGLE 缩图成本、预算造成大图独占仅为待测机制假设，尚未确认为主要瓶颈。

### 经验提炼

把昂贵任务移至后台时，应把“已完成但未消费”的结果也纳入背压。
分阶段质量升级需要分别跟踪资源发布和消费者替换的完成状态；仅以资产当前 revision 或保存列表判断成功，会漏掉半提交失败。
缩小最终输出不自动意味着减少了源解码内存，应从实际 decoder 数据流而非设置名称推断收益。

## 后续分阶段测量实现与结果

为补足 worker 内部观测，Importer 增加 resize、实际 mip filter 和 artifact pack 计时点；不改变像素处理与预算。
`TexturePrepareProbe` 在独立 worker 上激活现有线程局部 collector，运行相同生产 Importer，并以公共资产 helper 记录前后源 hash 与头部估算。
目的在于区分解码、颜色过滤、mip 和复制的成本，避免从主线程 scope 或整体等待推断 worker 根因。
probe 不测 TaskGroup 排队、owner 消费与 GPU 上传；公共 hash helper 的开关/文件打开细节也不冒充完整 Loader worker 的精确执行。
每个来源保留 proof、首轮及重复样本，交替预览/原图，控制规模；不强制清 OS cache，不将阶段总和当整场景 wall。
用户在实现后明确授权开始测试。`PS16-03` 的两个 smoke 分别39、56 checks通过；8 cases、每条路径3次、共48 samples通过，源SHA256复核不变。

以下为 Debug 单worker的3次中位数，单位ms。阶段为inclusive wall，表中各列独立求中位数，不要求相加等于总wall。

| 案例/路径 | 总wall | 源解码 | 缩图 | mip过滤 | artifact打包 | 前后hash合计 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 真实4K颜色 sRGB preview | 2973.872 | 854.659 | 1526.870 | 33.998 | 0.912 | 550.145 |
| 同文件 linear preview | 1685.727 | 832.249 | 310.576 | 4.190 | 0.748 | 517.640 |
| 真实4K法线 linear preview | 2274.644 | 1169.998 | 366.053 | 4.035 | 0.728 | 715.223 |
| 真实1K JPEG sRGB preview | 139.192 | 8.359 | 92.972 | 31.624 | 0.854 | 4.100 |
| 真实4K颜色 sRGB full | 3870.923 | 869.364 | — | 2061.335 | 64.846 | 584.113 |
| 同文件 linear full | 1749.428 | 822.802 | — | 285.565 | 58.957 | 523.157 |

4K非方形、float DDS、RGBE HDR均通过尺寸/mip/源proof检查，失败EXR在6次调用中按预期拒绝；它不是纹理导入成功样本。
同文件两种解释的解码接近，sRGB过滤阶段显著更长，说明后续应重点验证保持线性光语义的过滤实现；尚无具体热函数采样，不能断言某个pow调用就是根因。
真实4K样本的估算644–669MiB超过普通256MiB额度，按现有调度规则会独占；单worker probe没有验证提高并发的收益或内存安全边界。
4K sRGB preview单次总wall范围2918.71–5466.49ms，只有3次且有波动。数据用于定位成本，不是稳定吞吐、Release或整场景性能收益。
两次hash与解码在没有Editor竞争的环境测量，不直接回填本机209s/457s基线。完整raw样本、范围、二进制/源码hash在 `PS16-03/analysis.json`。
第一小步到此完成，下一步按计划做无录制单变量对照；当前不改变过滤、预算与源质量。

## 无录制与轻量采样对照：预览速度

用户明确跳过重建完整录制组，并将关注点收窄到预览就绪，后台升级不再等待。旧209.068s使用的Engine DLL不同，
保留为本机历史参考，不将新旧差值全部归因于录制。
新证据 `PS16-04/comparison.json` 中 `nr/light` 的 Editor、Engine、Plugin、Blender、源、add-on和EngineConfig一致，均无协议录制。
预览就绪首次观测分别197.968s和198.461s，差+0.493s；两组仅各一次，不足以推导统计稳定性。
按预览前缀统计，RPC wall中位数从68.738ms到58.660ms，最大值分别3269.198ms、4481.255ms，预览就绪没有随日志成本下降而明显改善。
Blender generation分别106.862s和83.821s，说明生产者时间变化也不直接映射为整条预览临界路径变化。
轻量日志保留1条RPC记录、request_id与891条timing样本一致，checkpoint每5秒和结束写入；默认模式保持原累计日志行为。
两组源与依赖未变、进程exit0、共享配置恢复，D3D error0；84个预览纹理失败仍明确保留，不作完整源质量通过。
`light` 在preview_ready结束时仍有292个后台升级，正常收尾取消，不等待原图；生产后台机制未改变。
因此当前优先级应回到预览CPU准备、保留sRGB语义的过滤与有界调度，而非继续优化测试日志或等待后台质量。20s目标仍未达到。

## 源码索引

- `Engine/Src/Assets/TextureImporter.cpp`：DecodeExternalPreview、EstimateExternalDecodeMemory、InitializeWicFactory。
- `Engine/Src/Assets/AssetLoader.cpp`：Request/Query/Cancel/ReleaseExternalTexturePrepare、DispatchExternal、CollectExternal。
- `Plugins/BlenderLiveLink/Src/LiveLinkPreview.cpp`：TickPreviewTextures、RebindRefinedTexture、HasUnfinishedRefinement。
- `Plugins/BlenderLiveLink/Src/LiveLinkPersistence.cpp`：PersistenceStatusJson、SaveAssets。
- `Test/TextureExternalPreviewSmoke.cpp`、`Test/ExternalTexturePrepareSmoke.cpp`、`Test/BlenderLinkValidation/progressive_texture_observer.py`。
- `Test/TexturePrepareProbe.cpp`：独立 CPU worker 与 inclusive 分阶段诊断输出。
