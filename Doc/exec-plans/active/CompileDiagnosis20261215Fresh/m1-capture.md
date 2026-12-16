# M1 — 采集

## Implementation

确认 VS、CMake preset/cache/compiler、MSBuild/vcperf、可用磁盘和并发构建。运行现有 Capture-Compile.ps1，
完整重建 Editor 与依赖并排除无关目标。保留 ETL、timetrace、binlog、环境/配置、源码前后 hash。

## Validation / Acceptance Criteria

build/start/stop/analyze 成功、四项 dropped=0；输入前后稳定，生成结果变化单独记录；检查实际工程列表排除 Smoke。
若采集失败保留错误，不把失败构建计为性能基线，不为通过构建改业务源码。

## Outcome

通过。fresh-01 的start/build/stop/analyze全0，四项dropped全0；1752+256输入前后稳定，12个工程无独立Smoke。
