# Snow Surface（基础雪表面材质）

## 使用方式

- 内置资产：`engine://Materials/Snow/SnowSurface.alasset`。Asset Browser → EngineAssets → Materials → Snow，分配给普通 Static Mesh 的材质槽；项目需要独立调参时，复制为新的 project Material（使用编辑器生成新 GUID）。
- Shader 仍为现有 Standard Lit（deferred/forward preview）。Material Editor 可调整 BaseColor、Roughness、Normal/Roughness 纹理、两者的 UV Scale Offset，以及 **Dielectric F0 Source** / Specular。雪资产的 F0 源默认为 Material Specular (R)，普通旧材质仍采用 Default / IOR。
- 默认 `BaseColor=(.86,.86,.86)` 为**线性**反照率；资产文件内部颜色以 sRGB 存储，加载时线性化。Metallic=0；Transmission=0；Emission=0。冰 IOR=1.31，法线入射 Fresnel (F_0=((1.31-1)/(1.31+1))^2=0.0180094)。粗糙度因子 .86，细节纹理给出约 .679–.86 的感知粗糙度，均值 .791。材质是厚雪的表面有效散射近似，不是裸冰透射。
- `T_SnowMicroNormal`（BC5 normal）与 `T_SnowRoughness`（BC4 scalar）都是线性数据、含 mip、重复采样、8× anisotropic；两张纹理逻辑尺寸1024²，一周期对应0.512m，0.5mm/texel。两通道 BC5 和单通道 BC4 含完整 mip 约共2MiB 逻辑显存，不含资源对齐。
- **UV 标定**：纹理周期是0.512m，默认两张 `UV Scale=(1.953125,1.953125)`，即 UV 0–1 对应1m 的表面。一般平面若 U/V 一周期 UV 对应物理长度 L_u/L_v（米），设两张纹理的 Scale=(L_u/0.512,L_v/0.512)。例如4m×4m的标准UV平面用(7.8125,7.8125)。等径球经纬 UV 可用(πD/0.512,πD/2/0.512)，极点有经纬固有伸缩。两张纹理使用相同 UV 变换，保留其结构相关性。此版要求普通 mesh 已有正确的 UV、法线、切线；不声称无 UV 或任意模型缩放自动保持米制尺度。
- 没有天气依赖、雪粒子、积雪厚度、覆盖/遮挡/融化/脚印逻辑，不影响其余表面。

## 材质模型与范围

雪的可见亮白来自冰在可见光中吸收很弱且雪晶多次散射。这里使用近中性高反照率作为已积分的有效漫反射，不再叠一份任意补光或发光。冰-空气界面的 F0 由 IOR 推导，并经过现有 `ResolveDielectricSpecular` → GBuffer3.a → DeferredLighting/IBL/SSR。对不透明雪而言，仅设置 IOR 不会让原 StandardLit 从默认0.04自动切换；因此需启用现有材质 Specular F0 源，而非虚构新 ShadingModel。

`Scripts/GenerateSnowSurfaceTextures.py` 从固定种子可重复生成周期性多尺度高度场；厘米表面起伏、毫米视觉颗粒簇用频带分离的平滑随机场表示，随后对物理米制高度作中心差分，再编码切线空间法线。最终选择 0.60 高度比例，源高度 RMS0.632mm，平面坡度 RMS0.172（P95倾角16.47°），有意让尚未解析的微晶坡度交由高粗糙度GGX而不是全部进入法线。纹理是可复现的形态代理，并非测量得到的单个冰晶结构或严格雪 BSSRDF。默认不添加随机白点、Emissive 或时间随机数。

## 已知限制和后续

- 现有表面 GGX + 有效 diffuse albedo 缺少雪晶内部横向光输运，因此非常厚的雪，尤其强侧逆光明暗边界，仍可能硬于真实柔雪。后续应以同光场离线路径追踪冰颗粒介质或测量 BRDF/BSSRDF 为参考，评估归一化扩散核（反射能量预算只使用一次）而非用额外常数增亮。初版未改 GBuffer ABI。
- 真实闪晶需要**分布小面元方向依赖和纹理屏幕 footprint 的方差处理**。不能用屏幕随机白点；现有高粗糙度普通GGX加 mip，当前只作为稳定的无闪晶基础。可在独立候选探索稀疏低粗糙度真实GGX面元或专用统计 NDF，从远景退化能量一致的普通GGX。暂未做glint。
- Raster StandardLit 的 F0 路径已由原生 GBuffer3.a 验证；离线路径/RT 的材质字段消费路径尚未做逐项等价性验证。非均匀缩放、UV不连续和极点需要正确的模型切线/UV，资产本身无法自动修复。
- 未来积雪是不同子系统，与本资产分离，调用时可复用 Snow Surface 的 BSDF 和纹理。
 
