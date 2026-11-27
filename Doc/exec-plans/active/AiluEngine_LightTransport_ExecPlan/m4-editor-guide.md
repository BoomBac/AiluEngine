# M4 编辑器操作指南

本入口给固定 Surfel 点集填充**线性 HDR 辐照度 E**。不预乘接收面 albedo，不保存曝光或 tone mapping 后的颜色。
本轮止于 M4；硬件 DXR、GPU 图像和实际视觉效果未验证，按 D12 豁免。数值和业务验证结果见 `m4-results.md`。

后续异步更新：以下 Fill 操作现返回请求已提交；全局进度面板显示采样进度并通知完成/失败/取消，关闭 Inspector 仍继续更新。
当前调度/通知边界见 [CPU Jobs 补充](followup-async-cpu-tracing/README.md)；原 M4 验证证据保持历史记录。

## 1. 准备场景与固定点集

1. 执行 `cmake --build --preset build-debug`。Debug 编辑器通常位于
   `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`。
2. 打开静态场景，选中带 `SurfelGIComponent` 的实体；没有时通过 Inspector 的 Add Component 添加该组件。
3. 在 **CPU Static** 区设置 **Sample Spacing**，点击 **Rebuild Surfels**。确认状态 Ready、点数大于 0。
4. 后面的三种 lighting A/B 保持这份点集；切换填充时不要重新点击 Rebuild Surfels。
   修改间距、重新放置或切换场景会使原参考结果失效。上限为 4096 点，超限请求明确拒绝。

CPU Reference 当前支持静态、不透明、无纹理的 StandardLit 网格，常量 albedo/roughness/metallic。
动态或蒙皮网格、纹理（包括未解析的纹理 GUID）、透射、各向异性及真实 Scene 提取中的发光材质会明确失败。
纯 CPU 数值 fixture 的 emissive triangle 支持不代表 Editor Scene extraction 已支持发光材质。
点光/聚光的 Source Radius 和方向光的 Angular Radius 必须为 **0**；非零尺寸不被偷偷改成 delta 光源。
单选 Point 或 Spot 时，在 Light Inspector 下方的 **Source Radius** 右侧数值框直接输入 `0`；两者的多选也支持这个字段。
Directional 的 **Angular Radius** 现在也允许输入 `0`。修改灯光后重新执行 **Fill Current Mode**，无需重新放置 Surfel。
矩形面积光支持；disc 不支持。Manual/Gradient 不需要这些场景材质能力。

## 2. 恒定场

展开 **Reference Lighting**，将 **Fill Mode** 选为 **Manual Constant**。
输入线性 RGB，例如 `(1, 0.25, 0.1)`，点击 **Fill Current Mode**。
所有点得到相同 E，`sample_count=0` 表示人工来源。

成功后自动启用 Draw Surfels / Debug Irradiance，并选择 **Raw Irradiance**。
Exposure 只影响圆盘显示，不影响导出。Sample Count 显示为零是正确结果。

## 3. 解析梯度

选择 **Analytic Gradient**，设置世界坐标 axis，以及 RGB scale、offset，再点击 **Fill Current Mode**。

```text
E(position) = max(0, offset_rgb + scale_rgb * dot(position, axis))
```

例如 axis=X、scale=`(0.25,0.1,0)`、offset=`(1,1,0.5)`。
结果仍为人工场，`sample_count=0`。负值截零是这条解析函数的定义；非有限输入或计算溢出会失败。
填充不会修改点的位置、法线、ID、顺序、surface ID 或 spacing。

## 4. CPU 单次间接参考

1. 选择 **CPU Reference**。默认 **Opaque GGX Single Surface Scatter** 使用实际共享不透明 BSDF，包含 glossy 分量。
   **Lambert Reference** 是明确选择的纯漫反射解析参考模型，不宣称与 StandardLit GGX 相同。
2. 设置 Samples Per Surfel、Seed。默认 4096 spp；可先用 64/256 spp 预览，少量点可提高到 16384 spp 或更高。
   总预算最多 **16,777,216 samples**；点数×spp 超出当前预算会拒绝，不会截断点集。
