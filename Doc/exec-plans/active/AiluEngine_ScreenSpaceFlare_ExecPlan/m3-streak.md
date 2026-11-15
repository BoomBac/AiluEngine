# M3 — Anamorphic Streak：多级定向滤波

> 分工：**Agent 仅负责可选 Streak Pass 链、RT ping-pong、参数/调试绑定；开发者实现所有滤波 PS 与权重公式。** 必须先通过 M2。

## Purpose
从 HDR Flare Source 生成平滑、长距离、方向可调的 Streak（摄影中的 anamorphic streak 或艺术化 lens streak），避免简单模糊造成的亮点断裂和硬尾巴。

## Scope
- Agent：增加可选 `FlareStreakPrefilter`、`FlareStreakFilter_0...N`、`FlareStreakComposite` 的 RenderGraph 结构；Pass 可变数量，但用固定的有界枚举/参数控制。
- 开发者：实现 `FlareStreakPrefilterPS`、`FlareStreakFilterPS` 和 Composite 数学。
- 支持方向、长度、强度、滤波层级、色调，且可禁用。
- 优先质量与调试性，先不做 Compute 优化、FFT 或硬编码平台特化。

## Non-goals / Architecture Constraints
- 不做严格物理衍射星芒；Streak 只是定向图像滤波，不宣称与光圈叶片衍射等价。
- 不依赖 Ghost 合成后的纹理作默认源；从单独的高亮 Prefilter 取样，避免将 Ghost 再拉成不自然的 Streak。艺术化配置可以额外提供输入切换，但不做第一版必需。
- Streak 的可视化和合成保持 pre-exposed HDR 域；关闭 Streak 时不产生该链任何 GPU Pass。
- Agent 不能把“先做一个 9-tap directional blur”的可视结果当作最终算法任务完成。

## Baseline / Target Outcome
M2 的 `FlareSource` 能独立产生高亮源；M3 在此基础上得到连续的水平、斜向或垂直线状光晕。一个很亮的点应形成两端衰减的长条，而不是由少数分离亮点拼成的线。

## Relevant Files
- `ScreenSpaceFlarePass.cpp`：Agent 新增 Streak 链与参数绑定；
- `PostprocessSettings.h`：新增 `_streak_enabled`、`_streak_intensity`、`_streak_length_px`、`_streak_angle_degrees`、`_streak_levels` 等，允许 Editor 调节；
- `screen_space_flare.hlsl` / `.alasset`：Agent 只追加空桩 pass，开发者填写数学；
- `progress.md`：最终截图和记录。

## Milestones / Current Milestone
只执行 M3；进入条件 M2 `ACCEPTED`。完成后由开发者验收，进入 M4。

## 算法 1：从 1D 卷积认识 Streak

对于一个像素 `q`，沿固定方向 `d` 采样输入高亮纹理 `L`：

\[
S(q)=\sum_{i=-N}^{N}w_i L(q+i\Delta d).
\]

- `d=(cos θ,sin θ)` 为**屏幕物理像素空间**的单位方向；
- `Δ` 为像素步长，转 UV 时使用 `d_uv = (d_x/W, d_y/H)`；
- `w_i≥0` 并归一化 `Σw_i=1` 时滤波本身不会随 tap 数让均匀场变亮；
- `_streak_intensity` 再独立决定与最终画面的加法能量，而不是往滤波权重里隐藏一个累加倍数。

如果使用一个很大的 `Δ` 和少量 tap，会得到离散亮点而非连续条纹；使用很小的 `Δ` 和很多 tap 又会非常昂贵。这是多级滤波的原因。

### 1D 对称核与能量

例如最低级可采用 `w_{-3...3}=[1,2,3,4,3,2,1]/16` 这样的对称核（此数组只是教学示意，**不是推荐的最终镜头形状**）。纯黑输入输出必须是黑；均匀 HDR 输入应保持均匀，不能因为多 Pass 被重复加亮。

**质量验收首先核对均匀输入**。Streak 源的 Prefilter 可能已经筛掉低亮；为验证滤波守恒，应单独临时构造常数输入测试滤波 Pass。

## 算法 2：多级（Progressive）方向滤波

与其一次性做几百 tap 的全长卷积，通常使用多次小核，每次增大采样间距。定义：

\[
S_0(q)=L_{flare}(q),\quad
S_{j+1}(q)=\sum_{k=-K}^{K}w_{j,k}\,S_j(q+k\Delta_j d),\quad
\Delta_j=\Delta_0\,2^j.
\]

每级仅需固定少量样本，但组合后的有效支持范围随着级数快速扩大。这类似多尺度 Kawase / directional blur 的思想，**不等价于某种精确单次卷积核**，具体最终形状由每级核的卷积组合决定。

假设 3 级 `Δ=[1,2,4]` 像素、各级 `K=3`，最大采样支持大致拓展到 `±3(1+2+4)=±21` 像素；若分别作用在低分辨率纹理上，换算回全分辨率的支持范围还要乘以缩放比。

### Pass 拆分

推荐按下列数据流组织（Agent 只实现外部 RT 与调度）：

```text
FlareSource
    |
    +--> StreakPrefilter (可选更严格的亮度/颜色选择)
             |
             v
         StreakFilter_0 ----> StreakRT_A
             |
             v
         StreakFilter_1 ----> StreakRT_B
             |
             v
         StreakFilter_2 ----> StreakRT_A (下一版本 / 另一个 pass)
             |
             v
         Streak Result ─────> HDR Composite
```

