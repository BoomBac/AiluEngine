# 恢复 Deferred Lighting 的硬件模板剔除

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-26 |
| 范围 | GPU / Deferred Lighting / RenderGraph / DX12 |
| 证据等级 | 源码、Debug 编译链接、RHI CPU/GPU smoke、BoomBac 原生 A/B；CY GTX1050 复验推进 |
| 状态 | 本地 master 已实现且同步 BoomBac；Debug Editor 实机通过，未提交/推送 |

## 问题与背景

天空随后由 SkyPass 绘制，然而此前 Deferred Lighting 的全屏 PS 已对所有像素读取 GBuffer、深度、环境贴图并运行光照。天空区域中的工作随后被覆盖。GTX 1050 的实际 832×512 视图中，Deferred 共执行 425,984 次 PS invocation。昨晚的隔离 shader early-out 未减少 invocation 数，却使 native 滚动 Deferred P50 从 5.0734 ms 降为 1.9193 ms，恢复原版的 P50 是 5.1270 ms。这个实验说明最值得优化的是被覆盖的背景计算，而不是随意降低光照质量。

## 根因

Git 历史 bb426b1e（2025-08-12）引入 RDG 路径时只绑定颜色 RT，而旧 Execute 路径同时绑定 DSV。da907319（2026-11-03 RHI 重构）又删去了 deferred_lighting.hlsl 的 Stencil Ref:0 / NotEqual。当前标准 GBuffer、Foliage、Terrain 写入非零 stencil，SkyPass 仍以 Ref:0 / Equal 绘制背景，因此问题并不是标记本身失效，而是光照阶段不再使用它。

## 方案与原理

1. RDG 的 kReadDSV 是读访问，不产生逻辑新版本。与 kReadSRV 组合时映射到 DepthRead | AllShaderResource，和可写 kDSV（DepthWrite）明确区分。
2. TextureViewDesc 以 read-only 属性区分 DSV 缓存键，DX12 创建 READ_ONLY_DEPTH、READ_ONLY_STENCIL 标记的 DSV。上层命令明确绑定只读深度附件，不清除深度/模板；同时允许光照 PS 读取原深度 SRV。
3. 使用与旧 PS 完全相同的额外 shader pass，Stencil Ref:0 / NotEqual / Keep、ZWrite Off。三个 stencil op 都 Keep 时，原生写掩码设为 0。硬件模板测试应在 PS 前拒绝背景 samples，减少昂贵的指令和纹理采样，不需要改变任何 PBR 数学。
4. 对正常 Lit Camera 且计划绘制有效天空、已知 opaque GBuffer shader 确认写 stencil 非零、实际 depth 格式有 stencil 的情况使用新路径。其他视图（无天空、自定义背景、探针、wireframe、未知材质、不就绪 shader）保留原全屏路径。模板路径颜色先清黑，保证未写区域初始化，绝不清深度/模板；随后天空绘制负责填充背景。

## 权衡与验收

保留 fallback 比无条件跳过 depth==kZFar 更稳健，特别是相机背景覆盖和缺失天空，且不需要额外全屏纹理，也不增加 Compute Pass。额外 PSO 和一次颜色 clear 有成本。应检查所有 GBuffer writer 和最早 HDR consumer：仅最终 ToneMapping 的 A/B 相似并不足以保证无中间语义变化。冷启动 PSO 失败、天空不可用、透射/SSR/FogCompose、几何轮廓和多视图仍需实机验证。

已有隔离 Release 中的 shader early-out 证明了背景成本，但不是此次硬件 stencil 的实测收益；两个版本必须分开记录。云的局部内存 A/B 在同一机器减少超过 99.99% local-store 事务，却只省约 0.08 ms，说明计数器用于定位，最终是否合入需以真实耗时与正确性为依据。

本轮：RHI 公共头隔离检查 17 roots / 19 headers / 30 seams / 0 errors；RhiCommandTypesSmoke 171 checks / 0 failures。Debug 构建输出位于 F:\AiluEngine\TestArtifacts\DeferredStencil_20261226\debug-build.log，尚未完整链接。F 盘空间不足主动停止，首次 CY 构建未完成；以下追加 BoomBac 主干实机结果。

## 源码入口

- Engine/Inc/Render/CoreType.h: EResourceUsage::kReadDSV
- Engine/Src/Render/RenderGraph/RenderGraph.cpp: TryUsageToResourceState
- Engine/Inc/RHI/Types/TextureView.h: TextureViewDesc
- Engine/Src/RHI/DX12/D3DTextureView.cpp: BuildTextureViewDesc / TargetCPUHandle
- Engine/Src/Render/CommandBuffer.cpp: SetRenderTargetReadOnlyDepth
- Engine/Src/Render/Features/CommonPasses.cpp: DeferredLightingPass / SkyPass
- Engine/Res/Shaders/hlsl/deferred_lighting.hlsl: deferred_lighting_stencil
- Test/RhiCommandTypesSmoke.cpp / Test/RhiViewDx12Smoke.cpp / Test/RhiRenderGraphValidation.h

