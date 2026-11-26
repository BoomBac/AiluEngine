# M3 — Shared Single-Bounce Irradiance Integrator

## Goal

在 CPU 上获得数学可验证的静态单次间接漫反射辐照度；新增算法直接写为 C++/HLSL 可共享源码，而不是另写一个临时 CPU Path Tracer。使用 M1 数学和 M2 场景查询。暂不接入 Editor。

## 1. Physical contract

Surfel 是接收位置 `x`、单位几何法线 `n`，缓存的是线性 HDR RGB irradiance `E`，不是已乘接收面 albedo 的 radiance。对于 cosine-weighted hemisphere `p(w)=max(dot(n,w),0)/pi`：

```text
E = integral L_i(x,w) * cos(theta) dw
E_hat = pi/N * sum L_i(x,w_j)
L_o_diffuse(x) = receiver_albedo / pi * E
```

定义路径分类（从 x 发出的初始光线之后计算真实散射次数，x 自身不计）：

| Mode | 物理贡献 |
|---|---|
| DirectIrradiance | 无其他表面散射的可见光源、发光表面和环境 |
| SingleBounceIndirect | 恰好一次其他表面散射后到达光源/环境；排除初始 miss/直接 light hit/初始 surface emission |
| FullIrradiance | 按明确散射次数预算累加直接及间接贡献；M5 实现通用入口 |

M3 优先 SingleBounceIndirect；DirectIrradiance 只在能力允许时交付完整模式，不将“只随机半球击中光源”当作完整直接积分（delta 光源必须通过显式光源采样）。恒定环境 πL 测试可以使用独立 `IntegrateHemisphere` + constant incident radiance 测试 adapter；单次间接模式在无遮拦恒定 sky 平面上应为零。

### Single bounce estimator

- 在 x 按 cosine 采样方向，进行 closest path hit，使用几何法线 offset，不乘接收面 albedo。初始 light/miss/自发光只在 direct/full 分量贡献；纯 indirect 排除。命中普通 surface y，计算出射方向 `wo = -w`。
- 在 y 使用现有 light/BSDF sampling 的**同一套** NEE+MIS 估计其直接出射辐亮度，并允许 BSDF 采样终止光线得到 emitter/environment 的互补贡献；若 y 的 BSDF sampled ray 命中非发光表面，不再散射。不可仅复用加了 MIS 的 NEE 然后丢弃 BSDF 互补项。光源选择 PMF、solid-angle PDF、delta light/BSDF 特殊处理、方向光 miss、emissive triangle lookup、environment NEE flag 需遵循共同契约。也可以在受控 Lambert 解析 fixture 中采用不带 MIS 的独立完整 NEE oracle，但不能作为生产 CPU-only 积分器替代同源实现。
- 若初始命中发光且可散射的表面，排除其 emission，但仍计算它的反射部分；后续终止命中发光表面保留 emission。初始 hemisphere 采样没有 receiver-side NEE 竞争技术，不应错误附加 MIS 权重。初版不支持透明/null、玻璃和复杂贴图，明确拒绝相关 profile；后续 M6 将 null event 与真实散射分离。
- 如单次间接被限定为 diffuse scattering，y 使用 Lambert 或已确认纯漫反射模型；若 y 使用全 BSDF，命名为 single-surface-scatter，不把 glossy 贡献冒充纯 diffuse。首版参考场景选 Lambert-compatible profile（若现有材质非纯 Lambert，解析 fixture 明确使用纯 diffuse 测试材质，真实 GPU/CPU 对照使用相同实际 BSDF）。

## 2. Implementation

- 提取 `EvaluatePathDirectLighting` 中需要的通用 light sample、visibility、BSDF/PDF、MIS transport step 到共享代码；`path_tracer_light_common` 的资源操作放到 adapter。复用 M1 的 `BSDF`，不复制公式；完整的 GPU `TracePath` 暂留外层循环，已提取的函数由其复用并做回归。
- CPU scene adapter 提供 light count/load/selection PMF、analytic finite/directional light hit、triangle emitter hit mapping、environment evaluate/sample/pdf（按本阶段实际支持范围）。使用已有统一 light 数据与一致的光源选择逻辑；首版可用显式 uniform profile，但不能与开启 power sampling 的 GPU profile 混合比较。无法正确获得 emissive/texture/light 数据的场景明确拒绝。
- 首版建议支持常量环境、基础方向光/点光和至少一种实际工程已有的 finite area 或 emissive triangle 光源（由 M0 确认），覆盖色溢场景和 MIS 配对验证；记录不支持的种类。无环境 NEE 时 BSDF hit 的 MIS 权重为 1，delta 光源依约定处理，不做非法 delta PDF 数值除法。
- `IntegrateIrradiance(ctx, position, normal, stable_id, sample_begin, sample_count, settings)` 不依赖像素和 GPU output，设置明确 seed、depth/mode、max distance 和 feature profile。每条 sample 对应稳定 index，分批计算不重复 seed；拒绝 sample_count=0/非有限输入；无效几何/NaN 是错误，不作为零能量悄悄累计。有效 miss/遮挡属于合法样本。CPU 可用 double sum（共享单样本估计 float，累积容器不同）；维护总 sample count，算术平均，无 EMA、无 tone mapping、无非物理 clamp。
- 建立单点路径诊断：可复现 seed/index、ray、hit IDs/t/bary、geom/shading normal、light sample PDF/PMF、BSDF PDF/weight、MIS、贡献/累计值。仅按请求记录单点少量样本，不在所有光线热路径输出日志。

## 3. Validation / Acceptance Criteria

- [x] 同源 irradiance 函数由 CPU 编译并至少通过 HLSL 编译/测试 harness；CPU 无需 GPU 设备运行积分测试。
- [x] 常量 incident radiance L 的 `IntegrateHemisphere` 输出 πL（数值容差）；零光场 E=0；无遮挡平面纯 single-bounce E=0（即使环境非零）；改变 receiver albedo 不改变缓存 E。
- [x] 单次间接命中红色 Lambert 反射面，得到合理色溢；白墙/红地面固定点与独立高 spp reference 或可计算直接光 fixture 比较。直接 emitter 与 miss、首次发光表面、终止发光贡献的分类测试通过。
- [x] 在非 delta finite light 或 emitter 测试 NEE+BSDF MIS，和独立仅一种完整采样技术的高 spp oracle 统计一致；包含遮挡、光源 PMF、环境 MIS 开关，禁止仅通过平滑图像验收。
- [x] 64/256/4096/16384 spp 或适合预算的序列收敛报告：至少 8 个独立 seeds 估计统计不确定度。对比 CPU 高 spp reference 时采用预设绝对+相对容差与 3 倍合并标准误中的较大者，并报告绝对误差、均值和标准误；不能以高噪声掩盖系统性偏差，必须提高 spp/检查多点一致趋势。数值阈值在运行前登记。解析常量使用严格容差而非统计豁免。
- [x] 相同 seed/snapshot/sample index 结果可复现；一次 N 样本与分批累计在规定浮点误差内等价；不写入接收面 albedo 或显示变换。
- [x] 现有 GPU path core 复用被提取的共享数学/transport step，M0 基线回归通过。未支持能力记录在 progress。

## Handoff

提供 CPU 单点与批量积分 API、测试输出及可复现诊断参数。若算法未通过，本阶段停止，不进入 Surfel UI 或重建调参。

Acceptance: 2026-11-26 passed with explicit D12 GPU-image/hardware-DXR waiver; those levels remain unverified. See m3-results.md and F:/AiluEngine/TestArtifacts/LightTransport_M3_20261126/validation.json.
