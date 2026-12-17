# 方向光 PCSS：在去相关之后收缩采样预算

日期：2026-12-16。最终默认：32 次 blocker 搜索 + 32 次比较过滤。证据等级：静态工作量下降、DXIL 大小实测、指定视角图像对照；
没有 GPU 时间或 Release 吞吐提升结论。前一阶段见 [大半影采样案例](2026-12-16-directional-pcss-sampling.md)。

## 问题与背景

前一阶段通过逐像素独立旋转消除了大半影的重复轮廓，但同时把采样从 32+32 增至 64+128。
该配置把去相关收益和增加样本数的收益混在了一起，192 次逻辑采样不适合作为未经预算对照的默认值。
本次固定相同随机种子机制、接收面校正、太阳角公式和边界策略，只改变两个静态采样预算。

## 根因与分析过程

重复轮廓的来源是相邻像素重用同一稀疏盘的空间相关性；打散这种相关性后，不必继续依靠大量采样隐藏轮廓。
然而 blocker 搜索控制的是半影半径估计，filter 控制的是该半径下的可见性积分。二者不能简单视为可互换的同类成本：
少量 blocker 会让半径估计更不稳定，filter 不足更多表现为颗粒。

采用已捕获的 64+128 图像作为高预算对照，分别验证 16+32、32+32、32+64。
高预算对照本身仍是 PCSS 近似，以下差异指标不是相对物理真值的误差。

## 方案与性能原理

`shadow.hlsli` 的默认宏为：

```hlsl
#define AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES 32
#define AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES 32
```

宏有 `#ifndef` 保护，可以通过编译定义或 include 前定义覆盖。blocker 少于 2 或 filter 少于 1 时编译失败，
避免中心点之外的盘分布出现无效分母。静态值驱动已有 unroll 循环，不引入运行时质量分支。
PCF/PCSS 总开关保持 `AILU_DIRECTIONAL_SHADOW_PCSS`。

默认上限从 64+128=192 降到 32+32=64 次逻辑纹理采样，减少 66.7%；其中一次 SampleCmp 的底层过滤访问不能等同一个原始 texel 读取。
循环体展开规模也随之缩小。同一 Windows SDK DXC、`ps_6_6`、Reversed Z 的 DeferredLightingPSMain DXIL 文件由
111,796 字节降至 68,372 字节（约 38.8%）。这是具体编译产物大小，不代表 GPU 指令数、寄存器数量或运行时间同比下降。

## 工程权衡与选择

- 默认选择 32+32：保留较稳健的 blocker 估计，牺牲部分极宽半影的无 AA 颗粒表现。
- 16+32 合计 48，更便宜，但大角度下与高预算参考的低频差异明显更大，部分细长阴影残留形态更明显，不作为默认。
- 32+64 合计 96，颗粒更少，可作为质量覆盖；本轮未发现必须支付这部分成本才能避免成排轮廓的证据。
- 64+128 可以通过静态宏恢复，供后续对照使用。没有为预算增加新 UI、纹理、pass、时序状态或 CPU ABI。

没有添加依据 blocker_count、太阳角或像素半径切换循环长度的动态策略：当前固定 64 次已经达成预算目标，
额外分支、分布切换及阈值附近的画质变化尚无必要。没有把未经计时的缓存或 GPU 硬件收益当成事实。

## 效果与验证

证据目录：`F:/AiluEngine/TestArtifacts/pcss-budget-20261216-01/`。
使用指定 Debug Editor、`project://Castle/Highcourt.almap`、与前阶段相同 SceneView，1408×832、render scale 1、SR Off。
每个候选分别捕获角半径 0.265°、3°、5° 的 AA Off 4 帧，以及 5° TAA 8 帧。
每轮独立进程，启动后通过实际 scene camera/light 属性记录原始状态，结束时恢复，不保存测试场景。

实际图片检查：三档均未恢复旧版成排重复轮廓；32+32 的极宽半影 AA Off 颗粒比 192 次更明显，TAA 下可接受。
检查了四档 TAA 对照图 `budget-comparison-5deg-taa.png`，不把它视为其它相机或运动场景已经通过。

相对 192 次 AA Off 对照的像素差异如下。ROI 为 `(400,50,700,600)`，RMS 使用 8-bit RGB；
低频列先对 RGB 均值差做 5×5 box 平均再求 RMS，用于辅助观察形态偏差，不是图像正确性的独立判据。

| blocker+filter | 0.265° RMS | 3° RMS | 5° RMS | 3° 低频 RMS | 5° 低频 RMS |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16+32 | 0.659 | 1.951 | 2.109 | 0.724 | 0.628 |
| 32+32 | 0.653 | 1.570 | 1.739 | 0.373 | 0.389 |
| 32+64 | 0.401 | 1.301 | 1.422 | 0.347 | 0.344 |

所有 9 组 AA Off 和 3 组 TAA 的 manifest 按 capture_index 排序后 engine_frame 连续。
该阶段未重复运动序列；前阶段的小位移结论不能直接代替较低预算下的长期运动验收。

编译：默认 PCSS/PCF × 普通/Reversed Z × 前向/延迟共 8 组合通过；三个候选的 Reversed Z 延迟 shader 通过；
blocker=1 的非法预算按预期拒绝。`cmake --build --preset build-debug` 通过。源 shader 已恢复为无临时前缀的 32+32 默认。

未收集 PCSS 独立 GPU 时间：现有 Automation 的 recording 是 CPU 数据，submission GPU collector 的 DIRECT 区间包含队列间隙，
不能当作阴影 shader busy；本次未为此额外运行 PIX 或完整 Release benchmark 矩阵。
因此“减少 66.7%”仅指最大逻辑采样预算，不是帧时间或 GPU 时间提升比例。Debug 图像筛选也不是 Release 性能验收。

## 可迁移经验

修复采样质量问题时，应分别验证分布/去相关与样本数量，而不是把二者同时放大后永久保留最高成本。
对搜索和重建两个阶段分配预算时，要区分“估计滤波范围的误差”和“范围内积分的误差”：后者增加采样不能自动修复前者。
先选满足目标的简单固定预算，再考虑自适应复杂度；收益证据应明确区分工作量、编译体积和实际时间。

## 源码索引

- `Engine/Res/Shaders/hlsl/shadow.hlsli`：两个采样宏、`CascadePcssDisk`、`SampleCascadePcss`。
- `Doc/architecture/rendering.md`：当前静态选择和采样契约。
- `pcss-budget-20261216-01/analyze.mjs`、`analysis.json`：可重算的差异指标。
- 各候选 `shadow.hlsli`、`budget-camera.json`、`budget-sun.json`、`budget-restored.json`：版本及状态证据。
