# M4 — Aperture/Bokeh Blur + Visual Quality Closure

> 边界：**Agent 只负责添加 Bokeh Blur Pass、可选资源/形状纹理绑定和测试支撑；所有 VS/PS 卷积、Mask/Kernel 计算与光学调优由开发者完成。** M3 未验收不得开始。

## Purpose
改善 UV Remapping 带来的“原图像副本感”，让不同 Ghost 具有可识别的光圈轮廓、柔和但不失细节的内部结构；同时完成 HDR、边界、动态分辨率和编辑器视图的综合回归。

## Scope
- 可选 aperture-shaped blur，用于 Ghost/部分 Halo；不默认模糊 Streak。
- 建立可复用的光圈形状参数或 Mask 纹理资源；提供输出 debug。
- 支持模糊半径、采样数/质量、光圈叶片数或 Mask 选择，但第一版只需一种稳定形状；
- 对 Ghost、Halo、Streak 的合成比例与 Exposure 场景做系统性验收。

## Non-goals / Architecture Constraints
- 不是相机 DoF：不使用深度与逐像素 Circle of Confusion，不引入焦点距离；这里是 Flare 的独立空间核。
- 不追踪真实镜片，也不把猫眼裁切等离轴像差当成本阶段必须实现。
- 不更改现有 `DepthOfFieldPass` 的多边形 gather 算法，也不默认共享其散焦采样，因为该路径有自己的深度/前后景重建语义。
- 不在 Feature 输出之后盲目把 Ghost+Halo+Streak 合并模糊，否则 Streak 丢失方向性。

## Baseline / Target Outcome
M2/M3 正常时，Ghost 已按正确位置映射，Streak 已独立生成；加入可选的 Aperture Blur 后，Ghost 具有受控光圈形状、柔和边界和可辨认的色散。关闭 Blur 时保持 M2/M3 输出原样。

## Relevant Files
- 新增/扩展 `ScreenSpaceFlarePass.cpp` 的 Bokeh Pass 与资源绑定；
- `screen_space_flare.hlsl/.alasset`：Agent 仅声明新 `FlareBokehBlurPS` 空桩；开发者写采样核；
- `PostprocessSettings.h`：`_bokeh_enabled`、`_bokeh_radius_px`、`_bokeh_quality`、`_bokeh_shape` / 可选纹理引用；
- `progress.md`：最终测试清单、性能统计、已知跟进项。

## Milestones / Current Milestone
只执行 M4，进入条件 M3 `ACCEPTED`；最终由开发者验收。

## 算法 1：为什么需要“卷积光圈”，而不只是采样低 Bloom Mip？

Ghost Remapping 在最简单情况下为 `G(q)=L(T(q))`，会保留源亮斑的形状。Gaussian Blur 可让其平滑，但均匀形状圆斑仍缺少有代表性的镜头结构。

Bokeh 的思想是以二维孔径函数作为模糊核，让一个点光源产生近似的**光圈响应形状**。设 `A(z)` 为取值 0..1 的光圈掩码，半径 `R`：

\[
K_R(\delta)=\frac{A(\delta/R)}{\int A(z/R)\,dz},
\qquad G_B(q)=\int G(q-\delta)K_R(\delta)\,d\delta.
\]

这表示对 `Ghost` 输出做卷积，**不是**把一张六边形贴图直接乘在 Ghost 上。后者只会裁切每个 Ghost 的画面位置，不会让每个源亮点变成六边形模糊核。

### 光圈 Mask 的生成与含义

- 圆形 Mask：半径 `r≤1` 内为 1，可用软边界；
- 多边形 Mask：由 5/6/7/8 条叶片边组成，等价于给采样偏移一个方向相关的最大半径；
- 可选 Mask Texture：灰度权重，允许模拟不规则叶片、中心遮挡或艺术化焦外层次。

起步建议使用程序化 6-blade Mask 或一张作者制作的灰度 Aperture Texture，两者**只需一种**即可通过 M4；不要求一起实现。

### 对每个 tap 如何加权

