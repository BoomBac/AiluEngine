# DWAA EXR 预览失败与解码工作集

## 问题与根因

The Shed 快速预览最近一次 `PE16-n01` 在 18.172795s 首次观察到 preview_ready，但其中 84 张纹理失败，不能作为完整纹理就绪验收。
逐个检查失败源头部，84 张全部 compression=8（DWAA），单部件扫描线、HALF、1×1 sampling；79 张 1024²、4 张 2048²、1 张 4096²。
79 张 RGB，5 张 RGBA。编码文件总计 131,356,823 字节。

原 TinyEXR 头部解析仅接受 NONE/RLE/ZIPS/ZIP/PIZ 等压缩，DWAA 直接返回 Unknown compression type。
EstimateExternalDecodeMemory 因共用此解析而拒绝；上层将不支持与超出 2GiB 的错误合并报告，容易误判成资源量问题。
实际失败发生在解码和缩图之前，与这批图片的缩图分辨率无关。

## 方案与原理

生产路径改用固定版本 OpenEXR 3.3.5，CMake 同时固定 Imath/libdeflate 的版本与 SHA256，静态链接，不依赖用户 Blender 安装。
文件通过 filesystem 宽路径 ifstream/StdIFStream 打开。头部准入与解码使用同一个校验函数，拒绝 multipart/deep、subsampling、
非法尺寸/通道组合。保留 flat tiled、任意单通道复制 RGBA、RGB 缺 alpha 时取 1；UINT 正确数值转换到浮点。

FLOAT Slice 直接写入 DirectXTex RGBA32F ScratchImage，Slice::Make 处理非零/负 dataWindow。
避免原 TinyEXR 的整图 float 缓冲到 ScratchImage 再复制，也不经半精度 RgbaInputFile 造成 FLOAT 再量化。
原路径额外存活一份 16B/pixel RGBA；本改动从数据流移除该副本，属于静态分析收益，尚非实测进程峰值下降。
OpenEXR 内部仍有 chunk/解压 scratch，不能把这 16B/pixel 当作进程 private memory 的精确差额。

每文件 numThreads=0，复用现有 AssetLoader worker 并发，避免内外线程池叠加；库线程安全功能仍开启。
原有 EXR 64B/source pixel 等保守估算、并发上限、预览额度和独占 2GiB 门槛保持。
Debug codec 与既有 DirectXTex 一样使用优化编译、保留 Debug CRT，避免 codec 的 Debug 解释成本主导同步。

## 权衡与验证

增加可复现的静态第三方构建依赖与首次下载/构建成本，替代不完整的压缩格式支持；不修改 Engine/Ext。
已有 DDC 可能保存旧 decoder 结果，因此纹理 importer version 2→3，artifact 布局及资产 schema 不变。
预览仍先全尺寸解码再缩图，不是按需 mip streaming，也不是任意压缩源的硬内存上界。

最终定向 Debug 构建通过 Engine/Editor/AiluBlenderLiveLink 和三个纹理回归目标。首次接入暴露 Imath 写全局
CMAKE_DEBUG_POSTFIX 缓存导致 Engine_d 被再加后缀，已在依赖作用域保存/恢复该缓存；本次生成的污染键清除后增量构建。
不依赖错误命名 DLL 或旧 DLL 通过验收。最终 Engine/Editor/Test 部署 DLL SHA256 一致：
`c58cafcd98b5b722a4df532101115fd15071bf6611d45b157bf73d83f80f7fde`。

`ExrPreviewFix_20261216_01/cpu-exr-02/summary.json`：118 cases、5303 checks、0 failures，包含实际 84 张图。
原图 base 全像素对独立 OpenEXR framebuffer oracle；512px 尺寸、线性浮点、mip 和有限值通过；已知常量检查 HDR/负值/alpha。
另四图并发 preview 通过。既有 TextureExternalDecodeSmoke101、TextureExternalPreviewSmoke310 checks 通过。
首次新测试因原生日志双 CR 行尾未读到路径而失败，修复解析后重跑；未改动源纹理或放宽 expected_count=84。

`F:/AiluEngine/TestArtifacts/EX16-n01/s/scene_0/summary.json` 原生 PASS、completion audit PASS：
The Shed，Debug，仓库 addon operator，timing-only/lightweight/preview-only，与上一 PE16-n01 相同计时范围。
首次 owner preview_ready 观测 **18.630750s**，preview_texture_failures=0、pending_materials=0；原图待升级378、failed=0，未等完成。
此前18.172795s缺84图，本次包含它们，不能把两者当成相同纹理工作量的优化前后收益。
此为单次就绪遥测，未做 GPU 像素捕获或稳定多轮性能验收；Full M4/原图完成/离线重开仍独立。
自有 Editor/Blender exit0、12项共享文件恢复、源blend与全部依赖不变、原生日志错误0。
完整审计：`F:/AiluEngine/TestArtifacts/ExrPreviewFix_20261216_01/verification.json`（8项 PASS），provenance.json 保留二进制/源码来源。
原 PE16-n01 的 84 个失败保留，不追溯改成通过。

