# 区域体积云 Shape Noise 的无损 RG8 打包

日期：2026-12-21。范围：Environment 区域体积云的 3D Shape Noise，不含 Detail Noise、Weather Map 或光照。

## 问题与分析

原来的 128³ RGBA8 Shape Noise 由 GPU 生成，全 mip 链供视线步进、太阳自阴影以及云影图集读取。逐一追踪密度函数后发现，区域云仅使用 R（Perlin–Worley 主形）和 B（云底扰动）；占位的另外两个通道仍占纹理存储，并可能增加缓存压力。参考/试验云会用原始布局，不能全局移除通道。测试只证明格式 A/B 下相关 Pass 获益，没有硬件计数器证据证明瓶颈一定是 DRAM 带宽。

## 方案与取舍

`ShapeNoisePackedMain` 复用原生产函数，将 R/B 写入 RG8 的 R/G；消费端只把区域云的云底扰动改读 G。复用完整 3D mip 生成和现有 SRV，各视图与云影图集共用同一 Shape 资源，不增加步进采样。通过 RHI 检查 3D 读、过滤和 typed UAV 写支持。不支持时按同样的 R/G 布局写入 RGBA8；参考路径单独保留原始 RGBA8 布局，且只在需要时分配。常规区域云不需要先生成一份 RGBA8 再做 GPU 转码。Detail 与 Curl 仍只生成一次。

128³、8 mip 的有效载荷由 9,586,980 B 降至 4,793,490 B，即 9.14 → 4.57 MiB，减半的是 Shape 纹理本身，不是整帧显存或 GPU 时间。相同采样次数下更小的工作集可能提高缓存命中。BC5 虽然更小，但会改变 texel，且之前同机 CloudMain 不如 RG8；本轮不引入它。

## 效果与验证

此前格式隔离 A/B（GTX 1050 / DX12、640×360、同场景）：RGBA8 重测 7.70–7.83 ms，RG8 6.93 ms；太阳云影图集 2.62–2.63 → 1.48 ms。这是各 Pass 的中位耗时，不是整帧，也不当成所有 GPU 的性能保证。

正式生产端在独立 Debug Editor / GTX 1050 上通过：原生生成的 8 级 mip（2,396,745 texel）与旧 RGBA8 的 R/B 离线重排逐字节一致；3 个机位的 CloudMain 原始输出、太阳云影图集，与固定抖动相位的原版逐字节一致。参考浓积云的原 RGBA8 全 mip 载荷也与旧版完全一致。固定相位正式版记录 7.41 ms / 1.47 ms，旧 RGBA8 对照 8.30 ms / 2.63 ms；两者均为 Pass 中位数、单卡样本。未实机覆盖不支持 RG8 typed UAV 的显卡或 Vulkan。

可迁移经验：先确定每一条路径真正消费哪些通道，再在生产端直接打包；逐 mip 比较实机字节，不能只靠首帧观感或主 mip 的截图。

## 源码索引

- `Engine/Src/Render/Features/VolumetricClouds.cpp`：`EnsureNoiseReady`、`AddRenderPasses`、`RecordSolarAtlas`。
- `Engine/Res/Shaders/hlsl/Compute/volumetric_noise_generator.hlsl`：`EvaluateShapeNoise`、`ShapeNoisePackedMain`。
- `Engine/Res/Shaders/hlsl/Compute/cloud_fog_trial.hlsli`：`EvalAuthoredCloudDensity`。
