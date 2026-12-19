# SSR 渲染特性：Hi-Z 追踪、半分辨率与时空降噪

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-18 |
| 分类 | GPU / Rendering / Raymarch / Denoise |
| 核心思想 | 用深度层级跳过空白区域，用半分辨率、双边滤波和时序累积换取噪点与采样成本的可控权衡 |
| 证据等级 | Capture + 静态分析为主；无 GPU timestamp/FPS 对比，性能收益为理论分析 |
| 状态 | 已实现并通过 Debug 构建与 SceneView 抓帧验证；默认关闭 |

## 1. 问题与背景（Problem）

物理正确的 Deferred 镜面反射需要对粗糙表面做 GGX VNDF 采样，并在屏幕空间内沿反射方向求交。直接逐像素暴力步进会带来两方面成本：

1. **求交步数成本**：屏幕空间射线以固定小步前进，在大部分没有几何体的区域浪费深度读取与步进次数。
2. **采样噪点成本**：中等粗糙度表面的反射方向带有随机抖动，单帧/单射线结果有明显噪点；如果只靠提高 SPP 或全分辨率降噪，成本会随分辨率或样本数线性增长。

本实现的目标是在不改变现有 Deferred Lighting、IBL 能量守恒、TAA/SR 和半透明管线的前提下，提供可控成本的屏幕空间镜面反射。

## 2. 根因与分析过程（Root Cause）

- HZB 构建原先把 `kOffset[2]` 写成了 `uint2(0,0)`，mip0 漏掉四分之一像素；Hi-Z 步进依赖每级 mip 给出正确的“最近深度”，否则保守求交会漏掉或穿入几何体。修正为 `uint2(0,1)` 后，mip0 半分辨率块与后续 mip 才有一致的最远/最近深度语义。
- 单射线追踪在粗糙度 `> 0.08` 时使用 GGX 重要性采样，单帧结果必然波动；如果直接用全部像素全分辨率执行 5×5 双边滤波，成本是半分辨率追踪的约 4 倍，且镜面（低粗糙度）并不需要大半径模糊。
- 时序累积能复用历史帧的随机样本，但需要对齐 `_motion_vector_tex` 的 `current - previous` 约定和 TAA 的 jitter 差；相机 cut、尺寸变化、曝光模式变化或历史不连续时必须失效，否则会产生明显拖影。
- Deferred 光照拆分后，`DeferredLightingPass` 跳过 `PrefilterEnvTex` 镜面项、`SSR_Resolve` 以 `One, One` 加法补回。由于现有 `_color_target` 是 R11G11B10，diffuse 与 specular 分两次写入目标会被目标格式量化；实测 off/on 差异落在该格式量化误差量级，而不是公式漏项。

## 3. 优化方案（Solution）

```text
SSR_CopyColor        color_target -> _SSRSceneColor（当前帧 pre-exposed 快照）
SSR_Trace            _hzb 粗步进 + _depth_tex 精步进/厚度判定 -> 半分辨率或全分辨率 trace 纹理
SSR_SpatialDenoise   法线/平面深度/粗糙度双边权重；roughness < 0.08 直接拷贝
SSR_Upsample         (仅 half_res) 全分辨率几何加权的 2x2 双边升采样
SSR_TemporalAccum    表面 motion + jitter 对齐 + 3x3 variance clipping + 几何不连续拒绝
SSR_Resolve          lerp(PrefilterEnvTex, SSR, confidence) * EnvBRDF * AO * preExposure 加回 color target
```

### 3.1 关键机制

