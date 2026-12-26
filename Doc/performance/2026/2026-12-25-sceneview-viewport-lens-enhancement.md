# SceneView 工具栏微透镜增强：清晰源与平滑内缘

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-25 |
| 类型 | UI / GPU / Backdrop |
| 状态 | 主干已实现；DX12 Debug 实机验证 |
| 默认 | 5px（1.5–8px 可配置；1.5 保留原方案） |

## 1. 现象和原因

原版 B 的 1.5px 位移仅作用于 4.5px 内缘，而且读取共享的半分辨率圆滑纹理。该共享 blur 横纵各采用 8 texel 半径的高斯核，相当于原图约 16px 的核半径，已大量去除原视口的高频边界。加之 Dark 的 0.88 tint，偏移很难感知。仅放大 UV 偏移并不能恢复消失的高频数据。

## 2. 实现

- 保留原共享 blur，`_LensSourceTex` 绑定原视口源；只在 B 增强模式的内缘加一次有条件的采样。与当前输出 attachment 别名时改用原模糊源，避免反馈。
- B 在内缘最多将 85% 原始纹理混入模糊，再按内缘权重降低 tint（原 alpha 乘 1-0.48×增强权重），保留局部亮度守卫；中心和 A 仍使用原公式。无新 RT、无新模糊调度、文字和控件不经折射。
- `UIBrush::_lens_offset_px` 和 `EditorStyle::_viewport_lens_offset_px` 反射属性提供 1.5–8px，默认 5；带宽从原 4.5px 随位移增加，限制在短边 40%（5px 对应约 9px）。
- 第一轮 5/8px 暴露矩形内部等距线的梯度跳变，导致角部硬黑折痕。第二轮 shader-only 将两个相邻侧边权重连续混合法线，统一屏幕像素尺度；圆角覆盖仍使用原 SDF。最终实机截图确认显著减轻了该折痕。
- `_viewport_glass_mode` 保持 0/1/2/3 含义；1.5px 保留旧 B，可独立热切换，无需关闭 A。

## 3. 实机验证

BoomBac RTX 5070，AiluEngine Debug 真实窗口 2560×1392，隔离 fixture B_light_snow，Camera 面板打开、Cloud Region 收拢。相机固定 position (约3.06,1.22,-4.89)、Euler (25.80,-71.95,2.00)，使实际地平线穿过工具栏下缘。两轮分别测试原 1.5、3、5、8、1.5 复测，Dark/Light 共20张原生窗口捕获。每档稳定2.5s，间隔约0.3s取7个 UI.Record rolling average 的中位数（整段 UI，非独立玻璃 draw）。第二轮平滑法线后的结果：

| 主题 | 1.5 原版 ms | 3 ms | 5 默认 ms | 8 ms | 1.5 复测 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Dark | .145145 | .131877 | .138923 | .138720 | .137775 |
| Light | .146395 | .144314 | .151341 | .144564 | .138273 |

Dark 5px 范围 .137537–.144288ms，Light 5px .131973–.164307ms；Light 比原初次中位数 +.004946ms、比原复测 +.013068ms，区间重叠。不能声称零新增成本或速度提升；整段 UI 未观察到稳定的大幅开销。原版1.5与增强均共享原 blur。

局部截图 RGB MAE（8-bit）相对同主题原版，左工具栏内缘 5px 与中部4px：

| 主题 | 3px 边缘/中心 | 5px 边缘/中心 | 8px 边缘/中心 |
| --- | ---: | ---: | ---: |
| Dark | 29.35 / .030 | 39.61 / .295 | 46.04 / 1.017 |
| Light | 9.61 / .015 | 13.37 / .127 | 16.04 / .394 |

可见变化主要集中于内缘，并非中心，指标含纹理混合、tint 与位移，不能作为单独折射位移测量。A Camera 着色公式不变，实际窗口面板仍正确显示背景模糊及文字。A 的截图在动态网格/场景噪声下有小幅差异，不宣称逐像素相同。

5px 比3px视觉更清楚，又比8px保留更稳定的内部区域，平滑内角后选为默认。用户如希望更轻可改3px。

## 4. 验收证据和限制

- DXC SM6.6 VS/PS 2/2 通过；新资源绑定及反射属性对应 Debug Editor 增量构建 exit 0；最后平滑修复仅修改 shader，重新 DXC 2/2 编译并启动实际 Editor。
- 两轮窗口捕获 RPC 均 exit 0，用户 scene 不受影响，隔离场景末尾无未保存修改。测试 driver 有界终止自己启动的 Editor，不代表自然退出回归。
- 结果目录：`F:/AiluEngine/TestArtifacts/SceneViewCameraToolbar_20261225/StrongLensAB/Run_LensSmooth/`（首轮在 Run_Lens）。最终图 `Lens_Strength_All_2x.png`、`Lens_Strength_All_Native1x.png`、`Lens5_Final_Dark_Light.png`；原数据 `ui_receipt.json`、`gpu_UI_Record_summary.json`、`edge_metrics.json`。
- 本次只验证 DX12 与当前窗口/DPI，未验证 Vulkan、其他 DPI、拖动过程中每帧折射动态表现，尚无孤立单 draw 的 GPU hardware counter。