## 本次18.63秒的耗时分布（既有日志分析，无新采集）

Blender diagnostics：生成13.391s，生成结束至sender drained0.625s；外层operator调用/收尾总14.097s。
外层result的generation_ms=14.095s围绕FullSync/operator计时，已含其内部drain，不应再加0.625s。
至首次owner preview_ready18.631s，外层Blender结束后约4.53s为Engine剩余预览/提交/观测尾部，含触发及轮询边界误差。
Blender、Engine和workers大量并行，不用总和画互斥占比饼图。

| 范围 | 累计inclusive wall | 解释 |
| --- | ---: | --- |
| Blender mesh_encode | 5.532s /1081次 | 几何编码；与实例链路有嵌套 |
| Blender instance_scan_merge | 5.560s | 包含static merge3.168s；28461实例合为49batch |
| Blender object_metadata | 1.760s | 包含evaluated_mesh部分，后者累计1.698s |
| Blender mesh_evaluation | 0.769s | 不与evaluated_mesh机械相加 |
| Blender material_export /World | 0.157s /0.122s | 当前非主要producer成本 |
| Engine application.render_frame | 7.645s /714次 | RenderPipeline调用elapsed，非GPU耗时或CPU采样时间 |
| Engine preview_texture_tick | 4.594s /696次 | 结果消费、建资源/发布/绑定等；含部分下级scope |
| Engine Apply外层 | 3.014s | 内层live_link.apply2.890s；不能算两遍 |
| Engine mesh_upsert | 2.319s /1121次 | 包含在Apply中，529个unique streams创建1.248s |
| Engine texture.create_from_artifact | 1.032s /378次 | 包含于纹理/应用链路，不额外加到总wall |
| Engine End /staged commit | 0.226s /0.190s | commit为End子范围 |
| Engine trim_residency | 0.016s | 已不是当前重点 |

376个worker累计35.743s：source_decode22.267s（62.3%）、resize8.326s（23.3%）、mips2.783s（7.8%）、pack0.929s（2.6%）。
它们为跨任务inclusive elapsed之和，不是35.7秒的串行延迟，也不是35.7秒CPU时间。
准入等待80.409s、完成后等待owner消费6.149s、pool等待0.014s，均跨项重叠；不要把80s与18.63s相加。

末尾WoodenTable_03_metallic_4k.exr总10.211s，其中准入9.878s，其余0.333s；
WoodenTable_03_nor_gl_4k.exr总10.068s，其中准入9.490s，其余0.579s。其余部分含worker和owner等待，不能称纯decode。
14.11s时仍有48个待绑定材质，17.22s时仅余1个，但一个worker占约1057MiB独占估算；18.36s待绑定与在途归零。
源码BlenderLiveLinkPlugin::Tick明确在PreviewMaterialsPending时延期FullSyncEnd，日志End等待4.109s与此尾部一致，
不是单条End执行4秒（其Apply仅0.226s）。

纯send syscall累计0.422s，sender末尾drain0.625s；socket partial-write在途累计5.444s包含间隙，不可当纯带宽传输。
sender容量等待0、receiver容量等待0、overflow0；现有证据不支持优先放大网络队列。

后续候选仅为分析，未实施：优先验证大EXR实际工作集与准入顺序，避免重任务拖尾；再看Blender几何编码/实例遍历，
以及owner纹理发布和RenderPipeline调用热点。现有summary不能细分7.64s中的CPU、render-thread或GPU等待，需单独栈/时序证据。
详细机器可读表：`F:/AiluEngine/TestArtifacts/ExrPreviewFix_20261216_01/timing-analysis.json`。

## 可迁移经验与源码

头部估算必须理解实际 codec 能力；统一错误字符串不能替代逐层根因检查。缩图尺寸小不代表源解码工作集小。
将 codec 输出直接映射到最终 CPU artifact 的上游图像，可消除不必要整图副本，但仍需把 codec scratch 计入调度。

- `Engine/Src/Assets/TextureImporter.cpp`：ReadExrHeader、LoadExr、EstimateExternalDecodeMemory。
- `Scripts/cmake/OpenEXR.cmake`：固定源码、静态依赖与编译策略。
- `Engine/Inc/Assets/AssetArtifact.h`：kTextureImporterVersion。
- `Test/TextureExrDecodeSmoke.cpp`：压缩/数据布局边界和真实 84 图回归。
