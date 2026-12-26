# SceneView 高级视口玻璃：复用共享 Backdrop Blur

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-25 |
| 类型 | GPU / UI / Backdrop |
| 核心思路 | 保留共享模糊，单个材质按圆角距离场处理面板与边缘，不引入额外渲染目标或模糊轮次 |
| 证据等级 | 实机 GPU 测量与原生窗口抓帧 |
| 状态 | 已实现，默认 A+B；DX12 Debug 实机通过 |

## 1. 问题与背景

统一 SceneView 左右工具与 Camera/Cloud Region 面板后，浅色主题基础 tint 已调为 0.60（深色 0.88），但面板仍显平坦。目标是大面板增加磨砂的局部可读性、轻量边缘光和阴影，小工具栏增加只在圆角内缘产生的微透镜效果，而不扩大共享模糊的成本或扭曲文字。保留原面板交互、主题及强调色。

## 2. 设计与成本模型

- 原版已经有共享 backdrop blur；为各面板重复生成模糊纹理会增加带宽、纹理及调度。新版复用现有 `_frame_backdrop_blur_cache`，每个玻璃 pixel shader 仍为一次 backdrop 纹理采样。
- A：`kBackdropGlassPanel`，局部亮度守卫仅在文字可读性需要时提高 tint，约 1px 圆角边缘高光、3px 内阴影、7px 外阴影。
- B：`kBackdropGlassLens`，由圆角 SDF 法线生成最大约 1.5px 的采样偏移，4.5px 内缘带向内淡出至零，约 4px 外阴影。中心采样坐标保持不变。控件/文字是独立前景绘制，不参与 backdrop 折射。
- 绘制四边形扩展受 backdrop UV 源边界约束，不改变 hitbox 或布局。新材质失效时回退主题纯色。
- 没有新 RT 或新 blur pass。增加的开销为局部 SDF、亮度/边缘处理和小范围外阴影覆盖，并非纯粹零成本。
- 模式 `EditorStyle::_viewport_glass_mode`：0 基础共享模糊，1 A，2 B，3 A+B（默认）。B1Dark/B1Light 主题 JSON 显式记录默认值。

## 3. 实机 A/B

BoomBac RTX 5070、DX12 Debug、独立窗口 Editor，BackBuffer 2560×1392，B_light_snow 测试 fixture，同一场景、视角、选择、曝光。每主题依次 0/1/2/3/0 复测，稳定 2.5s 后每隔约 0.3s 取得 7 次 `UI.Record` GPU rolling average，报告其中位数。其范围是整段 UI GPU 记录（含原模糊等 UI 绘制），不是独立单个玻璃 draw 的耗时，也不是 7 帧原始独立时间。

| 主题 | 0 原版 ms | 1 A ms | 2 B ms | 3 A+B ms | 0 复测 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Dark | 0.13446 | 0.13315 | 0.13602 | 0.13411 | 0.13648 |
| Light | 0.13430 | 0.13776 | 0.13596 | 0.13359 | 0.13452 |

Dark 模式 0 初次范围 0.13362–0.13676ms，复测 0.13382–0.13980ms；Light 模式 0 初次范围 0.13347–0.13444ms，复测 0.13395–0.13617ms。模式 3 落在重复测量波动内；只能说明当前场景未测出显著额外 UI GPU 成本，不可据此宣称负优化或严格零开销，也没有独立微透镜时钟结果。

左工具栏 B 相对模式 0 的 RGB 绝对差值（8-bit 标度）：

| 主题 | B 边缘5px | B 中心 | 0复测边缘 | 0复测中心 |
| --- | ---: | ---: | ---: | ---: |
| Dark | 5.21 | 0.21 | 0.08 | 0.05 |
| Light | 2.78 | 0.14 | 0.06 | 0.03 |

边缘相对中心发生了显著变化，包含边缘光、阴影和折射，不能用于单独估算几何折射位移。实测天空背景较平滑，因此 B 视觉较克制。实际双主题窗口检查无明显文字变形，模糊后的场景细节仍可见，Camera/Cloud Region 保留布局。

## 4. 代码与验证

- `Engine/Inc/UI/Style/UIStyleBasic.h`、`Engine/Src/UI/Container.cpp`：追加 backdrop 类型、复用原有 UV/列表规则。
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`：注册/加载高级玻璃材质、共享 backdrop 缓存、局部扩展绘制，增加 `UI.Record` GPU marker。
- `Engine/Res/Shaders/hlsl/ui_viewport_glass.hlsl` 与对应资产及 registry：单采样专用 shader，不改默认 UI shader 或 ShaderInterop。
- `Editor/Inc/Common/EditorStyle.h`、两主题 JSON、`Editor/Src/Widgets/RenderView.cpp`：反射模式及面板/工具栏路由。
- DXC VSMain/PSMain SM6.6 两个入口编译通过，AHT 生成代码随 Debug Editor 编译通过（build-debug，Editor 目标，exit 0）。
- 10 次实际窗口抓帧完成，测试结束未保存修改场景；测试窗口由 bounded driver 关闭。Vulkan、其他分辨率及高纹理对比的折射专门测试未进行。
- 实验与抓帧：`F:/AiluEngine/TestArtifacts/SceneViewCameraToolbar_20261225/AdvancedGlassAB/Run_Advanced/`；`gpu_UI_Record_summary.json`、`edge_center_metrics.json`、`ui_receipt.json`、`AdvancedGlass_AllModes.png`、`AdvancedGlass_Final_Dark_Light.png`。
- 继续采用模式 3 作为默认；若后续不同 DPI/高对比背景暴露问题，可通过主题模式 0 独立回退，无需切换全局渲染路径。

