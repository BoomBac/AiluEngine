# 融合 ToneMapping 的轻量 HDR Color Grading

日期：2026-12-16。证据等级：源码分析；按用户要求仅实现，未构建、未执行运行测试、未采图或视觉验收。

## 问题与背景

环境风格创作需要可保存、可实时编辑、可由 Agent 配置的统一调色入口。原链路有曝光、Bloom、ACES/AgX/Standard 和输出 Gamma，
没有独立的调色设置。若为调色增加全屏 Pass，就需要额外颜色目标、完整画面读取/写入和调度；这些成本并不是解析调色所必需。

现有 `PostprocessStack` 在 DOF、Lens Flare、Bloom 之前测光，ToneMapping 随后读取 HDR 颜色，乘以 `exposure / GetPreExposure()`。
场景预曝光只用于数值域管理，不能把预曝光后的纹理直接当作最终显示曝光域，也不能为了调色再次乘曝光。

## 根因与分析过程

调色需要的是已曝光的线性颜色，ToneMapping 已经在同一像素拿到它，因此可以直接插入已有 Shader。
Auto Exposure 的直方图读取上游颜色，而不读取 ToneMappedColor；只在 ToneMapping 内改变颜色不会形成曝光反馈。
Volume、ScenePostprocessVolumeComponentDocument 和 Prefab 都保留同一个 `PostprocessSettings`，新增反射字段可以复用现有数据流。
结构化反序列化的缺失字段检查保留构造默认值，所以不需要给旧场景增加迁移步骤。

这些是源码事实；不同环境下的主观调色质量和 GPU 时间没有实测证据。

## 实现机制与颜色空间

```text
Scene HDR（可能已预曝光） ──→ 上游测光
          ↓
DOF / Flare / Bloom
          ↓
乘 display exposure / pre-exposure（现有唯一曝光换算）
          ↓
White Balance → Color Filter → Contrast → Saturation → Lift / Gamma / Gain
          ↓
None / ACES / AgX / Standard → 现有 Output Gamma → 原有输出处理
```

所有调色计算在线性 Rec.709/D65 RGB 域进行，不做 sRGB decode/encode。Color Filter、Lift、Gamma、Gain 的 RGB 都是线性控制系数。
`color_grading.hlsli` 不读取曝光、纹理或历史，后续可以作为 LUT 烘焙的解析参考，而不引入新的后处理架构。

### White Balance

以 D65 的 xy=(0.3127, 0.3290) 为中性锚点。Temperature/Tint 是 [-100,100] 的相对美术控制，不是 Kelvin。
Temperature 正值增大 x、沿局部 daylight locus 斜率调整 y，产生暖色；Tint 正值降低 y，产生偏品红的效果。
CPU 每次 draw 计算目标白点：

```text
x = 0.3127 + 0.0005 * temperature
d(x) = 2.87*x - 3*x*x - 0.27509507
y = 0.3290 + d(x) - d(0.3127) - 0.0003 * tint
XYZ = (x/y, 1, (1-x-y)/y)
ratio = Bradford(XYZ_target) / Bradford(XYZ_D65)
RGB_out = M_inverse * (ratio * (M * RGB_in))
```

