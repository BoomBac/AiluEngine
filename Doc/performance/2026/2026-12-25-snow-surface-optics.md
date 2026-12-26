# Snow Surface Optics V2 — 独立雪材质的实时光学增强

2026-12-25 / BoomBac / RTX 5070 / DX12 / Debug / 1280×720

## 交付
- 新增可独立分配的 `engine://Materials/Snow/SnowSurfaceOptics.alasset`，GUID `d0780464-aa13-4558-91cf-92dea30fe067`。原 SnowSurface 资产 SHA256 `f26535ccc48c5f7f3bbb986bcdc1d04123e3108a3f83d8542d98bea9fe404491` 不变。
- `AL_SNOW_OPTICS` 专属材质关键词；Snow Optics=1、Snow Crystal Strength=1、Snow Diffuse Footprint MM=4；设 Optics=0 或使用原 SnowSurface 可回退。
- 不增加 RenderGraph pass、RT、Compute，不改积雪、天气、降雪粒子。全部 Editor 验证来自独立后台原生 RPC/离屏抓帧，无 Computer Use。
- 光学实现见 `Engine/Res/Shaders/hlsl/snow_surface_optics.hlsli`，材质/几何实现见 `standard_lit_common.hlsli`、`defered_standard_lit.hlsl`、`forwardlit.hlsl`，光照见 `lighting.hlsli`、`deferred_lighting.hlsl`，SSR 消费见 `Compute/ssr.hlsl`、`ssr_resolve.hlsl`。`Engine/Src/Render/Features/CommonPasses.cpp` 在每视口同一份 opaque cull list（Geometry 之前、instance 合批之前）按实际可见雪材质选择 Deferred variant，不依赖全局 scene 扫描。

## 光学模型及约束
使用各向同性 Chandrasekhar H 半空间反射函数替换 Lambert 漫反射，沿入射和出射方向分别留出 GGX Fresnel 方向反射预算，不增加白色发光或直接补亮。256 点 Gauss–Legendre 求积残差 8.5e-13；紧凑 H 近似相对误差最大 0.046%；纯 H 白炉积分 .999540–1.000222。完整雪材质的能量用资产真实 DDS LUT 校验：308 组积分在代表性 alpha=.14/.79 的白炉反射范围 .8255–.8652/.8500–.8595；125 组分离法线完整球面积分范围 .5326–.86685，未越过 1。微法线保持真实 GGX F0=.018，线性 albedo=.86。该模型是局部方向性半空间近似，不是跨表面 BSSRDF。

特别发现共享 BRDF DDS 粗糙度 Y 方向与常规查询相反。独立诊断详见 `2026-12-25-ibl-brdf-lut-uv-order.md`；实际原生 LUT capture 对 DDS 按原行序误差 .00237，按逆行误差 .15246。未修正查表的白炉在部分入射角超过 1 或在粗糙时异常变暗。Snow 专用查询使用 1-sqrt(alpha)，普通材质、普通 SSR 和 Water 路径此次不修改。该发现应独立审计、验收再做全局修复。

4mm 多尺度 diffuse normal：根据冰晶粒径、雪密度和各向异性给出可解释运输尺度，仅在正交纹理空间取 max(像素 footprint, 物理 footprint) 的局部过滤法线；specular 保持细法线。4/8/16mm 对照选 4mm，目的是保护肉眼可见微结构。它是 spatial normal filtering surrogate，不宣称真实横向光输运。晶粒采用稳定 UV 2.5mm lattice，少量更光滑的晶面，使用真实 GGX（alpha 最低 .14）、覆盖率与像素 footprint 远距退化；方向相关，无时间随机白点，无 Emissive，不宣称完整离散 NDF。

GBuffer3.a 雪标识 2+32F0，普通 [0,1] F0、负 foliage 独立；FP16 2.576171875 精确解码 .01800537109375。GBuffer1.a 仅雪标识编码 perceptual roughness，Deferred 平方还原，SSR 延续 perceptual，其他材质不变。GBuffer2 RG仅雪且非发光情况下编码过滤法线（八面体 1..254/255；0,0 表示无独立法线），B/A 为 0。专属路径不接受非零 emissive、metal 或 transmission；避免覆盖通用数据。位置离散使用 pixel Load。