## 主干实机补充（BoomBac / RTX 5070）

CY F 盘不足停在链接前后，同一批源文件确认 OneDrive 同步至 BoomBac 后使用 build-debug 完成 Engine、Editor 编译链接。以环境变量 AILU_DEFERRED_STENCIL=0 禁用优化进行同一二进制 A/B，默认开启。每档 8 个原生 GPU rolling timing 样本，场景与二进制哈希一致；SceneView 800×450，捕获 Game Camera 原生 HDR 960×540。以下数值为 DeferredLightingPass 的滚动时间中位数，不是 Present 或整帧 FPS。

| 场景 | 原版 ms | 模板 ms | 说明 |
|---|---:|---:|---|
| Backlight 天空开启 | 0.885655 | 0.479471 | -45.86%，模板路径 HDR 50% 精确零值，SkyPass 后天空补齐 |
| Backlight 天空关闭 | 0.886600 | 0.892365 | fallback，差异约 0.65%，不是优化收益 |
| Siheyuan 双视图 | 0.940087 | 0.268161 | Game Camera 背景占比较高，不能描述成满屏几何节省 71% |

Game Camera 的同一色彩变换（原生 R11G11B10 ToneMapping 到 sRGB）Backlight 天空开启 RGB MAE 0.2564/255、P99=3，天空关闭 MAE 0.2748/255、P99=3；SceneView 四合院实际近景 MAE 1.2952/255、P99=15，目视无几何消失。Backlight DrawSkyBox HDR MAE 0.000845。四合院近景截图和 Game Camera 原生 Pass 不是同一视角，独立记录。所有 4 个 arm 的 RPC/抓图完成，原场景 SHA 不变，源代码保持主干默认路径。未主张逐像素完全相同；自动曝光/TAA/时序变化仍存在采样差异。后台测试退出由脚本结束本次专用进程，非正常退出验收。

新增只读 DSV 描述、hash、访问及 Load/Store validation 由 RhiCommandTypesSmoke 171/171 通过；RhiViewDx12Smoke 81 checks/0 failures、19 GPU cases、GBV debug_errors=0，四种深度格式的 read-only DSV flags 已实际验证。RhiValidation 目标因之前 EnvironmentSystem::Update 新签名不一致修复两处旧测试调用（frame_index=0）后成功链接，但 RG-CONTRACT 两次启动超时，不能宣称独立 RG-CONTRACT 测试通过。实际 Editor 的 RDG 组合读访问与 DSV/SRV 同时绑定已成功渲染，4 个 arm 未发现 D3D12 error severity 或 PSO unavailable。

冷/暖启动另外暴露 256 容量的 Shader 编译通知队列被新增变体推动超过上限，初始两次试验丢弃。没有扩大队列：RenderDefaults 在现有渲染 shader 列表与 editor/debug 列表之间安全处理已完成通知，EngineRuntime 在默认资源完成后、Gizmo/UI 开始前处理后续批次，保留 Renderer 现有边界。最终启动实测先处理 242、再 25 个通知，随后 Renderer 批次 28，四个有效 arm 无容量溢出。变体的字节码仍走现有 shader artifact 机制。

原生 GPU 捕获 PIX 请求被接受但 offscreen 没产出 wpix，不能宣称本轮新路径的 PS invocation 数实测；CY 用户已授权仅清理既有独立 profiling 编译中间目录，待 GTX1050 复验真正硬件计数。Vulkan、相机背景覆盖/Shader PSO 不可用的实机 case、反向 Z 切换以及完整所有材质/视图的覆盖仍未逐项实机证明。

相关可复现产物：F:\AiluEngine\TestArtifacts\DeferredStencil_BoomBac_20261226\Native_AB_summary.json、Backlight_GameCamera_NativeTone.png、Siheyuan_Comparison.png、debug-build.log、startup-batch-fix-build.log、ViewSmoke/result.json。诊断脚本为 native_stencil.py、summarize_ab.py。

## M4 云雾合成补充

使用已存在隔离场景 Batch_fog_m4_far.almap（M4 airlight/air-shadow/surface-shadow 均启用），不改变场景文件。RTX 5070 的同一 Debug 二进制 8 个 rolling 样本：旧 Deferred 0.88044 ms，模板候选 0.47397 ms（-46.17%）。实际 960×540 AtmosphereTransport_Compose HDR MAE 0.000854、P99 0.015625；最终 Game Camera ToneMapping 转 sRGB8 MAE 0.2293/255，P99 3。两臂实际 Pass 捕获完成，原始场景哈希一致，未发现 GPU error severity / shader notification overflow / PSO unavailable。注意运行时设置 M4 property 的尝试被现有反射系统拒绝，废弃该臂，使用已保存 M4 隔离场景进行两次实际验收。图像 M4_GameCamera_Tone_AB.png 及两臂原生 Pass 数据在同一测试产物目录。

## CY GTX1050 Debug / PIX 实测补充（2026-12-26）

