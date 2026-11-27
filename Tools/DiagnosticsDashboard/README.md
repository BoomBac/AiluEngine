# S7 数据契约（adapter version 1）

本目录只读已有数据，不启动进程、不改采样点或阈值。Python 标准库即可运行。

| 输入 | 识别 | 可信边界 |
| --- | --- | --- |
| Benchmark | 目录中的 run.json + summary.json，schema_version=1 | 保留 producer 的 unit/scope/source/availability；读取不等于正确性通过 |
| DiagSessionProfiler | generator=DiagSessionProfiler 且无 schema_version | legacy-v1 由当前 ReportBuilder.cs 的字段形状固定；未知显式版本拒绝 |
| ImageCapture | 无版本清单，output_format=png/dds | 帧索引、engine_frame、输出文件；不是 FrameDebugger 事件捕获 |

每份适配结果有 dashboard_schema_version、kind、源文件绝对路径/SHA256、metadata、warnings。
metadata.measured_git_sha 只来自测量产物；面板自己的源码身份不可填到这里。缺失 build、machine、driver 为 null，不能写成 0。
CPU 采样 self/inclusive、CPU work sum/span、frame wall、GPU queue elapsed 各保留原口径。queue elapsed 包含空隙，不代表 GPU busy。
毫秒/bytes/count 不自动混算。CPU 采样 samples × sample_interval_ms 仅表示单核计算估计，不等于经过时间。

FrameCaptureWriter 输出由 session-owned chunk 保存在内存，经 finalizer 合并后由 Editor 借用；当前无公共文件导出格式。
因此不接受任意猜测的事件 JSON，不对 ImageCapture 文件声称拥有事件/RenderGraph/PSO 信息。
读取文件最多 64 MiB；拒绝截断、NaN/Infinity、未知版本及越过 manifest 所在目录的 payload 路径。
独立结果是值对象，不持有 runtime、scene、GPU 或线程资源。

M1 命令示例：

```powershell
python -B Tools/DiagnosticsDashboard/dashboard.py profile '<历史profile.json>' --view inclusive --minimum-samples 20 --output '<全新F盘目录>'
python -B Tools/DiagnosticsDashboard/dashboard.py inspect '<Benchmark repeat目录>' --output '<全新F盘目录>'
python -B Tools/DiagnosticsDashboard/dashboard.py freeze --runs '<repeat1>' '<repeat2>' '<repeat3>' --output '<新baseline.json>'
python -B Tools/DiagnosticsDashboard/dashboard.py compare --baseline '<baseline.json>' --runs '<repeat1>' '<repeat2>' '<repeat3>' --output '<全新F盘目录>'
```

工具不自动采集。真实 CPU 辅助入口为 CollectDebugBenchmark.py，必须 Cpu wrapper 运行；原 idle Gate 不通过则 BLOCKED。
真实已注册 RHI 入口为 CollectRhiBenchmark.py，必须先取得 GPU 预约再经 Gpu wrapper 运行；保留 rhi.compute65 原采样与正确性 oracle。
完整参数、数据边界、失败/移除方式见任务目录 maintainer-guide.md；当前阶段状态见 progress.md。

M2 只读 capture 与图像入口：`capture`（事件/资源版本/DOT）、`image`（通道/直方图/像素）、`replay`（历史清单序列完整性）。
原生 `native/CaptureExporter.h` 只消费 const FrameCapture；native/Targets.cmake 为独立自有 CPU 测试 target。运行方式和格式限制见 maintainer-guide.md。

M4 已交付 bundle、8位有效数字展示/完整JSON、Light/Dark与来源链接、取消状态、有限大表/预览。完整回归入口支持 `-milestone all`。
实际最终验收与报告入口见任务目录 delivery-report.md；双主题截图是原生headless浏览器真实渲染，非图像生成。