- **Hi-Z 层级追踪**：在 half-res trace 中从较大的 HZB 单元开始（初始 level 2），当射线深度区间与最近深度相交时下降一级，否则整块跳过并上升。最终在 full-res `_depth_tex` 上做厚度区间判定，减少空白屏幕区域的深度采样次数。
- **半分辨率与双边升采样**：默认可选 `_half_res=true`，trace 与空间滤波只处理 1/4 像素（约 `(w+1)/2 × (h+1)/2`），随后在 `SSR_Upsample` 以全分辨率深度/法线/粗糙度做双边加权恢复全分辨率。全分辨率开关保留用于质量对比。
- **粗糙度自适应空间滤波**：`roughness < 0.08` 直接写回 trace，保持镜面锐度；`< 0.25` 使用 3×3 邻域，其余使用 5×5 邻域。权重同时考虑法线一致性、沿中心法线的平面距离和粗糙度差，避免跨轮廓漏光。
- **时序累积**：历史纹理为每个 `Camera::RuntimeId()` 独立的双缓冲 RGBA16F SceneLinear 纹理；`_temporal_weight` 默认 0.9。只在连续帧、同 View、同尺寸/投影/相机姿态、曝光模式和 temporal 启用状态一致时重用历史；用表面 motion vector 重投影并补上 `previous_jitter - current_jitter`，再用 3×3 邻域均值/方差裁剪历史和邻居几何不连续拒绝。超过 120 帧未使用的相机历史被淘汰。
- **SceneLinear 与 Pre-Exposure 分离**：trace 命中时除以当前帧 pre-exposure 存入 SceneLinear；Resolve 统一乘回当前 `GetPreExposure()`。这样自动曝光变化不会直接污染历史亮度。

## 4. 性能原理（Why It Works）

1. **减少无效深度访问**：Hi-Z 在空的屏幕区域一次跳过 2×2、4×4、8×8… 像素块，实际步数上限仍由 `_max_steps` 限定；在大面积天空/背景上显著减少 full-res depth 读取。这是复杂度与常数因子的改善，不改变最坏情况下 O(max_steps) 的上界。
2. **分辨率减半**：默认 half-res trace/spatial 使 trace 与空间滤波的像素处理量约为全分辨率的 1/4；代价是一次额外的全分辨率 upsample 和写出带宽。是否净收益取决于 GPU 与场景内容，当前没有 PIX/timestamp 数据量化。
3. **利用时序样本**：在静态视角下，时序累积把多帧随机 GGX 样本收敛为更平滑的结果，等价于以历史带宽换取有效 SPP；代价是每相机两张全分辨率 RGBA16F 历史和每帧一次全分辨率 temporal dispatch。
4. **避免镜面误模糊**：镜像/低粗糙度像素绕过空间滤波，避免用额外带宽换取无收益的模糊，同时保护清晰反射。

## 5. 工程权衡

- **半分辨率 vs 全分辨率**：半分辨率降低 trace 成本，但镜面反射轮廓会有采样锯齿，需要双边 upsample 和后续 TAA；全分辨率更锐利但成本更高。保留 `_half_res` 运行时开关做对比。
- **空间滤波 vs 时序**：空间滤波低成本降低单帧噪点，但在粗糙表面上会损失部分高频细节；时序累积进一步收敛噪点，但对相机速度、cut、耗时遮挡敏感，必须配合失效逻辑和 variance clipping。
- **未采用 Tile/Pixel Compaction + DispatchIndirect**：`WaveActiveAllTrue` 整组 early-out 实现简单，先满足正确性与标准流程；稀疏调度留待有性能证据后作为独立任务。
- **未改全局颜色目标格式**：把 `_color_target` 改为 RGBA16F 可降低 additive 拆分的量化误差，但会扩大全管线显存/带宽影响，超出本特性范围，因此接受现有 R11G11B10 的量化预算并在验证中记录。
- **历史内存**：每个活跃相机约两张全分辨率 RGBA16F（1088×640 下每张约 5.6 MiB），多视口和分辨率切换会临时增加驻留；120 帧空闲淘汰限制长期累积。

## 6. 效果与验证

已验证（证据位于 `F:/AiluEngine/TestArtifacts/ssr_validation/final/`）：

