# M2 — idle preflight verification and release

2026-11-05，master / `49e7139483ac46ed33c111154eeb537bf0cff502`，未提交。

**M2 PASSED / USER_RELEASED。** 用户明确调整条件：“暂时不用锁频，测试前确认cpu空闲即可，可以放行”。
本轮按该条件补做完整矩阵并独立审计；不读取/实施M3。首次BLOCKED证据不改写。

## Changes / accepted policy

`Test/CpuBenchmark.py` 在**每次native进程启动前**使用Windows GetSystemTimes差值检查总CPU忙碌率。
kernel时间已包含idle，公式为 `(kernel_delta + user_delta - idle_delta) / (kernel_delta + user_delta)`。
连续3段0.5秒窗口均≤10%才启动；最多等待40段（约20秒），否则BLOCKED，不启动该轮。
所有观察保存在 `cpu-idle-preflight.json` 与 `run.json`，Analyzer检查最后三段计数/百分比一致性。
检查和等待均在工作计时外；不更改频率、电源策略、affinity或用户进程。Get-Process累计CPU秒数继续仅作诊断。

不要求锁频或从带噪声差值中分离纯采样成本；保留开关功能、差值和噪声信息，不将负差值解释为负开销。
未修改CPU工作负载、生产算法或Release原生exe。新增空闲/繁忙/损坏证据测试，保留旧结果兼容读取。

## Evidence

证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m2-idle-20261105-001/`。
验收入口：`validation.json`、`independent-audit.json`；完整矩阵：
`continued/20261105-171323-cpu-dc890dd1/{report.json,report.md,validation.json,environment.json}`。

| Item | Result | Evidence |
| --- | --- | --- |
| CPU-01～05完整矩阵 | PASS | 54组ON/OFF配置、162轮、每轮120warmup+120sample；oracle/count/checksum全部通过 |
| 每次启动前CPU空闲 | PASS | 162份preflight，最后3段均≤10%，独立核算计数和启动时序 |
| 独立统计/重算 | PASS | 38,880 raw rows；9,720 timed+9,720 control samples；全部162轮重算字节一致 |
| 来源指纹 | PASS | 4860份来源快照、相同exe/Engine/compiler/SDK/flags、affinity/power检查 |
| CPU / 既有Runner tests | PASS | unit-01.log：10 tests；core.log：11 tests |
| 默认Debug构建 | PASS | build-debug.json/log，exit0；Release原生实现不变，复用前轮/O2匹配产物 |

接受窗口中最大总CPU忙碌率9.895833%，最长一次成功等待19.028425秒。审计验证preflight结束后才启动进程。
不宣称运行期间CPU始终空闲、锁频、无后台负载，也不据此给出M5性能回归结论。

## Busy attempts / complete cohort continuation

首个新suite `runs/20261105-170807-cpu-cac70af7` 完成5组完整三轮配置后，CPU空闲检查失败，exit3，未启动被拒绝的那一轮。
保留这5组完整结果，使用保存的 `ContinueIdleSuite.py` 续跑其余49组；另6次cohort尝试因空闲检查失败而保留为BLOCKED。
`continuation.json` 逐项记录复用与尝试路径。只按“完整三轮+启动空闲证据”接受cohort，不按耗时挑选；
中途被阻塞的cohort保留已有样本，但新目录重做完整三轮，未将其零散通过轮拼入验收矩阵。
最终54组的source/build指纹完全相同，所有ON/OFF和serial/parallel逐迭代checksum一致。

## Reproduction / limits

```powershell
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case cpu.suite `
  -Executable F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/optimized/artifacts/out/test/bin/x64/release/CpuWorkloadBenchmark.exe `
  -BuildDirectory F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/optimized/build `
  -OutputRoot F:/AiluEngine/TestArtifacts/performance-benchmark-m2-idle-20261105-001/reruns -WarmupFrames 120 -SampleFrames 120 -Repeats 3 -Workers 4
```

单case或suite均自动执行逐次启动空闲检查。主机繁忙时可正常返回BLOCKED，保留原始证据后等待空闲再执行。
本轮sample-loop开关差值范围为−3.732018～+0.572917ms/iteration，包含prepare/oracle和运行噪声；不扣减工作样本。
详细P50/P95、跨轮范围、吞吐、边际成本与比例见report.json/report.md。
空对照P50仍可为时钟分辨率下的0，吞吐为null；未强行拟合线性固定成本。

当前放行仅覆盖M2的测量能力、正确性和用户接受的环境条件；历史RHI性能FAIL、正式回归阈值及未来阶段均保持原状态。
