# M2 Analysis

## Implementation
采集已停止。Prepare-Analyzers.ps1 -ReuseDirectory 使用已构建的 Microsoft samples 固定版本，复制并核验 SHA256，不混入旧数据。
Analyze-Compile.ps1 重放本轮 ETL/binlog，生成 TU、头、模板、include chains、并行度、PCH 失效范围和 Top30 附录。
静态包含图与源码补充检查用于解释动态首次解析链；不改变源码。

## Acceptance Criteria / Validation
五个官方分析器成功；binlog 无错误、无未配对 start；TopHeaders 前 30 项的时长和计数与自建结果对应。
timetrace JSON 流式完整验证；tlog 源集合覆盖捕获 TU；源码前后 hash 一致。
解释并行 compiler process 与 CPU 利用率、project span 与自有 task、文件关联与精确实例化行的区别。