- `cmake --build --preset build-debug` 通过；`AiluHeadTool` 正常生成 `SSR.gen.{h,cpp}`。
- 运行时 Shader 编译无 DXC 错误，RenderGraph 录制/执行日志无 validation error；当前 Debug 构建 `AILU_ENABLE_D3D_DEBUG_LAYER=OFF`，无法声称 D3D12 DebugLayer 验证。
- **M1 能量守恒**：`SSR off` vs `SSR on`（`_max_roughness=0` 使 trace 无命中）比较 `CopyColor`（R11G11B10F）解码值：最大绝对差 `0.5`，平均 `0.000768`，RMS `0.00206`，P99 `0.0078125`；FinalBlit 8-bit 平均差 `0.383/255`，最大 `4/255`。差异符合 R11G11B10 两次写入量化预算，无额外光照项。
- **M3 空间滤波**：half-res trace 544×320、upsample 1088×640、full-res 1088×640 抓帧均有限值且 alpha 在 `[0,1]`。独立静态帧 3×3 高通 RMS：glossy teal 墙 `0.0249 → 0.00442`（0.18×），rough metal 球 `0.0214 → 0.0127`（0.59×），teal accent block `0.0124 → 0.00993`（0.80×），smooth gold 球 `0.0136 → 0.0134`（0.98×，基本保持不变）。注：trace 与 spatial 为独立静态帧抓取，指标反映统计噪声分布而非逐帧同种子差值。
- **M4 时序累积**：静态 8 帧 `SSR_TemporalAccum` 的连续帧 ROI 平均绝对 RGB 差（尾部平均）对比无 temporal 的 `SSR_Upsample`：glossy teal 墙 `0.00251 vs 0.00534`（0.47×），teal accent block `0.000407 vs 0.000755`（0.54×），rough metal 球 `0.00109 vs 0.00179`（0.61×），smooth gold 球 `0.000046 vs 0.000087`（0.53×）。
- **边界场景**：相机 cut、相机运动快照序列（6 个姿态）、物体移动序列（6 个位置）、temporal off/on 切换、TAA 开启、FSR 开启、Physical Manual/Auto exposure 模式切换、SceneView + GameView 双视口（capture camera_ordinal 0/1 均完成）以及 130 帧空闲后抓帧均完成；抓帧与控制台无 SSR 相关错误。图像/视觉检查未见明显历史拖影（镜像反射边缘仍有半分辨率屏幕采样锯齿，可被 TAA 缓解）。
- **未验证/限制**：没有 GPU timestamp、FPS 或 memory profiler 前后对比；D3D12 DebugLayer 在当前构建关闭；水面/Forward 透明反射不在范围内。

## 7. 可迁移的经验

- **先修正数据契约，再优化算法**：HZB mip0 的四像素覆盖错误会隐蔽地损害所有依赖它的 Hi-Z/SSR 求交；先验证 mip 链语义比调步进参数更重要。
- **分辨率与降噪预算分层**：把“求交像素数”和“最终输出像素数”解耦，使用双边升采样保持边缘；把“单帧噪点”和“时序稳定性”解耦为空间滤波与时序累积两个独立开关，便于定位问题和按质量/性能取舍。
- **历史复用必须有显式失效条件**：仅靠运动矢量不够；尺寸、投影、曝光模式、相机 cut、非连续帧和 reset revision 都应参与失效判定。历史存 SceneLinear 可避免自动曝光变化被误判为亮度闪烁。
- **能量守恒拆分要记录格式量化**：将一次光照写入拆成两次 additive pass 时，渲染目标格式的量化误差会成为数值差异来源；验证时应报告格式和误差量级，避免把量化误差误判为公式错误。

## 8. 源码索引

- `Engine/Inc/Render/Features/SSR.h`、`Engine/Src/Render/Features/SSR.cpp`：Feature 注册、`SSRPreparePass`、`SSRPass` 历史状态与图编排、`SSRResolvePass`、`SSRDebugPass`。
- `Engine/Res/Shaders/hlsl/Compute/ssr.hlsl`：`SSRTrace`、`SSRSpatialFilter`、`SSRUpsample`、`SSRTemporalAccum`。
- `Engine/Res/Shaders/hlsl/ssr_resolve.hlsl`：能量守恒回补与 debug 输出。
- `Engine/Res/Shaders/hlsl/Compute/hzb.hlsl`：mip0 `kOffset[2]` 修复。
- `Engine/Inc/Render/RenderingData.h`、`Engine/Src/Render/Renderer.cpp`：`_ssr_active`/`_ssr_tex` 与默认 feature 注册。
- `Engine/Src/Render/Features/CommonPasses.cpp`、`Engine/Res/Shaders/hlsl/deferred_lighting.hlsl`、`Engine/Res/Shaders/hlsl/lighting.hlsli`：`_SkipSpecularIBL` 能量守恒开关。
- `Doc/architecture/rendering.md`：SSR 数据流契约。
