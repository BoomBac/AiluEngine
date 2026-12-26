# Snow Surface Crystal V3：柔化雪床与独立冰晶高光

2026-12-25 / BoomBac / RTX 5070 / DX12 / Debug / native offscreen Editor，1280×720。

## 目标与诊断

反馈：“雪很粗糙，没有晶莹的质感”。V2 只在少量固定空间格将整片 GGX alpha 压至 .14，仍以较强同一法线参与镜面及局部 diffuse；真实冰 F0≈.018，不应靠提高白色发光、整体降低 roughness 或补亮制造效果。V3 分离雪床和晶面，不做积雪、VFX、完整随机游走 BSSRDF 或新的 Compute Pass。

第一候选 A 将整块晶面 diffuse 和 specular 一同旋转：峰值 HDR 从 V2 5.87 到 33，但产生 3.30% 的 >2/255 暗斑。拒绝 A，因其观感类似细黑孔，且不代表共享的雪内光学输运。

## B：连续雪床与有界晶面

- 雪床宽 GGX alpha≈.7–.86（保留原分布），连续归一化 Chandrasekhar H 半空间漫射，沿原雪纹理尺度 4mm footprint 平均法线及柔化原法线。对照 .20/.35/.60 法线强度，选 .35 保留细纹理同时降低粗糙观感，.20 可供更细粉雪。
- UV 物理标定沿用一周期 .512m；晶面格 1.6mm（少量晶粒小面簇，不是全部雪晶），1/4 格子有局部圆形覆盖，晶面斜率由固定格哈希确定，最大 .24，约13.5度；真实冰 IOR 1.31 → F0 .018。窄瓣 alpha=.03。以 .25 最大面积和 footprint 边缘积分形成连续权重 w，两个界面反射及透射预算作 [1−w,w] 凸组合。共同 H substrate 不随晶面独立法线旋转，因此不再制造整块漫射黑点。无 emissive、无时间变化哈希。
- 当 footprint 从 .25–.75 晶格增大，晶面平滑退回宽 GGX。该简化是保守的面积混合与远处平均近似，不是完整统计 NDF；物体/世界尺度须按原 UV 标定，而且仍有真正亚像素信息丢失。
- Native 实际绑定的 DDS LUT Y 轴修正维持 V2 snow-only 逻辑。1,048,576点确定性 Hammersley GGX 积分及Gauss–Legendre H积分，66组同轴（alpha .03、.045、.14、.68、.79、.86）白炉范围 .8127–.9226；alpha=.03 的 LUT spec 误差最大 .0021。162 组共同 substrate、facet ±13.5度且方位/入射角跨域积分，反射范围 .51362–.92253，无越过1。未声称严格互易性、跨面BSSRDF或RT BSDF；Area LTC 与 SH/GI 保持近似。
- 共享 GBuffer3.a [64,128) 1024 个 FP16 码，F0 5bit / 局部面积5bit，F0步长.002。V3 GBuffer0 是共享基底法线，GBuffer2.rg 晶面法线，B/A不使用，GBuffer1.a perceptual roughness。V2原标签和法线语义不变，普通/foliage 不变。SSR resolve 的宽瓣乘(1−w)，窄瓣环境 IBL，无晶粒 SSR；实际SSR通过。

## 隔离 GPU 实机 A/B

固定曝光、相机、太阳与纹理不变；物面低太阳/斜视镜面条件 (太阳仰角25°、相机俯角25°，仅评估局部固定ROI)。同曝光 Native DirectHDR 和 ToneMapping，另外真实 `render.capture_view` 确认最终可见效果。

| 指标 | 原 V2 | B V3 | 备注 |
|---|---:|---:|---|
| 镜面区 HDR 最大 luma | 5.87 | 32.0 | 同曝光，光学方向对齐 |
| ROI HDR 均值 | 1.08458 | 1.09289 | V3比自身关晶面 +.87%，不靠整体增亮 |
| V3晶面开关的 >2/255 暗斑像素 | A 首候选3.30% | B .00315% | 修正共享漫射，避免黑孔 |
| V3自身晶面开关 >2/255 亮像素 | — | .502% | Native ToneMapping，显示管线压缩高亮，非HDR峰值比例 |
| 曲面终止线选定ROI 原生 CameraView 梯度 | 6.3048 | 4.2984 | 降31.8%，仍非真实穿过遮挡边缘的光输运 |
| 6步0.5mm 运动平面投影重对齐 RGB MAE | — | .07886/255 | 静态相邻 .02156/255，未测试高速连续运动 |
| 2.4m远距 V3晶面非零权重比例 | — | 0.0 | 800725有效雪像素全部回归宽GGX |
| 太阳角改为45°时 HDR 峰值 | 3.06 | 8.36 | 窄反射变化，与观察方向一致 |

纯纹理天空（kTexture，零方向光）阴天对照不出现假的发光晶点。早期错误 sky enum kHDRI 产生黑色画面，该组废弃，修正后两组真实抓帧成功。全部比较以受控光照，不修改用户工程/场景。Native CameraView 原始PNG与同位局部裁切图保留于 Evidence。

## Variant 与交付