用户仅授权删除独立 Release profiling 中间目录 F:\AiluEngine\build\release-gpu-pass；核对绝对路径及无重解析点后，实际释放 4.720 GiB，保留其他源码、正式 Release 和既有抓帧。在 CY 验证 OneDrive 同步源码后，使用 build-debug 增量构建 Editor（2m07s，最低 F 约 5.83 GiB），两组使用同一 Editor/Engine_d.dll 和隔离 Engine/Res、Project、EditorUser。未修改原场景；原场景与测试 fixture SHA256 均为 8104C8D40B591A1EA32186FF634970D072FAD97416452CC47F2E0E53CEEDA9A1。Editor 隐藏窗口原生 DX12 路径，非 offscreen 替代设备。832×512，SceneView 位置 (3600,300,1600)m，pitch -10°、yaw 0°、VerticalFov 71.507774°，get_scene_camera 两组均实际回读一致。

| 原生 GPU rolling median | A 全屏 PS (AILU_DEFERRED_STENCIL=0) | B 硬件 stencil (=1) | 变化 |
|---|---:|---:|---:|
| SkyOn DeferredLightingPass (16 样本/组) | 8.18283 ms | 3.34207 ms | -59.16% |
| SkyOff DeferredLightingPass (12 样本/组) | 8.10193 ms | 8.00822 ms | -1.16%（fallback） |
| SkyOn VolumetricClouds_Compute | 8.57462 ms | 9.26050 ms | 不能归因于 stencil |
| SkyOn SolarAtlas | 0.72106 ms | 0.74638 ms | 独立计时 |
| SkyOn DrawSkyBox | 0.17192 ms | 0.19652 ms | 独立计时 |

以上为 Debug 的真实 native pass timings；不与昨晚 Release 的 5.073/1.919ms 混用，不推算整帧 FPS。云等其他 pass 受运行波动影响，不能用差值声称 stencil 导致其回归。

两组实际 PIX GPU Capture（62,430,468 B、63,260,027 B）均落盘，PIX 2507.11 replay 成功。在 Debug PIX 标记未启用的情况下，用 fullscreen draw 的 VS Invocations=3 和实际 RTV0 原生资源验证身份，而不仅是按 draw 顺序猜测；两组 RTV0 R11G11B10_FLOAT、832×512 与各自 On_Deferred 原生 DDS 进行同一显示变换的 RGB MAE 分别 0.08927/255、0.11057/255，证据一致。D3D PS invocations 与 NVIDIA gpu__fs_invocations 同值：

| PIX replay | A Global ID 88 | B Global ID 89 | 变化 |
|---|---:|---:|---:|
| PS Invocations | 425984 | 157241 | -63.0876% |
| NVIDIA gpu__fs_invocations | 425984 | 157241 | -63.0876% |
| EOP-to-EOP Duration | 11.502848 ms | 4.367456 ms | -62.03%（仅单次 replay，非 native median） |

B 的同一视图 SurfacePrimitive 原生 R32_UINT 的零值背景 ROI 为 267953/425984（62.90%），非零几何 ROI 158031 像素；这是几何 ID 背景分类，**不是**直接读取 stencil/depth 值。Deferred 中 B 背景线性均值为 0，A 为 0.000177978，几何 ROI 显示 RGB MAE 0.18180/255；SkyPass 合成后全图 MAE 0.19569/255，ToneMapping 最终全图 0.30147/255、P99=3。SkyOff 属性实际回读 false 两组走 fallback，最终 Tone MAE 0.25502/255、P99=3。说明硬件真正拒绝约 63% PS 调用且最终观感一致；不同帧 TAA/时间和 rolling 统计不要求逐位相同。A 的可选 depth PNG 捕获因该原生格式不支持图像编码失败，未据此宣称直接深度/stencil 掩码证据。使用 B 原生 SurfacePrimitive 补充 ROI，其他原生 Deferred、DrawSkyBox、ToneMapping 全部 completed。两组进程正常 exit 0，日志未出现 D3D12 error、PSO unavailable 或 shader compile notification overflow。没有关闭用户程序。

产物皆在 F:\AiluEngine\TestArtifacts\DeferredStencil_CYResume_20261226：
- DeferredStencil_CY_NativeComparison.png（5 组原生 Pass A/B、同色彩变换）
- DeferredStencil_CY_NativeTimings.csv、DeferredStencil_CY_Result.json
- A_MaskOff / B_MaskOn 的 native-receipt.json、实际 .wpix、PIX_invocations.csv、PIX_candidates.csv、PIX_RTV_88/89.dds
- build-receipt.json、fixture-receipt.json、run_case_cy.ps1、native_stencil_cy.py、replay_stencil_cy.ps1、analyze_stencil_cy.py

本轮仅 CY Backlight 标准天空开启/关闭、Debug native DX12 和实际 PIX replay；未做 CY Release 重编、Vulkan、所有材质/PSO 异常路径、第二个视图、其它场景或直接原始 stencil 读回。BoomBac 的四合院/M4/RHI GPU validation 证据保留在上一节。