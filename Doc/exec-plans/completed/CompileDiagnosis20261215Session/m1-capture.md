# M1 — Capture

## Implementation

核对 cache/compiler/MSBuild/vcperf；使用 cmake --build --preset build-debug --target Editor -- /t:Rebuild，增加日志但不改变编译选项。唯一 vcperf /noadmin /level3 session，在 finally 停止自身采集。全部产物写入 F 盘任务目录。

## Validation / Acceptance Criteria

start/build/stop/analyze exit=0；四项 dropped counters 为零；binlog 验证只有 Editor 依赖；源码前后 hash 一致或记录构建产生的变化。失败则保留原因，不将失败构建作为完整基线。