M 是 Bradford XYZ→LMS 和 Rec.709 RGB→XYZ 的乘积，反矩阵在 Shader 中显式列出。这里从 D65 变换到美术目标白点以制造色调，
不是估计场景光源后消除其颜色。线性 Bradford 依据 [ICC.1:2022 Annex E](https://www.color.org/specifications/ICC.1-2022-05.pdf)。
中性白平衡跳过矩阵往返，避免浮点舍入影响原图。

### Contrast 与 Saturation

令 Y 为 Rec.709 亮度。Contrast 使用 `Y' = 0.18 * exp2(log2(Y / 0.18) * contrast)`，然后对 RGB 统一乘 Y'/Y，
保持色度，围绕中灰展开或压缩亮度范围。Y 的 1e-6 软下界只用于避免 log(0)/除零；原 RGB 参与倍率计算，所以黑色仍是黑色。
Contrast=0 时非黑像素向中灰靠拢，极暗区域因软下界有平滑过渡。Contrast=1 直接跳过。
Saturation 使用 `lerp(Y.xxx, RGB, saturation)`；0 为灰度，1 为中性，2 增强色彩。超饱和产生的负通道在后续下界保护中归零。

### HDR Lift / Gamma / Gain

不使用 `pow(saturate(color + lift), 1/gamma) * gain` 一类限定 LDR 的公式。
先基于 LGG 输入亮度定义 `t = Y / (Y + 0.18)`，让任意正 HDR 亮度平滑映射到权重域，但不压缩实际颜色：

```text
shadow = (1-t)^2
midtone = 4*t*(1-t)
highlight = t^2
color += 0.18 * lift_rgb * shadow
color *= exp2(log2(gamma_rgb) * midtone)
color *= lerp(1, gain_rgb, highlight)
```

三个权重都使用修改前的同一亮度，避免前一个旋钮改变后一个旋钮的控制区间。
Lift 是暗部线性偏移，允许抬黑；Gamma 是中间调亮度倍率，在 Y=0.18 时权重为 1，大于 1 提亮，小于 1 压暗；Gain 偏重高光。
这是一套美术 tonal controls，不是传统 LDR LGG 的精确复刻，各区间有平滑重叠。Gamma 不执行输入或输出传递函数转换。
已有 ToneMapping Gamma 保持原实现，Inspector 显示为 Output Gamma，避免语义混淆。

调色只约束负值下界，不对 HDR 做 saturate；高光压缩仍由所选 Tone Mapping 负责。
完全中性的设置在任何裁剪前原样返回；关闭时外层直接绕过调色。

## 编辑与 Agent 使用

在 Postprocess Volume Inspector 的独立 Color Grading 折叠区中勾选 Enabled 即时生效；Reset 恢复全部默认并关闭调色。
Color Filter 使用已有原生颜色选择器，LGG 使用有界 RGB 输入；控件复用公共布局、字体及主题，未增加专属 Light/Dark 色值。

| 字段（前缀 `_settings._color_grading.`） | 默认 | 范围 / 含义 |
| --- | --- | --- |
| `_enabled` | false | 独立启用 |
| `_temperature` / `_tint` | 0 / 0 | [-100,100]；正值暖色 / 品红 |
| `_color_filter` | [1,1,1] | 每通道 [0,4]，线性倍率 |
| `_saturation` / `_contrast` | 1 / 1 | [0,2] |
| `_lift` | [0,0,0] | 每通道 [-1,1]，暗部偏移 |
| `_gamma` | [1,1,1] | 每通道 [0.2,3]，中间调亮度 |
| `_gain` | [1,1,1] | 每通道 [0,4]，高光倍率 |

通过 `reflection.get_type_schema` 查询 `Ailu.ECS.PostprocessVolumeComponent`，使用现有 `scene.set_property` 或事务设施写上述稳定路径。
向量值使用三个数的数组；Automation 拒绝错误类型、非有限值和越界值。渲染上传另做有限值回退和范围钳制，保护直接脚本赋值或异常资产数据。
设置属于场景组件，不另存隐藏全局状态；沿用场景 dirty/save 和 Prefab 文档序列化路径。AiluHeadTool 已生成新类型、属性和序列化包装。

可从中性值开始，启用后将 Temperature 调到 15～25 获得暖色方向，或调到 -15～-25 获得冷色方向；再小幅调整 RGB 暗部与高光。
这是参数方向说明，不是已在项目场景中验收的预设，最终外观还依赖曝光、场景光照和 Tone Mapping 模式。

## 性能原理与工程权衡

复用 ToneMapping 的纹理采样和输出写入，新增成本主要是 ALU、少量 uniform 分支及 6 个 float4 常量，共 96 字节 Shader 参数。
相对于独立调色 Pass，省去一张中间颜色目标、一次全屏 draw 和一次完整颜色读写；对 N 像素、每像素 B 字节的中间目标，
避免的逻辑读写约为 2*N*B 字节，不能据此认定实际显存流量或帧时间同比下降。
白点坐标和 LMS 比例在 CPU 上每次 draw 算一次，避免按像素重复计算；不为几个标量引入缓存、全局单例或新 GPU 资源。
关闭时 uniform 分支跳过调色 ALU，但 Shader 仍有上传常量及分支成本，因此不宣称零成本。全中性同样直接返回。

解析模型比 LUT 增加像素 ALU，但无需 LUT 烘焙、更新、插值和资源寿命管理，适合当前轻量范围。
高饱和或极端白平衡可能出现负通道下界裁剪；没有 gamut compression、宽色域工作空间或完整 OCIO 色彩管理。
强 Contrast 可能放大高光，并在最终 R11G11B10Float 输出上遇到既有格式上限；无上界 HDR 裁剪并不代表浮点格式无限范围。

## 实际效果与证据边界

源码确认：新增设置、反射生成、Inspector/Reset 和 Automation；调色在现有 ToneMapping 内，无新增 RG Pass、纹理或测光依赖。
源码确认：禁用和中性旁路保留原处理路径；旧场景省略字段时保留默认值；场景和 Prefab 复用嵌套设置。
实际画面、重载往返、Light/Dark 输入表现、Shader/C++ 编译和 GPU 性能均未运行验证。本次按用户“实现即可，不需要验收”结束，
不能把这些源码结论描述为已通过运行测试或视觉验收。

## 可迁移的经验

小型逐像素运算先寻找已有数据已经驻留寄存器的阶段，通常比新建全屏 Pass 更便宜。
先明确测量域、存储域和显示域，再安排非线性操作，避免预曝光或自动控制反馈错误。
默认中性既需要数学恒等，也要防止矩阵舍入和保护性 clamp 破坏恒等；显式旁路能保留旧工程表现。
HDR 可使用有界亮度生成控制权重，而不把 HDR 颜色本身限制到 0～1。

## 源码索引

- `Engine/Inc/Render/PostprocessSettings.h`：`ColorGradingSettings`、`PostprocessSettings`。
- `Engine/Src/Render/Features/ToneMappingPass.cpp`：白平衡准备、参数保护、按值捕获上传。
- `Engine/Res/Shaders/hlsl/PostProcess/color_grading.hlsli`：各独立调色函数。
- `Engine/Res/Shaders/hlsl/PostProcess/tone_mapping.hlsl`：曝光后、Tone Mapping 前的融合调用。
- `Engine/Src/Render/Features/PostprocessStack.cpp`：设置传递和上游测光顺序。
- `Editor/Src/Inspector/ComponentEditors/PostprocessVolumeComponentEditor.cpp`：原生编辑入口与 Reset。
- `Editor/Src/Automation/AutomationReadModel.cpp`：Agent 稳定参数路径。
- `Engine/Inc/Objects/Serialize.h`：嵌套反射结构和缺失字段处理。