选择光圈域的采样偏移 `δ_j`，令采样坐标 `q + δ_j * R`，按 mask/importance 权重加权：

\[
\widehat{G_B}(q)=\frac{\sum_j w_j G(q+R\delta_j)}{\sum_j w_j + \epsilon}.
\]

- 若采样点均匀落在光圈区域内，`w_j` 可相等；结果是该孔径内的平均；
- 若采样范围为完整正方形，而 aperture 外为 0，则 `w_j=A(δ_j)`；
- 若采样使用 importance sampling，`w_j` 应包含 PDF 补偿，**不能同时按 Mask 重复加权两遍**；
- 随机/低差异采样可减轻规则采样伪影，但如果没有 temporal accumulation，必须确保模式在静态画面中稳定。

对于想要真正锐利的多边形边界，可先使用较多的 2D 样本、固定蓝噪声旋转，再比较静态与运动相机的稳定性；如果噪声多，不要第一反应加时间历史，它容易引入 Ghost 拖影。

## 算法 2：卷积顺序与形状一致性

有两种不同操作顺序：

A. `Blur(L)` 后再重映射：`G_A(q)=Blur(L)(T(q))`。

B. `Remap(L)` 后再卷积：`G_B(q)=Blur(L(T(q)))`。

对于 uniform affine scale 以及经过半径调整的**平移不变高斯核**，两种近似可互换。但对多边形光圈、各 Ghost 独立形状、Polar Warp 这种非线性变换，二者通常不等价。

**M4 推荐对已经生成的 Ghost 做独立 Aperture Blur**，保留不同 Ghost 的几何布局。若未来需要每个 Ghost 有完全不同的叶片形状与模糊半径，可能要将 Ghost 分组、分别渲染/模糊后再合成：这是后续扩展，不强迫当前多 pass 化。

实现上的简单权衡：
- M4 首版可以对整张 **Ghost-only** 输出纹理做一次 Bokeh；
- Warped Halo 可先不模糊或独立使用小半径普通模糊；
- Streak 在 M3 独立处理；
- Composite 时 `BokehGhost + WarpedHalo + Streak`，不对最终混合物做通用孔径卷积。

如果 M2 只输出一张 Ghost+Warped 混合 RT，M4 必须让 Debug/渲染路径至少能获得 Ghost-only 或按需单独写入 GhostRT；不要在现有 Feature 综合输出上默认把 Halo/色散全部一起卷进去。**此项属于 Agent 的数据流改造，而非 shader 算法实现。**

## 算法 3：颜色与真实感边界

- 不同 Ghost 应有不同大小、锐度、亮度、Tint；否则所有花纹一样，只像复制贴纸。
- Bokeh Blur 会与 RGB Chromatic 次序相互影响：先色散再模糊会把色边变软；先模糊再色散能产生清晰彩边。这里可选择一种并做 A/B；不用为了物理正确性强制固定顺序。
- 过大的 Bokeh Radius 会让画面变浑浊；通常让少数 Ghost 具有明显的多边形，其他 Ghost 保持小而弱，更可信。
- 光圈形状卷积只是**摄影启发式**，不能等同真实双反射光学响应。最终效果应按实际图片判断，而不是因公式更复杂就认定更好。

## Agent implementation instructions（仅框架）

1. 用户明确开始 M4 后再接 Bokeh 资源；若 Aperture Mask Texture 需要加载，使用现有 AssetRef / Material 纹理机制，不引入自定义 Asset Pipeline。
2. 添加 `FlareGhostOnly` 中间资源以避免把 Warped/Streak 全部模糊；必要时增加一个 `FlareWarpedOnly`，但优先 Debug mode 或 MRT 复用，避免无意义全屏开销。
3. `FlareBokehBlurPS` stub 输出黑色或输入直通；GPU capture 中验证输入确实是 Ghost-only；用户填写采样核后 Agent 不得修改。
4. Debug View 增加 `kBokeh`, `kGhostBeforeBokeh`, `kFlareFinal`；重要参数反射/保存/加载；默认 `_bokeh_enabled=false`，以便对照 M3。
5. 确保新的 `_bokeh_enabled=false` 时没有 Bokeh GPU pass；GPU capture 中不存在资源读写循环。
6. 代码/Shader asset 与 README 中命名、风格一致；无跨 view 静态持有中间 RT。

