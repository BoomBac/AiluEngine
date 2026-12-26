# IBL BRDF LUT 纵轴约定不一致（独立缺陷记录，暂不改普通光照）

## 证据

- `Engine/Res/Textures/ibl_brdf_lut.alasset` 加载 `ibl_brdf_lut.dds`（128×128，RG32F，线性）；`CommonPasses.cpp:643`（Deferred）及同文件 Forward 构造、`SSR.cpp`、`WaterRenderPass.cpp` 使用同资产。
- DDS 原始第 0 行在法线入射端 A=.31194562/B=.0000373266（粗糙端）；最后一行 A=.9687507/B≈8.8e−13（光滑端）。掠射列最后一行 B=.9499476，而首行 B=.04459343。`Compute/brdflut_gen.alcp` 使用 `alpha=roughness²`，将 `color` 写至 `uint2(id.x,127-id.y)`；`TextureImporter.cpp:496` 的 DirectX `LoadFromDDSFile` 未做垂直翻转。
- 已在 BoomBac RTX5070 Debug Editor 的**隔离项目/隔离 shader**，通过原 Deferred Pass 暂时仅输出 `IBLLut.SampleLevel(g_LinearClampSampler,input.uv,0).xy`，抓取实际 R11G11B10 浮点 GPU 结果；原行顺序预测 MAE .0023716（量化范围），相反行序 MAE .1524582。UV(.938,.070) A=.39453125；UV(.938,.931) A=1.0。UV(.063,.070) (A,B)=(.8046875,.03515625)；UV(.063,.931)=(.27734375,.7109375)。因此真实运行时 y=0 对粗端、y=1 对光滑端；不是仅凭文件格式推断。
- `Engine/Res/Shaders/hlsl/lighting.hlsli` 普通 Deferred/Forward 在 AmbientLighting 查 `float2(NdotV,surface.roughness)`；`ssr_resolve.hlsl` 与 `water_surface.hlsl` 同样未补偿 LUT 纵轴。普通 Raster Direct GGX `brdf.hlsli::CookTorranceBRDF` 将 `surface.roughness` 直接当 alpha，LUT 生成路径使用 `alpha=perceptualRoughness²`，另有参数语义不一致。`filter_irradiance.hlsl` 的预滤波参数和 `CommonPasses.cpp` mip 写入仍须整体对照，切勿只全局翻 LUT 或任意调亮度。

## 影响与后续建议

本轮雪的 GGX 界面能量预算，采用实际 DDS 原始数据反算。308 个粗糙度/角度组合中，直接用未补偿纵轴的 LUT 与精确 GGX 半球积分最大绝对误差 .88796；修正雪路径 `uv.y=1-sqrt(alpha)` 后最大误差 .00406。低粗糙度 α=.14 的雪候选错误白炉最高1.0415，修正后 .8255～.8652；α=.79 在掠射错误输出最低 .244，修正后 .8500～.8595。该数据说明问题会强烈影响能量预算，但不代表现有每种普通材质必然出现同样的亮度误差。

下一步单独隔离普通 IBL A/B：LUT 原始/纵轴修正/粗糙度语义修正，正面/掠射灰卡和光滑球、粗糙球、天空/反射探针/SSR/Water 一起核查，含 GPU/CPU 白炉及预滤波 mip 对照，避免在雪项目内改动全局外观。此记录不包含普通渲染源修复。

证据目录：`F:\AiluEngine\TestArtifacts\SnowSurfaceOptics_20261225\DiffuseNormalCandidate\lut_native_receipt.json`、`Runs\LUT_NativeDiagnostic\DirectHDR\`；父目录 `white_furnace_actual_dds.json`、`white_furnace_wrong_dds.json`。诊断 shader 仅存在隔离副本中的测试流程，完成后恢复。

### 非对称物理采样回归（native R11G11B10，最近像素）

| NdotV | 感知粗糙度 | 修正 y=1−r 的 (A,B) | 未修正 y=r 的 (A,B) |
|---:|---:|---|---|
| 0.25 | 0.20 | (0.7578125, 0.220703125) | (0.6953125, 0.0234375) |
| 0.25 | 0.80 | (0.6953125, 0.0234375) | (0.7578125, 0.220703125) |
| 0.75 | 0.20 | (0.9921875, 0) | (0.5703125, 0) |
| 0.75 | 0.80 | (0.5703125, 0) | (0.9921875, 0) |

B 的零值为该 native HDR 诊断的低值量化结果，不是源 DDS 中恰好等于零。未来共享修复应检查此四组不对称值，防止在生成、资产导入或查询中双重翻转。