重要：上面的 `RT_A/B` 是概念上的 ping-pong。实际 RenderGraph 应生成并消费正确的版本化 handles；如同一个物理纹理被某阶段写入，下一阶段作为 SRV 读取，不能在**同一** pass 里读写同一子资源。若 RG 的逻辑资源版本和实际生存期复用不确定，优先使用各 Pass 独立 transient RT，验证后再研究 aliasing。

### 动态参数绑定

每个 Stage 至少需要：
- `_StreakTexelSize` = 当前**输入纹理**的 `1/width,1/height`，不是 Scene 最终 viewport 纹理尺寸；
- `_StreakDirection` = 像素空间归一化方向；
- `_StreakStepPixels` / `_StreakStageIndex` / `_StreakLevelCount`；
- `_StreakIntensity`（建议只在最终合成阶段生效）；
- `_StreakTint`（决定最终颜色，能选浅蓝或偏暖）。

不能把 `θ` 直接转成 UV 单位方向 `normalize(float2(cosθ,sinθ))` 后直接乘同一 TexelSize 的单个 scalar；正确做法是**先在像素空间确定方向，分量分别按宽高换成 UV**。

## 算法 3：避免简单多级低通的“胖光带”

多次普通 Gaussian 导致视觉主要像一条宽泛的 Glow，而不是从亮点向外延伸的细细长线。改善方式：

1. 保持输入 Prefilter 较高的局部对比（但仍使用稳定阈值）。
2. 某些 Stage 以小权重保留中心像素；更远偏移使用更低权重，不要每一层机械保持一个宽峰。
3. 可将窄且亮的短 Streak 与宽但弱的长 Streak 两条响应加权合成，模拟核心+尾部的形态（这需要额外通道或数个 pass，仅在质量确有收益时启用）。
4. 如果希望有 6 条星芒而不只水平光线，做多个角度方向滤波并合成，**但这是艺术化 Starburst 近似**，不是精确衍射。

### 色散与 Streak

可用三通道独立的轻微方向长度/强度变化，或沿线方向做低强度色彩梯度；避免红绿蓝长距离完全错开造成霓虹锯齿。推荐 M3 先用单一 Streak Tint，确认形态后再加入单独的色散控制；不要照搬 Ghost 的径向色差偏移。

### 极亮点与 HDR 过曝

输出应保持线性 HDR，并由 Composite intensity 控制。不要在滤波内部 clamp 到 [0,1]；否则高亮亮点会失去峰值梯度，整条拖尾像固定亮度的硬贴图。若特别高的输入让 HDR16F 溢出，请确认输入场景域、有限值策略与必要的强度限幅，不要在 Tonemapping 之后做 Streak。

## Agent framework instructions（严格无算法）

1. 加 Streak 相关 `APROPERTY`，保留关闭默认值。新 Stage 的 Shader pass 元数据用 `FullscreenVSMain`；PS 空桩返回黑或将输入直通（两者作为滤波调度验证时通过 Debug 区分）。
2. 资源以 `FlareSource` 尺寸为基准，可选 1/2 再缩小；分辨率/Level 改变时准确重新分配。
3. `StreakFilter_j` 用固定 material 并逐 pass 更新常量即可；不要每帧新建 `Material` 或基于 pixel shader 内容推断阶段。
4. 连接 Features 和 Streak 在 HDR Composite 的不同输入；允许独立开关；M2 的 Ghost/Halo 不可因新 pass 接入而改变。
5. 在 Frame Debug 中能看到每级 StreakRT 并给 Debug View 添加 `kStreakPrefilter`, `kStreakLevel`, `kStreakFinal`；Level 选择为参数而非创建无数 RT。
6. Agent 对 shader 算法的职责仅限于确认绑定常量与 Texture slot 正确，记录不匹配给开发者。

## Progress / Decision Log
- [ ] Agent 完成 Streak Pass 链、编译、资源可捕获；给用户交接空桩。
- [ ] 开发者通过单级有界 1D 卷积验证基本方向与归一化。
- [ ] 开发者实现多级递增距离滤波，形成连续可控长条。
- [ ] 开发者验证颜色、长度、不同分辨率、HDR 合成与 M2 回归。
- [ ] 开发者明确接受 M3；更新 progress。

## Surprises & Discoveries
- 若某级滤波在 RenderGraph 中出现旧版本句柄或纹理状态错误，Agent 修复数据流，不允许用 Shader `if` 绕过错误。
- 若多级滤波无论如何都呈现胖宽带，先从滤波核和响应形状分析，不提前引入 FFT。

## Validation — Acceptance Criteria

1. 单点 HDR 亮源在水平和 ±45° 方向形成连续、两端衰减的亮线；非方形 viewport 中角度不变形。
2. 增加 `_streak_levels` 或 `_streak_length_px` 能延长有效拖尾；无断裂、周期纹、硬边、明显 banding。
3. 常数/黑色输入满足无异常增益与零响应；多光源产生重叠但不因 Pass 数任意倍增。
4. 从 1920×1080 切到 1280×720 和奇数分辨率仍正常；GPU capture 无 SRV/RTV 冲突。
5. Debug 可以单独观察每级 Stage 和最终 Streak；关闭 Streak 时没有新增 GPU 事件。
6. Agent 无光学算法改动；开发者本人给出最终视觉 PASS。

## Known Follow-ups
M4 将对 Ghost 做有形状的 Aperture/Bokeh 卷积，Streak 尽量**不接** Bokeh Blur，以免细长拖尾被磨成宽光带。

## Outcomes / Resume Protocol
待执行。只读 README/progress/M3；确认 M2 已 ACCEPTED；如果 Shader Owner 尚未填写，Agent 在 `WAITING_FOR_SHADER` 停止，不得代写。
