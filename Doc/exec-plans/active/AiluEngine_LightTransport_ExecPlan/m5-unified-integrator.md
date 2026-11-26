# M5 — Unified Path Integrator and Three-Backend Validation

## Goal

统一 CPU、DXR、Software GPU 的完整基础 Path/Irradiance 积分流程，去除 pixel/resource 输出耦合。M3 的单次间接入口仍可用，且与通用路径 transport step 同源。高级未迁移特性继续保持 GPU 既有行为。

## Implementation

1. 从 `path_tracer_core.hlsli::TracePath` 抽出 portable path state：ray、throughput、radiance、散射计数、上一 BSDF PDF/MIS 状态、medium state、feature options；保留既有 max_depth + terminal segment 行为。`PATH_TRACER_MNEE` 高级逻辑可留 GPU 专用扩展 hook 至 M7，但基础循环不得复制成 CPU/GPU 两份。对共享不了的 hook 记录实际编译限制和迁移设计，不通过删除分支来迁移。
2. 剥离 `uint2 pixel` 与 `StorePathGuides` 等 GPU output；可选 first-hit guide result/observer 由外层 raygen/compute wrapper 按原逻辑写回（原 sample averaging、normal orientation、coverage、miss/alpha 语义必须一致）。保留旧 `TracePath` 调用签名为薄兼容 wrapper（可后续清理），不改 RayTraceGI/ReSTIR/Denoiser 行为。
3. 统一 compile-time adapter 契约：DXR pipeline (`TraceRay`/payload)、Software GPU (`ray_query_software`/BVH)、CPU (`CpuTraceScene`)；inline DXR 若被已有调用者使用则继续保留并独立验证。复用 `TraceRayDesc/TraceHit`、已有 material/light evaluation；减少 MakeCompute/MakeDxr hit 重复的纯值构造，但允许资源解码/求交差异。参数/context/feature profile 明确，不使用全局 CPU scene 状态。
4. 从同一 transport step 支持 Path radiance、SingleBounceIndirect、DirectIrradiance、FullIrradiance。显式区分路径贡献分类与散射预算，不把 legacy max_depth 映射为未经验证的 indirect。若 Direct/Full 在 receiver 处加入 light/environment NEE，使用 receiver cosine response 与正确 light/PDF/MIS，delta 光源显式估计；若以 hemisphere radiance sampling 为基础，不能漏掉 delta 或重复算直接项。单次间接模式保持 M3 语义与结果。
5. 添加最小测试/Debug GPU dispatch（优先现有 harness 或 standalone RayGen），对固定点和固定 sample indices 用 DXR pipeline / Software GPU 调用同一 Irradiance Integrator。只输出测试数值/参考数据，不建立生产 Surfel Integration Pass。可通过现有 Debug Source 显示对比，但不改重建。
6. 三端一致性基准使用相同场景数据与 ID mapping、geometry/normal、sampler policy、light sampling table/PMF、environment 设置、seed/sample range、depth/feature profile。对 GPU `TraceRay` 与 software 的边界命中差异单独记录；不以像素图像的 postprocess 差异作为光传输依据。

## Validation / Acceptance Criteria

- [ ] 三端编译使用同一份基础路径积分循环与数学函数，明确分离 GPU output、resource binding 和 traversal；不存在 CPU 专用复制循环。
- [ ] 固定 rays 的 hit/position/t/bary/front face 与 M2 oracle/其他后端一致（允许可解释的边界 tie）；固定 RNG 整数序列相同，BSDF/PDF/MIS 数值误差满足 M1/M3 规则。
- [ ] 常量天空、纯黑、direct delta light、finite emitter、遮挡、色溢与至少两次散射的基础 profile：Path / Direct / SingleBounceIndirect / Full 分量检查通过；按模式保证 direct/indirect 不重复。
- [ ] 同一固定 Surfel/point list 在 CPU、DXR、Software GPU 的 HDR irradiance 通过 M3 的统计一致性准则；至少覆盖 interior/边缘/遮挡/色溢点。输出每端 spp、seed、mean/stderr、误差、耗时。必要时增加 spp，不因浮点差异强制 bitwise equality。
- [ ] M0 原 GPU 所有已用 feature flags 与 guide/denoise/PSO 回归通过；高级 GPU-only 功能行为不变。M4 CPU reference workflow 仍正常。

## Handoff

记录实际共享算法覆盖与三端能力矩阵；只有三端基础 profile 验证完成后才能声明对等。尚未支持的 CPU 高级功能进入 M6/M7，不能宣称全量 parity。

## Current result

M5 **User released with known defect / 用户明确放行**（2026-11-26，D32）。[LT-001](known-defects.md)仍Open；
失败和未运行项保持原状态，不表示全部Acceptance Criteria通过。允许后续进入M6，本次未启动M6。

- [x] 单源基础循环、GPU output 分离、CPU Path/Direct/Single/Full；生产 Compute/DXR 及消费者 shader 编译。
- [x] CPU 302 checks、独立 path state 16 checks、既有 M1–M4 CPU 回归。
- [x] Software Compute：同一四三角形数据的128 path +768 receiver数值及命中/RNG/分量比较。
- [x] 生产 Software Compute/BVH：普通及玻璃/矩形光/斜法线场景各8配置，原生 HDR/guide before/after；denoiser host contract、compute PSO cache smoke。
- [x] RTX5070 固定点 DXR：896样本 CPU/Compute/DXR、命中/RNG/分量与色溢比较通过，详见 `m5-dxr-results.md`。
- [x] 独立 OIDN CUDA/DX12 实际执行：guided/color-only 前后输入及输出比较通过；Engine 的 OIDN 配置仍为 OFF。
- [ ] 生产DXR全部HDR/guide组合及三端整体验收；MNEE功能回归保留为LT-001，D32仅解除M5推进阻塞。

原Acceptance Criteria中未通过/未完成项保持未勾选；本次放行为独立的D32用户决定，不沿用M0–M4豁免，也不把缺陷改为Pass。


## Current execution contract (2026-11-26)

- M5 was explicitly user-released with known defect LT-001 on2026-11-26 (D32). M6 may subsequently start;
  it has not started in this documentation-only update. Its own gates remain unchanged.
- Historical pre-M5 sources were recorded at `F:/AiluEngine/TestArtifacts/LightTransport_M5_20261126/baseline-shaders`;
  that directory is unavailable on the current machine. Do not claim its exact inputs were recovered.
- Current continuation uses `F:/AiluEngine/TestArtifacts/LightTransport_M5_Dxr_20261126_01/` and the explicit original-Git
  baseline described in `m5-dxr-results.md`. Prior evidence and unrelated dirty files are retained.
- Numerical policy, registered before first M5 run: integer RNG exact; deterministic CPU/GPU values use
  `abs_error <= 2e-5 + 2e-4 * abs(reference)`; every reported output finite. Independent statistical comparisons use
  `max(2e-4 + 0.02 * abs(reference), 3 * hypot(stderr, reference_stderr))`, with seeds `11,23,37,53,71,97,131,173`.
- Production regression supplements actual tests with optimized, debug/reflection-stripped DXIL byte comparisons of all
  16 existing Compute/DXR variants. A mismatch requires investigation. Offline equality does not prove GPU images or supported-DXR execution.
- M0–M4 GPU/DXR waiver does not automatically apply to M5. Record supported-DXR and production image tests separately.
