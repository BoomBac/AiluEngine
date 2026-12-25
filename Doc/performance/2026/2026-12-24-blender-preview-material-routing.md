# 快速预览的通道路由、UV 变换与透明发光

## 问题与背景

The Shed 快速预览需要在 20 秒内先提供低分辨率纹理，原图继续后台补齐。此前 preview exporter 提前返回，绕过完整材质路径中的二维表达式规划：ARM 的 roughness G、metallic B 都变成原图 R，砖墙 Mapping 的缩放也未传入。灰尘的 Add(Emission, Transparent) 则退化为普通不透明材质，并读取已被节点链接覆盖的 Strength 默认值，产生大量白色实体颗粒。

## 根因与分析

源节点图、导出字段和消费 shader 必须一起核查：原图路径正确并不代表通道或坐标语义正确。直接为每个标量通道生成整图可以恢复部分语义，但会重新引入图片读取、分配、转换和编码成本。灰尘强度还包含视角相关 Fresnel，二维烘焙不能保留这一依赖。

## 实现与性能原理

预览沿现有图遍历查找实际图片与 group 实例上下文，通过现有二维规划器证明有限的乘法表达式。满足条件时保留原文件，发送每个 slot 的 UV scale/offset、标量通道和常量乘数。UV 翻转使用共轭变换 `(sx, sy, ox, 1-sy-oy)`。标准 shader 的同一次纹理采样后选择 RGBA 或 RGB luminance；两个 uint 使用原 constant buffer 的 padding，布局仍为 256 字节。这一机制避免按通道复制和编码纹理，不增加额外纹理读取。

灰尘仅识别受限且可证明的白色 Transparent 加 Emission 图，包括两端 EASE 灰阶 ramp、Fresnel 和最多两个物体空间球形控制。控制矩阵随材质发送，在 pixel shader 内求值。专用 pass 使用加法 RGB、保留目标 alpha、关闭深度写入，不额外计算 PBR 或阴影。当前介质接口提供 RGB transmission，发光只乘透射率和一次 pre-exposure，避免重复添加背景介质散射。控制对象变化也进入材质 dirty dependency。

## 工程权衡

这是有限表达式路由，不是通用 Blender 节点编译器。非零偏置等未支持表达式仍明确报告预览近似；标量色彩管理图像的 data 采样也单独标明，Non-Color ARM 是本次精确目标。UDIM 保留原先首 tile 预览限制。无法证明的 Emission + Transparent 图显式拒绝，避免静默退化为不透明默认强度。握手分别声明 UV、scalar channel 和 preview emission 能力，版本能力不匹配时预览在开始前报错。

## 效果与验证

2026-12-24 恢复执行时，相关实现已在当前 HEAD，旧测试产物不在本机。当前 Debug 构建通过 Editor、AiluBlenderLiveLink、BlenderLiveLinkReuseSmoke 和 SamplerSmoke；接收协议 CPU 回归 174 项、表达式 CPU 回归 117 项通过。Sampler GPU 与五组栅格捕获数值分析通过；这只证明相应采样设施，不代替灰尘最终像素验证。

真实 Blender 5.0.1 producer 专项 38 项通过，含实际两种 dust、ARM G 乘常数/B、砖 UV、禁止图片 buffer 读取/新 PNG、旧 peer 显式拒绝及控制对象的 handler/轮询依赖。初次专项发现 Math Multiply 被旧找图路径丢弃，修复后才通过；失败产物保留。源 blend SHA 保持不变。产物分别为 `F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/` 和 `ShedPreviewFix_20261224_01/producer05/`。

安装副本已由 24 模块更新为 25 模块，源码/ZIP/安装副本逐文件一致，五项偏好文件 SHA 不变。发行包 SHA 为 `e22e503f61df90310b389c8e92c75b46074df1cea83803807234a3bcf07bf278`。

独立同条件计时均为新进程、实际安装 addon、visible Editor、gated first sync、timing-only/lightweight/preview-only。SHP24-t01 为 20.802427s，超过 20s；SHP24-t02 为 17.980918s，低于 20s。两次纹理失败/待绑定均为 0，378 项原图仍待后台补齐。两次的源、配置、当前二进制一致；文件系统缓存未控制。不将首轮超时删掉，也不从两次数据推出稳定性能或优化收益。时钟为 owner readiness 上界，不是首 GPU 像素。

第一轮 `render_frame` 累计 8.827s、最大单次 2.234s，第二轮为 6.977s、0.109s；`material_parse_bind` 累计 1.483s / 0.537s，worker 累计 34.774s / 34.885s 接近。首次使用/渲染及主线程停顿差异是后续线索，尚不能归因到某个 shader。上述阶段包含/并发，不能相加为 wall。

Shot_01 对照的 220 项真实包/当前材质/连续帧断言通过，旧 producer 的 26 项已知错误保留；同投影可见大块悬浮白色不透明颗粒消失。before 为旧原生包在最终引擎重放，after 为更新安装副本重新原生同步；两组先等 preview_ready，分别还有 331 / 289 项原图未补齐，不能视为严格固定 512 像素 benchmark。GBuffer 与 FinalBlit 各三帧连续且相机恢复，参考为有效 Eevee、1536×768、保留源 Filmic，FILE512 / UDIM原生。早期参考缺 UDIM 路径等失败也保留。

整体画面仍偏亮，墙面及部分高亮有差异；Filmic 尚不支持、首 UDIM tile 与其他节点/normal近似未扩展修复，不宣称完整视觉通过。最终恢复与 provenance 审计 19 项通过，源 blend/全部依赖/偏好不变，五轮自有进程正常退出，D3D native error 为 0。完整对照与证据：`F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/visual-report.md`、`verification.json`。完整 M4、稳定 20s 与全源外观保持 OPEN。

图像验收另发现 SceneView 不带导入 Blender Camera 的 X 投影翻转；为获取同一视角，Automation 暴露已有 `ReverseProjectionX` 的可选布尔控制并在捕获后恢复。普通相机遗漏参数时保持原值。这是对照设施修正，不是材质性能收益。

## 可迁移经验

将节点表达式拆成资源、坐标、通道和低成本参数，能够在保留语义的同时避免图像物化。先证明哪些运算可在当前 sampler 后执行，再决定是否生成新资产。对视角相关的表达式，保持运行时依赖通常比二维烘焙更合适；不能证明时应保留明确的失败或近似边界。

## 源码索引

- `Tools/Blender/ailu_live_link/material_sync.py`：`_PreviewTextureBinding`、`_ExportPreviewMaterial`。
- `Tools/Blender/ailu_live_link/preview_emission.py`：受限节点证明与 CPU 数值求值。
- `Tools/Blender/ailu_live_link/dirty_tracker.py`：控制对象依赖与轮询 signature。
- `Plugins/BlenderLiveLink/Inc/LiveLinkReuseCache.h`、`Src/LiveLinkSession.cpp`：wire 校验与材质参数应用。
- `Engine/Res/Shaders/hlsl/standard_lit_common.hlsli`、`blender_dust.hlsl`：GPU 通道选择和加法发光。
- `Test/BlenderPreviewRoutingSmoke.py`、`Test/BlenderLiveLinkReuseSmoke.cpp`、`Test/SamplerSmoke.cpp`：相应证据入口。
