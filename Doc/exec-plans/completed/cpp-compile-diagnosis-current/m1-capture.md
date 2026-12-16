# M1 Capture

## Implementation
定位 preset/cache、vswhere、IDE/BuildTools、MSBuild、cl、vcperf、SDK、系统硬件；记录实际工具版本。
使用 Tools/BuildDiagnostics/Capture-Compile.ps1，唯一 /noadmin /level3 session，Editor /t:Rebuild，保留 raw.etl、timetrace.json、build.binlog。
采集前后记录第一方非 generated C++ 与构建输入 hash，补齐 dirty/untracked 源码身份；不修改业务文件。

## Acceptance Criteria / Validation
build/stop/analyze 退出码为 0，四项 dropped counter 全 0；产物存在；无其他构建并发。
确认只有 Editor 依赖闭包，没有无关 Smoke 工程。若失败保留错误并在本阶段处理，不进入 M2。
