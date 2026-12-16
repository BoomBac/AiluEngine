# Progress

## Current Milestone / Progress

M1 / M2 均已完成。用户再次下达 `rebuild` 后，rerun-4 完整 Editor Rebuild / vcperf 2.7 通过，分析流水线与数据核验通过。
成功目录：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-rerun-4。1662 个非 generated 源码/构建配置路径采集前后 hash 不变。
报告：Doc/performance/2026/2026-12-15-cpp-build-diagnosis.md；完整 Top30 / chains 附录为同目录 2026-12-15-cpp-build-hotspots.md。
沿用当前 Debug 配置，无并发构建，无编译参数调整。前一轮失败证据保持独立，不复用为本轮成功数据。没有继续实施优化或启动下一次构建。

## Decision Log

沿用现有 VS 18 BuildTools Debug，不切换 E 盘 IDE 编译器。复用首次诊断已构建的固定官方分析器，采集完成后运行。
- 失败工作不作为性能基线。仅修依赖/声明/生成consumer头，不改运行算法或编译参数。
- 下一采集目录已准备为 F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261214-rerun-2，但未启动 session。
- 上条是第一次暂停时的准备状态：rerun-2 现已使用。下一次必须选择新目录，例如 rerun-3，复用固定分析器但不复用旧性能数据。

## Surprises & Discoveries

vcperf PE 文件版本资源缺失，旧自动定位脚本按全零资源版本误选了 BuildTools 14.50 中的 vcperf 2.5。
该失败 session 已停止并保留真实版本；已修复未来定位按 MSVC 目录版本选择。不能假称首次失败采集使用了旧基线的 2.7。
- AHT 54.648 秒全量刷新后，真实编译发现先前静态误删的 ranges/BlendSpace，已恢复。
- NamespaceTracker 对 qualified forward blocks push 多帧/pop 单帧，造成 Ailu::Ailu 的生成输出；仅改三头的等价嵌套声明，等待正常生成刷新。
- ScriptCollider2D 绑定 sol trait 需要完整 ScriptEntity；已按需生成 include 并升级输出契约 v4，未执行新生成器。
- 最新 Rebuild 已正常执行 v4，63.984秒全量生成；真实输出namespace及ScriptEntity include已正确，Engine构建通过。
- Editor 进一步发现 DockWindow Delegate/Type/UIElement、Dock实现Widget/Window及其它消费者 provider 缺失，追加25文件依赖修复。

## Validation / Blockers / Next Step / Outcomes

**最终结果（2026-12-15 rerun-4）**：build / stop / analyze 全部 exit=0；wall=714.101779 秒；ETL=5,460,983,808 bytes，JSON=618,215,784 bytes。
四项 dropped 全 0，binlog errors=0，unmatched start=0，missing file parents=0，CL tlog 903 TU；官方 TopHeaders 对比 30 项最大误差 <0.001 秒。
FE 累计 5638.086 秒，BE 累计 885.583 秒；不能将累计工作量直接视为墙钟。相对原始 1031.525 秒墙钟观察减少 30.77%，不是隔离单项因果收益。
热点、源码机制、PCH、失效范围、并行和尾部限制已交付主报告及附录。源码/工具报告已静态检查；不运行 Editor，不进一步 Rebuild。
以下保留失败轮次的历史状态；不再代表当前阻断。

vcperf start/stop/analyze 成功，首次 build_exit=1，四项 dropped=0；约287.8秒是取消的失败构建，不是成功基线。
preflight exit=1，约386.3秒，其余错误已按源码上下文落实修复；git diff --check 通过，未再次构建验收。
首次 source hash 变化仅发现 AHT 运行日志/cache/map，generated 由正常流程更新，修复另获用户授权。
修复记录：Doc/performance/2026/2026-12-14-cpp-build-dependency-repairs.md。没有完整 After 诊断结果，不进入 M2 性能结论。
最新采集：build_exit=1，wall=727.2551427s，stop/analyze=0，四项dropped=0；raw ETL约5GB，JSON约593MB，binlog与JSONL已保留。
source-audit.json显示本次构建期间1661文件hash不变；build-errors.json含412条去重错误/34文件。
追加修复清单在post-build-header-repairs.json，静态diff检查通过，但未再次构建。没有成功完整After，不进入M2性能结论。
下一步：等待用户命令后使用新目录验证/采集；本轮停止。

## Rerun-3 outcome（2026-12-15 核查）

- wall=612.0936447s，build_exit=1，stop/analyze=0，四项dropped=0；这是失败构建，不能算作成功After或加速比。
- Engine已生成DLL；Editor剩余22条去重错误，来自DockManagerInteraction.cpp的鼠标事件完整类型及GraphicsAnalyzerWindow.cpp的Widget完整类型。
- 当前两个CPP已经包含相应头，且哈希不同于采集前快照，未再次构建。没有手改generated。
- 次日观察1661个已快照路径，发现23个源文件与采集前不同；不能推断变化发生在构建中还是构建后，不能归因于本次修复。
- raw.etl=5,451,546,624 bytes；timetrace.json=602,029,164 bytes；build.binlog=790,514 bytes。
- build-errors.json与source-observation-20261215.json保留错误和当前观察。下一次需新目录，等待用户明确命令。
