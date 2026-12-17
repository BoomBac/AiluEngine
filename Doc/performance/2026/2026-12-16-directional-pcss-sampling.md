# 方向光 PCSS：大半影采样误差与画质成本

日期：2026-12-16。此案例以消除条带为目标，增加了采样工作量；没有实测 GPU 耗时，不宣称性能提升。

后续预算对照已将默认值收缩为 32+32；本文保留 64+128 阶段的历史分析与证据。
当前预算选择见 [PCSS 采样预算](2026-12-16-directional-pcss-budget.md)。

## 问题与背景

方向光级联阴影使用正交投影，PCSS 先搜索遮挡物，再按接收面与遮挡物的世界距离、太阳角半径计算过滤范围。
原版本搜索和过滤都使用同一固定 32 点盘。太阳角增大后，整个物体的轮廓会在多个偏移位置重复出现。
Highcourt 中细长装饰物阴影和建筑边缘可稳定复现该现象。此前的接收面深度校正不能消除这种积分采样误差。

## 根因与分析过程

固定偏移集合相当于对多份平移后的硬阴影求平均。相邻像素使用相同偏移，单次采样的误差便在空间上相关，
稀疏采样会显出可辨认的轮廓。搜索和过滤共用分布又会让半影估计与可见性误差相关。
这不是简单的屏幕单方向模糊；圆盘在光源空间采样，地面和相机投影本来就可以产生方向性拉伸。

初次实现逐像素旋转时误用了 `_ScreenParams.xy`。源码确认它们是分辨率倒数，`.zw` 才是实际尺寸。
错误读取使大部分像素得到相同种子：仅提高样本数虽有改善，仍能看见层次。修正后重新采集了最终证据；
根目录 `after-*` 属于这个中间版本，最终结论只使用 `final/`。

## 方案与性能原理

- 遮挡搜索使用 64 点，保留中心点以捕获比搜索盘内环更细的遮挡物；其余点覆盖完整盘面。
- 过滤使用 128 点，按面积分布的半径与 golden-angle 角度构建圆盘。
- 用 raster pixel 坐标生成 interleaved gradient noise，搜索与过滤使用不同偏移的种子，再旋转各自圆盘。
- 种子不包含帧号。静止画面不主动逐帧换噪声；TAA 可以进一步降低空间颗粒。
- 原有 Reversed Z、太阳角、接收面校正、越界处理和 PCF 最小重建范围均保留。

这样将连贯的轮廓误差分散成局部颗粒，并以更多采样降低误差幅度。只增加固定盘的点数不能根本解决空间相关性。
unroll 的基盘表达式可进行常量折叠；逐像素旋转使用少量点积。这里是源码机制分析，未进行 GPU ISA 或寄存器分析。

## 工程权衡

最大逻辑纹理采样数由 32+32=64 增至 64+128=192，是原来的三倍；越界跳过、缓存命中、指令调度等会影响实际耗时，
不能把这个数字直接称为 GPU 时间三倍。没有新增纹理、pass、历史或 CPU/GPU ABI 字段。
代价还包括更多 shader 指令与潜在寄存器压力；本次未测量这些成本。固定种子的空间噪声在 AA 关闭时依然可见，
尤其在极宽半影下。TAA 和相机运动可能改变它的表现，不能因为静态图片更平滑就宣称所有运动均稳定。

没有引入独立阴影时序滤波器或后置模糊 pass：它们需要新的历史、重投影与跨边缘约束，超出本次局部修复范围。

## 效果与验证

证据根目录：`F:/AiluEngine/TestArtifacts/pcss-large-penumbra-20261216-01/`。
使用用户指定的 Debug Editor，加载 `project://Castle/Highcourt.almap`，engine resource root 显式指向当前源码。
同一 SceneView、1408×832、render scale 1、SR Off，比较角半径 0.265°、3°、5°，AA Off，每组 4 帧。
基线是保存的原 shader；最终版本是 `final/shadow.hlsli`，源文件与临时基线切换在 finally 中恢复。

- shader：PCSS/PCF × 普通深度/Reversed Z × 前向/延迟均编译通过；最后 `.zw` 修正后的四个 PCSS 组合重新通过。
- Debug：`cmake --build --preset build-debug` 通过；同时构建了新增太阳角 Automation 字段。
- 图像：检查实际 ToneMapping 输出；5° 基线成排轮廓明显，最终版 AA Off 下已打散，残留细颗粒；TAA 下更平滑。
  对照图为 `comparison-5deg.png`。该结论是选定视角的图像检查，不是用户交互式视觉签收。
- 静止：ROI `(400,50,700,600)` 的 8-bit RGB 首末帧 RMS，5° AA Off 旧版 0.0587、新版 0.0582，P99 均为 0；
  TAA 8 帧首末 RMS 0.4880、P99=1。这些是静止波动指标，不是图像正确性误差或画质提升百分比。
- 连续性：manifest 按 capture_index 排序后检查，所有对照组及补采序列 engine_frame 连续。
- 小位移：`final/motion-verification/after-motion/session_2/` 为 96 帧，实际仅两种 pose，位移约 0.0153 m；
  最差相邻帧为 71→72，未对齐 ROI RMS=1.7756、P99=2。截图检查未见重复轮廓重新出现。
  此序列不能作为连续扫视、级联切换或大范围运动稳定性的验收；前两次 24 帧捕获没有实际位移，也不算移动证据。

采集负载没有进行独立帧率/性能测量。未覆盖全场景、其它相机、其它太阳方向、所有级联接缝或长时间运动。
所有运行时太阳角、相机和 AA/SR 设置均恢复，没有保存测试场景；关闭了本次启动的 Editor。

## 可迁移经验

当卷积或可见性采样出现“多份物体轮廓”，先检查相邻像素是否重用同一稀疏样本集合，而不是只增加模糊半径。
搜索和重建阶段可用不同样本分布去相关；同时要核对种子的坐标单位和分辨率约定。
验收必须核对 capture 元数据：发出了移动命令不代表选定帧真的包含移动，异步 manifest 也不一定按帧序写入。

## 源码索引

- `Engine/Res/Shaders/hlsl/shadow.hlsli`：`CascadePcssDisk`、`CascadePcssRotation`、`SampleCascadePcss`、`ApplyCascadeShadow`。
- `Engine/Src/Render/Renderer.cpp`：`_ScreenParams` 的 inverse-size/size 布局。
- `Editor/Src/Automation/AutomationReadModel.cpp`：`LightComponent._light._angular_radius` 有限值和 0–5° 范围校验。
- `Engine/Src/Render/SceneRenderPreparation.cpp`：方向光角半径上传到 `_LightParam0`，没有新增 CPU 参数。
