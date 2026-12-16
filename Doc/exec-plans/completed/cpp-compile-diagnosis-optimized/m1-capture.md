# M1 Capture

## Implementation
使用现有 Capture-Compile.ps1 和显式 vcperf 2.7，Editor Rebuild + binlog，保留 raw ETL 后转 JSON。
自动记录环境与采集前后第一方输入哈希。所有产物写本轮 F 盘目录。

## Acceptance Criteria / Validation
start/build/stop/analyze 均为 0；四项 dropped counter 全 0；原始文件齐备。
检查输入变化与项目范围；失败留在本阶段，不修改业务代码来掩盖失败。