## 参考

- Stephen G. Warren, *Optical Properties of Snow*, [Reviews of Geophysics 1982, DOI:10.1029/RG020i001p00067](https://doi.org/10.1029/RG020i001p00067)：可见雪高反照率和冰中散射/吸收、光学粒径与雪层行为的物理依据。
- Warren & Brandt, *Optical constants of ice from the ultraviolet to the microwave*, [JGR 2008, DOI:10.1029/2007JD009744](https://doi.org/10.1029/2007JD009744)：冰光学常数。这里采用可见波段近似实折射率1.31，而非完整波长依赖模型。
- [CIE Standard General Sky](https://www.cie.co.at/publications/spatial-distribution-daylight-cie-standard-general-sky-0)：验证用阴天采用无直接太阳的相对亮度分布 (L(gamma)/L_z=(1+2singamma)/3)，通过独立HDR环境图驱动实际IBL。


## 高级独立材质（SnowSurfaceOptics）

新预设 `engine://Materials/Snow/SnowSurfaceOptics.alasset`；原 `SnowSurface.alasset` 不变，仍为基础白雪对照。高级预设保留线性 albedo=.86、冰晶 F0=.018、非金属和原微法线，使用 `AL_SNOW_OPTICS` 材质关键字。建议在 Asset Browser 中复制为 project Material 后编辑，保持该关键字；旧材质若未启用关键字，单独修改 Snow 参数不会启动高级路径。不需要积雪、天气或 VFX 组件。

- **Snow Optics (0 Off, 1 On)**：0 为原 StandardLit 行为，1 为正半球、保守半无限各向同性介质的 H 函数反射替代 Lambert。有效高反射率不改变；用 GGX 半球反射率剩余的 T(v)T(l) 进行能量预算，不添加光、不模拟薄叶背面透射。面积光保留 LTC 漫反射近似；间接光沿现有 SH/探针和预滤波，按出射剩余预算处理。注意这是有效雪介质反射近似，不是完整多次散射微结构雪粒模拟。
- **Snow Diffuse Footprint (mm)**：默认 4mm，可调 0–30；0 使用原微法线，正值从同一 BC5 snow normal texture 选择 max(物理 footprint, 屏幕 footprint) 的 mip，漫反射/天光用该过滤法线，镜面反射仍使用原细法线。过滤尺度以 UV 每周期 .512m 计算。它只模拟晶粒附近方向平均，不跨真实几何投影阴影/轮廓传光，不等同于 BSSRDF；16mm 适合更柔软的雪表现但可能丢结构。
- **Snow Crystal Strength**：默认1，可调0–1，固定米制 UV 的2.5mm 稀疏晶粒格、约1/8格存在粗糙度最低 α=.14 的局部冰晶面，正常 GGX/F0 产生方向相关反光，随实际像素 footprint 平滑消退。不是屏幕白点/Emissive，不是完整随机微面元 NDF；远景恢复原粗糙度。若画面不需要可设0。

雪专用 GBuffer3.a 使用 `2+32*saturate(F0)` 的 FP16 标签（普通介质[0,1]、薄叶[-1,0)保持不变）；GBuffer1.a 对雪存感知粗糙度 `sqrt(alpha)`、Deferred 按标签恢复 alpha²，SSR 和 RT primary 直接读取其现有 perceptual 约定；GBuffer2.rg 仅当过滤法线有效时存映射到[1,254]/255的 oct 法线，(0,0)保留为同一法线、b=0兼容旧 RT anisotropy 通道。高级雪只允许非发光、非金属、非透射材质，非零 Emission 自动回退到普通材质，绝不会解释为发光。没有扩大 GBuffer 格式或新增 Render Pass/Compute Pass。

`DeferredLightingPass` 根据当前 view 的 opaque cull list 中的雪材质/keyword 独立选择编译变体；没有全局 scene flag，普通 shader default DXIL 与旧版相同。透明/阴影/voxel pass 不会因雪 keyword 自动改变其语义。Forward/Preview 单独支持该材质的编译 keyword。默认只保证 Raster StandardLit 网格，对 RT/GI 的雪专用完整 BSDF、脚印/积雪、真实空间扩散仍是后续独立任务。通用 BRDF LUT 纵轴问题另外记录，不在雪任务中全局修复；雪仅使用经 native GPU 验证的 `y=1−sqrt(alpha)`。

## SnowSurfaceCrystal V3（可选独立资产）

新增 `engine://Materials/Snow/SnowSurfaceCrystal.alasset`（GUID `5f8c569a-82b1-4f6f-a9db-be9ce5d22332`）。原 SnowSurface 与 SnowSurfaceOptics 均保留，不自动迁移现有材质。V3 采用专属 `AL_SNOW_GLINT` 关键词，依然是 opaque dielectric、普通 mesh、无粒子/积雪覆盖逻辑。材质实例 `Snow Optics=1` 开启，0 回到 StandardLit；`Snow Crystal Strength` 0–1；`Snow Diffuse Footprint=4mm`；`Snow Normal Strength=.58333` 相对于已有 BC5 衰减后微法线强度 .60，视觉档位约 .35。可调至 .333（约 .20）用于细粉雪，1 保持较粗微起伏。

V2 原来让若干晶粒的完整 GGX 直接变窄，V3 保持连续、较软的雪床漫射/宽瓣，并在固定材质 UV 的 1.6mm 晶面格上设有限晶面取向（最大斜率 .24），使用窄 GGX alpha=.03、冰 IOR 1.31 对应 F0≈.018。两瓣根据真实投影面积凸混合（局部最大 .25，FP16量化约 .258），不使用 emissive、时间哈希或附加光。沿用归一化 H substrate；共用基底 diffuse normal，仅晶面 specular normal 与界面透射预算独立，避免离散圆形暗斑。实际像素 footprint 从 .25 到 .75 个晶格平滑衰减，远处退回宽 GGX。远距统计平均是有界近似，并非完整多尺度离散 NDF，也不是真实 BSSRDF。

GBuffer3.a 新增 [64,128) 1024 个精确 FP16 编码（步长1/16），5bit F0（0..0.062，步长 .002）与5bit 面积（0..0.5）。V2原来的 [2,34]、普通 [0,1]、foliage 负数保持。V3 使用 GBuffer0 基底法线（SSR照旧）、GBuffer2.rg 晶面八面体法线；V2 仍用 RG 过滤 diffuse normal；B/A=0，不占 RT anisotropy。GBuffer1.a 仍是 perceptual roughness。SSR resolve 仅补宽瓣 `1-area`，窄瓣由既有环境 IBL 算，不声称微晶 SSR 或 RT BSDF。

每视口仅遍历同一 opaque cull list：普通=0、V2-only=1、可见 V3=2。若视口存在 V2 与 V3，GLINT lighting variant 兼容解码两种标签。若无 V3则不付双瓣 shader 成本；普通和 V2 独立 variant 编译逐字节一致。无新的 Compute Pass、RenderGraph pass 或 RT。算法与原始性能验收见 `Doc/performance/2026/2026-12-25-snow-surface-crystal-v3.md`。


## Texture crystal snow (T1)

The independent preset is `engine://Materials/Snow/SnowSurfaceTextureCrystal.alasset`. It is an opaque, non-emissive dielectric material, not a snow accumulation layer. The legacy SnowSurface, SnowSurfaceOptics and SnowSurfaceCrystal presets are unchanged. T1 uses the existing AL_SNOW_GLINT variant and an explicit material mode: 0 V3, 1 T1. No additional shader variant, MRT or Compute pass. Base roughness retains its existing authoring meaning; grain scale 0.25–4 is relative to a .256m chart period at 1, strength defaults to 1× (up to 1.5×). Polished GGX alpha remains the validated .03.

The dedicated linear `_SnowCrystalTex` slot uses an authored BC7 2048² DDS with 12 prefiltered mip levels. R/G encode coverage-premultiplied mean slope, B coverage and A coverage-premultiplied normalized squared slope. A single GeometryPass SampleGrad rotates the chart and gradients together, reconstructs the surface tangent-plane direction, computes the resolved projected-area fade from slope variance, and stores the output normal and area; the Forward path uses the same function. The A channel is not dropped: variance of mixed grain normals attenuates the polished area (unresolved energy returns to the broad base lobe). No emissive contribution is added.

T1 GBuffer ABI: GBuffer0 retains bed normal, GBuffer1.a retains snow perceptual roughness, GBuffer2.rg stores the same world-oct-normal payload as V3, B/A remain zero (other readers continue to interpret B as anisotropy and A as metallic). GBuffer3.a stores an exact binary16 pattern from 0x5800 to 0x67ff (128..2047): 5-bit F0 (step .002) and 7-bit projected area (step .5/127). Tag is discrete and loaded without interpolation in the Deferred/SSR readers. The V3 range [64,128) is unchanged. All 4096 T1 tag combinations round-trip through IEEE FP16. SSR continues to scale its broad lobe by 1-area, while polished crystal reflection uses the existing IBL lobe.

The engine texture importer is unchanged. The original DDS is precompressed, preventing generic mip regeneration; native texture artifact verification must compare all mip payload bytes to the source DDS. T1 is opt-in by selecting the independent preset. The shader's same existing GLINT keyword ensures the lighting variant is selected for both V3/T1, including mixed ordinary/V2/V3/T1 views.

