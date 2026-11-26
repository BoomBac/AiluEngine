# Known defects — Light Transport

## LT-001 — 生产 DXR MNEE 原生 HDR 回归

- 状态：**Open / M5 user-released with known defect**，未修复。
- 登记及放行日期：2026-11-26。用户明确指令：“放行，记录下这个缺陷”。
- 放行范围：解除本缺陷对 M5 阶段推进的阻塞，允许后续进入 M6；不将失败或未运行项目改为 Pass，不自动豁免 M6/M7 门禁。
- 当前代码保留 MNEE 功能及原阈值；无效的 noinline、adapter、partition、顺序及局部 hit 实验已撤回。

### 现象与影响

RTX5070，驱动 `32.0.16.1742`，DXR tier 报告值12。生产 DXR 的128×72固定场景，16spp、实际 seed0..15、depth3，
对比原始 Git shader 与共享积分器 shader 的原生 HDR DDS，MNEE 配置存在稀疏零/非零能量切换。

| 场景 / variant | 超阈值 RGB 标量 | 其他结果 |
| --- | ---: | --- |
| 普通1 / 5 | 2854 | variant5 的 albedo/normal guides 通过 |
| 普通7 | 60 | guides 通过 |
| 玻璃1 | 2184 | HDR 失败 |
| 普通0 / 4 / 6，玻璃0 | 0 | 已通过；普通HDR逐值一致，玻璃 max_abs=2.38419e-7 |

variant 位：bit0=MNEE，bit1=power light sampling，bit2=OIDN guides。
普通2/3与玻璃2..7尚未运行；本机未重新捕获历史生产 Compute 矩阵，以上通过项不代表全部组合通过。
固定点 CPU/Compute/DXR 的896样本、色溢、CPU回归、Debug构建、21 shader编译及独立实际OIDN CUDA回归已通过。

普通1的952个失败像素全部为单侧零值：495个 baseline零/current非零，457个反向，无两侧正能量的超阈值像素。
旧 shader 的诊断副本也发现 pre-clamp 非有限中间值；**根因尚未确认**，不能将零值切换直接认定为 NaN 或浮点舍入。

### 基线、证据与复现

证据根：`F:/AiluEngine/TestArtifacts/LightTransport_M5_Dxr_20261126_01/`。
基线 commit：`a1755bf8a63ee8af6bc62396a028971586c1a458`。历史原M5冻结目录在本机缺失，本次使用明确Git归档的新基线。
最终三个积分器文件与 `production-inputs-legacy-ops/current/` 字节一致。

- 总结：`validation-checkpoint-final.json`（放行前的测试快照，保留原 NOT_ACCEPTED 状态，不追改测试事实）。
- 普通1失败：`production-dxr-room-group1/comparison-1.json`；复用 baseline：同目录 `baseline-1/`。
- 其他失败：`production-dxr-room-group2/comparison-5.json`、`production-dxr-room-group3/comparison-7.json`、
  `production-dxr-glass-group1/comparison-1.json`。
- 像素形态：`mnee-difference-shape.json`。完整隔离实验及 OIDN 范围见 [m5-dxr-results.md](m5-dxr-results.md)。

在仓库根目录执行以下命令，输出目录必须是新的 F 盘任务子目录；预期比较失败，不能作为 Pass：

```powershell
$evidence_root = 'F:/AiluEngine/TestArtifacts/LightTransport_M5_Dxr_20261126_01'
Test/RunLightTransportProductionRegression.ps1 `
  -Executable "$evidence_root/production-dxr-noinline-r2/runtime-bin/LightTransportProductionGpuAcceptance.exe" `
  -InputsRoot "$evidence_root/production-inputs-legacy-ops" `
  -BaselineRunDirectory "$evidence_root/production-dxr-room-group1/baseline-1" `
  -OutputDirectory "$evidence_root/lt001-repro-<fresh-name>" `
  -Samples 16 -Variants 1 -TimeoutSeconds 600 -Dxr `
  -PythonExecutable 'C:/Users/BoomBac/AppData/Local/Python/pythoncore-3.14-64/python.exe'
```

可执行文件所在目录名来自早期实验；这里只复用冻结的 native host/DLL，实际 shader 来自上述 legacy-ops 输入快照。

### 后续定位与关闭条件

对原始 core 与共享 core 的相同失败像素记录阶段、RNG、hit、throughput及首次非有限值；已有实验排除记录保持有效。
修复后按原 `abs_error <= 2e-5 + 2e-4 * abs(reference)` 及既有 NRMSE/P99 门禁重跑全部普通/玻璃8组合，
同时保持三端固定点、guide和CPU reference回归通过。不得以关闭MNEE、放宽阈值或静默替换基线关闭缺陷。
本次仅记录用户放行，没有新增运行或修复证据。