3. 需要恒定环境时，勾选 **Constant Environment**，输入线性 **Environment RGB**，例如 `(1,1,1)`。
   这是显式参考环境，**不会读取场景的 sky texture、procedural sky 或 CDF**。默认关闭；无光源且关闭环境时结果为零。
4. **Environment NEE** 控制环境的配对采样技术；关闭后保留 BSDF 终止环境贡献。
   Max Ray Distance、Ray Offset 是世界单位；小尺度/薄片场景需选择合适 offset。
5. 点击 **Fill Current Mode**，请求提交后可继续操作。全局通知显示已完成/总 samples，完成后界面报告点数、耗时、min/max 和错误。

这里计算接收点之后**恰好一次其他表面散射**：排除接收点初始可见环境、直接灯光及初次命中的 emission；
首次发光表面仍可反射，散射后的终止 emission/environment 会计入。Direct/Full 模式尚未提供。
每次 Fill 从 sample index 0 重新计算并完整替换，不是渐进累积；相同点集、snapshot、seed 和设置可以复现。
当前采样使用 JobSystem 异步执行；主线程输入提取/BVH 准备仍同步。没有独立中途取消按钮，Reset/Clear/场景或点集失效会取消请求。
请求运行中拒绝重复提交；失败保留上一份完整 lighting，不发布部分点。

## 5. 导出、重置与失效

- 填充成功后设置 CSV Path / JSON Path，点击 **Write CSV** / **Write JSON**。
  默认在 `F:/AiluEngine/TestArtifacts/SurfelReference/`；可改为其他可写路径。
- 导出包含每点 stable ID、position、normal、E、真实 sample count，以及 mode/profile、seed、settings、scene/point revision、hash 和统计。
  JSON 的 64 位 revision/hash 为十进制字符串，避免 JavaScript 精度损失；JSON 是复现完整配置的推荐格式。
- **Reset Fill** 清零 E/sample count 并清除参考结果，保留点集。**Clear Fixture** 清除点集。
- 配置和填充结果是当前会话的 CPU 数据，不写入场景资产。保存场景不会保存 E 缓存；重启需重新放置/填充。
  CSV/JSON 当前用于导出记录，没有自动导入入口。
- 选择 Fill Mode 只改变下一次请求；已应用结果仍按它原来的 mode/provenance 显示。切换后需 Fill 再导出。
- 场景切换、点集变化会重置或使旧结果失效。场景 EditRevision 变化会保守标记 stale，导出需先重新填充；
  这也可能由可序列化的 Debug 参数编辑触发。相机移动和普通上传不重新积分。
- 磁盘导出先写临时文件，再原子替换目标；失败保留此前完整文件。完整错误会写入 Output/log。

## 6. 查看与重建边界

原始 E 可通过现有 Debug 圆盘和导出检查。Debug 圆盘不是空间重建结果。
当前 Deferred 已绑定 runtime 48B Surfel buffer，但 `deferred_lighting.hlsl::SampleSurfelIrradiance` 仍直接返回 false。
这是用户自定义的重建入口；本轮没有实现或修改它。因此不能期待填充按钮直接使最终场景出现重建后的 GI。

Inspector 使用原生控件和两主题共用 helper。Dark/Light 的视觉、hover/pressed/focus 及真实原生点击仍需人工检查；
Editor RPC 业务验证和 CPU 数据验证不等于原生输入或视觉验收。

## 7. 本轮复现与人工检查

独立测试项目：
`F:/AiluEngine/TestArtifacts/LightTransport_M4_20261126/editor-run/project/LightTransportM4.ailuproject`。
它含白地面、红方块和 Surfel 组件；CPU Reference 可显式使用常量环境 `(1,1,1)`。
测试产物与最终命令见 `m4-results.md`。

人工依次验证三种模式、圆盘原始颜色、导出数值、Reset、错误保值，以及 Dark/Light 下控件状态和窄 Inspector。
保持同一点集，比较导出中的 geometry hash、stable IDs、positions/normals/count；它们应不变。
验证结束前无需进入 M5。本轮交付后停止，等待人工反馈。
