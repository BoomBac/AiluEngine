# M1 Capture

## Validation / Outcome

2026-12-15 rerun-4 通过：Editor 与依赖完整 Rebuild exit=0，wall=714.101779 秒；stop / analyze exit=0，四项 dropped=0。
原始 ETL / JSON / binlog、环境与源码快照均保留于 F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-rerun-4。
1662 个非 generated 路径前后 hash 相同。失败轮与成功轮隔离，进入 M2。

## Implementation / Acceptance Criteria

使用现有 Capture-Compile.ps1 的 Editor /t:Rebuild 与 /bl；记录实际 collector/compiler/MSBuild 与源码身份。
停止仅属于自己的 session，保存 raw.etl、timetrace.json、capture.json、binlog 和日志。
成功完整构建与采样完整性分别验收；若失败，记录失败 target/关键错误，后续只做失败轨迹分析，不冒充成功完整基线。
业务源码 hash 审计排除正常 generated；不自动修复业务源码。