隔离 B 首保留同一个 AL_SNOW_OPTICS 动态分支时 V2-only Geometry+Lighting 从1.9702升至2.0935ms（+0.1233ms），不接受旧雪退化。因此最终使用互斥 `AL_SNOW_GLINT` variant；每视口按同一 opaque cull list 选择普通/V2/V3优先级。GLINT解码V2与V3混用；V2-only原语义，普通与V2的三个PS DXIL均和同一时点原主干逐字节相同。C++仅 CommonPasses.cpp 增量编译与 Engine/Editor 链接通过（build-debug exit0）。DXC12个对照像素shader plus SSR四kernel/resolve/forward preview，共18项通过。新资产 `engine://Materials/Snow/SnowSurfaceCrystal.alasset` GUID `5f8c569a-82b1-4f6f-a9db-be9ce5d22332`，原V2预设不修改。

新参数 Snow Normal Strength 0–1，默认 .58333（基于已经衰减到.60的原纹理约.35），Snow Crystal Strength 0–1；Snow Optics=0回到StandardLit，V3关键词仅本资产。现有用户材质保持原版本。未新增RT、pass、Compute。未提交推送，没有Computer Use、GUI鼠标键盘、焦点抢占。

参考：Chermain 等归一化 glint NDF，《Procedural Physically based BRDF for Real-Time Rendering of Glints》<https://xavierchermain.github.io/real_time_glint/>；多尺度正常分布过滤 <https://xavierchermain.github.io/glint_anti_aliasing/>；Heitz GGX masking-shadowing，实时 NDF footprint 过滤 <https://www.jcgt.org/published/0010/02/02/>。本实现不是完整复现论文，而是使用原引擎 GGX 的较轻面积混合。

原始证据 F:/AiluEngine/TestArtifacts/SnowSurfaceOpticsV3_20261225/（Runs, Evidence, V3B_metrics.json, V3B_dynamic.json, V3B_mixed_white_furnace.json, DXCSpecialized, build-debug.log）。

## 最终主干验证

### 工程启动问题及修复

专用第三 variant 暴露了既有启动队列容量问题（SSRResolve asset load overflow）。不能将首轮仅运行 SSR Trace 的结果当成完整 SSR。只在 Renderer 构造入口使用现有 GraphicsContext::ProcessPendingShaderUpdates() 安全 submission-pause Main 边界，初始 RenderDefaults 通知排空后再加载 features，保留 256 上限和原每帧逻辑。再次增量编译 Renderer.cpp / link Debug exit0；独立记录 2026-12-25-shader-notification-startup-drain.md。

新项目 Library 无历史 artifact 的首次启动与最终后续共7次独立后台 Editor RPC 全0，均处理 238+28 条通知，队列溢出0。实际 SSR_Trace .01485ms、SSR_Resolve .01794ms；热切换回V3后再次启用 SSR，Trace .01589ms/Resolve .01787ms。首轮发生溢出的7次仅保留作缺陷证据，不计完整SSR通过。原生 Shader Artifact 通过实际 Editor 加载，非仅DXC推断。

### 最终实际GPU
 
同一4m plane 的原生预设复制品使用 UV Scale=(7.8125,7.8125) 校准，两者均来自真实引擎资产，不改变原资产默认 UV=1.953125（一米网格）。若任意放大至4m仍不校准，晶粒实际放大4倍；不能将该镜头当物理同尺度对照。

| 模式 | Geometry+Deferred Lighting (ms) | 条件 |
|---|---:|---|
| 普通白 PBR | 1.56690 | 11 GPU样本中位 |
| V2 | 1.86018 | 同相机、同UV，11样本中位 |
| V3 | 1.93428 | 同相机、同UV，11样本中位 |
| 同一Editor热切换 V2 | 1.83951 | 7样本中位 |
| 同一Editor热切换 普通白 | 1.50687 | 7样本中位 |
| 同一Editor热切换 V3 | 1.93384 | 7样本中位 |

V3 对 V2 成本 +0.0741ms，热切换同进程 +0.0943ms。专用 variant 解决旧V2额外成本；原时点 V2 1.9702ms 对最终 1.8602ms 只说明此次采样未见回退，不能把负差量解释成算法提速。原普通/V2三组主要PS精确DXIL一致。V2 对原主干同位最终显示 RGB MAE .13261/255，V3 对隔离 B 候选 .09637/255；各会话原始 GBuffer 未全字节相同，不声明像素级完全一致。

最终满屏 921600 V3 pixels 标签82..83，F0 .018精确，晶面 payload非零93685像素（10.17%），全帧平均面积 .01551，远距为0。同视口 V2和V3各460800像素，正确标签并可见；同一 Editor 将已校准V3→V2→普通白→V3，所有921600 pixels 标签对应82..83→2.57617→.039978→82..83。独立分离相机A雪→B白→A雪均完成，返回相机A CameraView MAE .18360/255；新资产原生asset.preview完成。非两个同时可见GUI窗口，未测试高速连续运动、硬件确切 instance count、Vulkan、RT/GI完整雪BSDF及其他GPU。

最终输出 Evidence/Mainline_V2_V3_Final.png 与 SnowCrystalV3_Final_Metrics.json。完整原生验证位于 ColdValidation/Runs；旧V2资产不替换，用户原工程/场景无写入；无提交推送、无Computer Use。 