## Quality test matrix（开发者验收，Agent 提供数据）

| 输入/条件 | 期望 | 常见失败 |
|---|---|---|
| 单点白 HDR 亮源 | Ghost 为可控软边多边形 | 只是方形亮点乘了一张六边形贴图 |
| 双亮点、异色 | 分别生成 Ghost 且色彩不过度串扰 | 强度叠加爆白、RGB 权重未归一 |
| 路灯/霓虹/自发光 | 主体可识别但 Flare 不淹没场景 | 低阈值下整屏脏雾 |
| 边缘光源 | Ghost 渐隐、不出现重复边/角接缝 | CLAMP 越界形成整条边 |
| 黑色 / 常数 HDR | 黑色无 Flare；常数输入遵循 Prefilter 与卷积预期 | Kernel 未归一、暗部漏光 |
| Bloom on/off | Flare 可独立存在，关闭不影响 Bloom 基线 | 使用 BloomColor 二次提取产生鬼影 |
| Auto exposure / camera cut | 光源资格稳定、合成颜色域正确 | pre-exposure P 混用、闪烁 |
| 16:9、21:9、竖屏、奇数尺寸 | Bokeh / Halo 形状不扭曲 | 在 UV 空间当成等距坐标 |
| TAA + upscaler | 不出现明显抖动、重复锐化或错位 | source viewport/输出 size 不一致 |
| 多相机 / 资源重建 | 无串帧、无资源泄漏、无 RG validation error | 共享静态 RT / 旧 RGHandle |

## Progress
- [ ] Agent：加 Bokeh Pass、Ghost-only 资源、Debug/参数绑定；提交等待 Shader。
- [ ] 开发者：实现 Circle / Polygon / Mask Kernel 至少一种；验证卷积而非简单遮罩。
- [ ] 开发者：完成人眼观感评估并保留关闭 Bokeh 的 A/B 结果。
- [ ] Agent：回归、GPU 耗时和纹理占用记录（仅测量，不以性能为第一决策准则）。
- [ ] 开发者：验证表每项有截图或记录，明确标记 `ACCEPTED`。

## Decision Log / Surprises & Discoveries
记录哪种 Aperture Kernel、采样模式、Ghost-only RT 方案能满足要求；如果质量没有明显收益，应允许删除或保持默认关闭 Bokeh，而不是为了完成任务保留昂贵的无用 Pass。

## Validation — Independent Acceptance Criteria

1. PS 算法只由开发者编写；Agent 的 diff 不包含 Kernel/Mask 数学。
2. 单点 Ghost 从输入复制形状转为明显可控光圈轮廓，且正负 Scale 位置未被改变。
3. Warped Halo、Streak 的 A/B 不被新增 Bokeh 模糊破坏。
4. 所有 quality test matrix 有证据与结果，发现的问题分类为算法/绑定/输入亮度/预曝光/资源生命周期。
5. 相同场景中启用/禁用 Flare 不影响其他后处理（Bloom、ToneMapping、DoF、TAA、Upscaler）的基线语义。
6. 质量目标通过后才结束任务；最终性能数据作为观察结果，不强制提前优化。

## Known Follow-ups
- 如真实场景仍有高光细节不稳定，可研究更高质量 Prefilter、mip-aware sampling、轻量时间稳定策略；先单独量化问题再开新任务。
- 如确实需要更具镜头特性的复杂形变，可考虑离轴裁切的**艺术近似**，不要自行扩展为镜头光线追踪。
- 如需光学衍射星芒，可后续独立实现 Aperture FFT Glare，不混入 Streak 的已验收算法。

## Outcomes / Resume Protocol
待执行。恢复时只读 `README`、`progress`、本文件；M3 未 `ACCEPTED` 则停止。最终更新 progress 的 Outcomes，列出实际文件、算法 owner 的完成状态、截图、未解决问题及可重复的构建测试命令。
