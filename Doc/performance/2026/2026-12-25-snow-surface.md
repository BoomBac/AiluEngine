# Snow Surface：材质基础实现与实机验证

## 范围与实现

独立 StandardLit 资源 `engine://Materials/Snow/SnowSurface.alasset`，普通 Mesh 可分配/编辑。线性 albedo=.86，metallic=0，IOR=1.31，F0=.0180094；BC5 Normal 与 BC4 Roughness 各 1024²，周期 .512m，0.5mm/texel，逻辑 mip 内存共约 2MiB。没有增加 Shader Pass、GBuffer 字段、额外光照、雪量模拟或积雪覆盖。纹理生成脚本 `Scripts/GenerateSnowSurfaceTextures.py`，手册 `Doc/architecture/snow-surface.md`。Material Editor 暴露已有 `_UseSourceDielectric`，不改普通材质默认值。Raster GBuffer3.a 的原有路径承载 F0，非透射 IOR 属性本身不自动覆盖 .04。

## 实机前提、正确性和画面

BoomBac RTX5070，Debug Editor，真实 DX12 入口，隔离项目，1280×720。最终九个独立渲染会话 RPC 成功，使用实际 ToneMapping / GBuffer 捕获；原始白 PBR、1.0 relief 与 .6 relief 候选另行对比。晴天正光、侧光、逆光，以及 CIE 阴天 HDR 环境（无直射光），均采用相同镜头曝光及成对几何。0.6 relief 的法线场高度 RMS .632mm、表面斜率 RMS .172；相比 1.0 relief 的近距离严重暗蓝异常像素比例 .941% 降到 0%，选择 .6 作为初版，非图像拟合颜色或补光。14cm / 9m 距离均有实际画面。高粗糙度的稳定微结构与普通白 PBR 有可见差异，仍不等价于雪内 BSSRDF。

| 原生 GBuffer | 白 PBR | Snow Surface |
|---|---:|---:|
| F0 FP16 | .03997803 | .01800537 |
| albedo UNORM8（目标 .86） | .85882354 | .85882354 |
| Metallic / Emission median | 0 / 0 | 0 / 0 |
| Roughness P01 / P50 / P99 | — | .709804 / .792157 / .858824 |

近表面逐步平移 5 次、8mm/次（非连续高速运动），按真实平面坐标重投影后 RGB MAE .203/255，对比未对齐 3.448/255、固定相机相邻帧 .0078/255。支持静态纹理随运动稳定的结论，不代表极端运动或 glint 无闪烁。

## GPU 时间：100% 材质覆盖，滚动平均各 11 个采样

| Pass | White A | Snow | White repeat A | Δ vs A |
|---|---:|---:|---:|---:|
| DeferedGeometryPass | .04017ms | .04919ms | .04034ms | +.00902ms |
| DeferredLightingPass | 1.51598ms | 1.58913ms | 1.51600ms | +.07315ms |
| 两项合计 | 1.55615ms | 1.63832ms | 1.55634ms | +.08217ms |

材质完全覆盖屏幕，实际工程成本与像素占比和光照内容有关。Geometry 仅增加两张纹理，Lighting 代码未改；+0.073ms 是同镜头实测数据依赖差异，未用硬件计数器归因，不应宣称纯采样开销或每个场景固定增量。ToneMapping 约 .0079ms，未见变化。未验证其他 GPU 或 Vulkan。

## 编辑与局限

Debug 增量 Editor 构建通过；隔离 FixtureSnowPlane 原生 Material Editor 实际确认 F0 源 dropdown 两种值并切换至 Default / IOR，未保存这一次临时变更，原文件以及主干预设仍为 Material Specular (R)。未验收交互保存后重开。现有 Shader Artifact / GBuffer 原生路径使用成功，未修改 shader。正确切线/UV 与 UV 米制标定为必需；尚无实时雪内输运、能量归一化微晶闪烁，或 RT/CPU BRDF 等价性验证。当前只提供基础写实雪材质，不涉及覆盖、厚度、融化、雪地脚印及天气耦合。

证据：`F:\AiluEngine\TestArtifacts\SnowSurface_20261225\Evidence\` 中 Final Lighting/Distance/Relief 图片、`gbuffer_stats.json`、`gpu_summary.json`、`motion_stats.json`、`relief_metrics.json`。UI 原始截图在 `Run_MaterialEditor_Retry\Enabled` 和 `Default`。