## GPU 原生验收
最终 16 次独立后台 Editor 会话 RPC=0；1 次早期场景切换镜头严格检查拒绝抓帧（SceneView 持有前场景 pose），同 pose 重测通过。未对原运行窗口做任何交互。Shader Artifact 冷启动 101.68s、热启动 1.776s。DXC HLSL 2018 12/12：常规与 snow 三组像素、SSR 四组 compute、resolve、Forward preview；常规 Geometry/Forward/Deferred DXIL 逐字节一致。最终 build-debug Editor 构建退出 0。

| 同一镜头与曝光的真实捕获 | 原材质/基线 | Snow Optics 4mm | 备注 |
|---|---:|---:|---|
| 弯曲雪面 terminator 邻域 HDR luma gradient | .060093 | .0105547 | −82.4%；8mm=.0061597 |
| 弯曲雪面 ROI 平均 HDR luma | .233626 | .222910 | −4.6%，没有靠增亮柔化 |
| 独立平面投影 CSM 阴影 10–90% 宽度 (px) | 35.2070 | 35.1328 | 不产生跨 cast-shadow 边缘运输 |
| 同平面 shadow/lit HDR | .131037/1.338246 | .131002/1.342498 | 恒定 |
| 晶粒 macro 开/关右侧 RGB MAE (8-bit levels) | — | .09157 | >2 levels 像素 .398%，最大9 |
| 6 次 0.5mm 位移的右侧平面重投影后 MAE | — | .069815 | 不是连续快速运动测试 |

全雪画面 921600 pixels 均为正确雪 tag；payload RG 有效，metal / B 无异常，粗糙度 alpha 的晶粒尾部确实到达 .139。混合重复 mesh 画面雪覆盖18.50%，侵蚀后的 ROI tag 正确。实际使用原生 asset.preview 生成独立资产预览；明确两组不相交相机 A→B→A 完成，返回 A RGB MAE .17228/255。同一 Editor 当前可见材质热切换 tag 从2.57617→.01800537→2.57617；场景切换同 pose 白色 ordinary tag .039978→雪 tag，白色 lighting1.5224ms，返回雪1.8029ms。SSR 启用后 trace/resolve 确认实际执行，median .03323/.01721ms。

## 性能
同镜头 1280×720，RTX5070，11 个 rolling GPU 样本中位数；native pass 计时，不作跨机器外推。

| 画面 | Geometry ms (before→after) | Deferred Lighting ms (before→after) | 两 pass 增量 |
|---|---:|---:|---:|
| 普通白 PBR（雪不可见） | .040511→.0409675 | 1.5187304→1.5237782 | +.00550ms |
| 100% 雪覆盖（原 SnowSurface→Optics） | .0528430→.0683635 | 1.6022457→1.7748265 | +.18810ms |

普通场景四 GBuffer bytes 完全一致，最终显示 RGB MAE .00068649/255（max1）。专属视口 variant 消除了初版普通 shader 约 .282ms 的额外成本。混合场景中只要可见雪材质便使用专属 lighting variant，普通像素分支仍廉价；其成本与像素覆盖和灯光有关，以上不是每种环境的通用承诺。CPU cull list 扫描尚未单独计时。

## 局限与后续
- 4mm diffuse 法线过滤只能改善曲面终止线微起伏，真实遮挡边缘几乎不变；不能声称几何跨表面散射。真正 BSSRDF 或屏幕/纹理输运另立阶段，避免增加当前预算。
- Area LTC、SH/GI 延续近似；未实现全量 RT/GI snow BSDF。透明、叶片、Terrain 的雪材质不是本轮支持对象，只支持普通 opaque mesh。普通材质照常渲染。
- 重复实例覆盖和顺序分离视口验证已做；未实测硬件 instance count、同时存在多个可见 GUI 视口、连续高速运动、Vulkan、其他 GPU；以上不算通过。
- 资产是独立 Opt-in，不修改用户工程/测试原场景；不提交、不推送。

原始输出：`F:/AiluEngine/TestArtifacts/SnowSurfaceOptics_20261225/FinalIntegration/Evidence/SnowOptics_Final_Metrics.json`；五张 native capture 对照板同目录。原始 shader/build/test 日志保存在该阶段。参考：<https://jcgt.org/published/0014/01/06/>；<https://agupubs.onlinelibrary.wiley.com/doi/10.1029/2006JD007290>；<https://xavierchermain.github.io/publications/real-time-glint>。
