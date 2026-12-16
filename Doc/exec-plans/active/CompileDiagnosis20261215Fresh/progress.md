# Progress

## Current Milestone / Progress

M1 / M2 均已通过，任务完成。build/start/stop/analyze 全部 exit=0；wall=432.9256894s；四项 dropped=0。
raw.etl=3,668,967,424 bytes；timetrace.json=394,773,858 bytes。
工作区有大量既有修改及历史诊断工具；不覆盖、不归属本任务。拆分执行计划，两个只读子代理核查源码和工具。

## Decision Log

- 复用已存在的官方样例分析器及 SDK exporter，采集停止后校验复制 hash；分析输入必须是本轮 ETL。
- 默认只运行 cmake --build --preset build-debug --target Editor -- /t:Rebuild，并记录 binlog/diagnostic。
- 本轮目录：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-fresh-01；session AiluCompile_236d764f486e4bbfb27bccc4e3d61170。
- vcperf 2.7.26040201 start 成功；现有编译器 19.50.35727，MSBuild 18.4.0.7901，CMake 4.2.0。
- 新增 Write-CompileArchitecture.py：本轮工程引用、第一方头工程范围、PCH 实例/命令与失效预测补充；不修改引擎。

## Surprises & Discoveries

- 仓库指定的 Doc/exec-plans/TEMPLATE.md 当前不存在；按用户完整字段建立拆分计划。
- sandbox 下 Win32_Process 查询拒绝访问，正在申请执行环境所需读取；不编造硬件/并发信息。

## Validation / Blockers / Next Step

preflight 已完成，无活动编译进程；i7-8700 6C/12T、约32 GiB RAM、Windows10 19045。
输入快照：1752 非 generated + 256 generated 前后 hash 全部一致。本次完整 Editor Rebuild 成功。
分析器已从 rerun-4 固定工具目录复制并核验 SHA256；官方 samples SHA=7ac7d2f6d706be116a1a36482fcef7fbb1144e24。
官方Top30与SDK头表误差<1ms且计数一致；binlog errors/unmatched=0；缺失file parent=0。
918唯一路径/919编译实例，FE/BE累计3548.2658071/568.0332032秒；tracking覆盖918路径；timetrace 1,560,890事件校验通过。
Python语法、新脚本160列/空白、报告本地链接、SVG XML检查通过；本任务diff已审阅。两个子代理分别复核源码与测量口径。
修正了BVH递归实现已在CPP、日志运行时格式串语义、Shader方法单独导出要求及简化工程图省略说明。
没有再次构建、修改业务或调整参数；不进入优化实施。后续实验限制与排序见主报告。

## Outcomes

交付主报告、完整Top30/包含链附录、工程/PCH/失效附录和时间轴：Doc/performance/2026/2026-12-15-cpp-build-diagnosis-fresh.md。
增强诊断脚本并归档本轮tool-source/hash。原始ETL、官方JSON、binlog和全部分析结果保留于fresh-01。
仅采集/诊断/工具建设；没有报告任何未经实测的优化加速比。ExecPlan归档completed。
