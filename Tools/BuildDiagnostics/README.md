# C++ 编译诊断工具

只读分析业务源码；Capture 会按现有配置 Rebuild Editor，更新正常构建输出及反射生成结果。采集是 Level3 instrumentation，不是未插桩速度基准。

在仓库 PowerShell 中依次运行：

```powershell
$output_directory = 'F:/AiluEngine/TestArtifacts/CompileDiagnosis-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
./Tools/BuildDiagnostics/Capture-Compile.ps1 -OutputDirectory $output_directory
# 等采集完全停止后才构建分析工具，避免把分析器的编译混进 trace。
./Tools/BuildDiagnostics/Prepare-Analyzers.ps1 -OutputDirectory $output_directory
./Tools/BuildDiagnostics/Analyze-Compile.ps1 -OutputDirectory $output_directory
```

若 PATH 中的 Python 是不能运行的 WindowsApps 别名，Capture 和 Analyze 均传 `-Python <真实 python.exe 路径>`。
本机可用 `D:/blender5.0/5.0/python/bin/python.exe`；解释器只运行标准库分析脚本，不启动 Blender。

Capture 自动通过 vswhere 定位 vcperf，按现有 build-debug preset 定位 cache；保留 CMake 的 generator instance，不显式重新 configure。
正常构建若经 ZERO_CHECK 触发 regeneration，其耗时也属于本轮墙钟。
`environment.json` 自动记录现有 cache 的 generator instance、MSBuild、compiler 版本和 CPU/内存/系统；不是以 IDE 路径推定被测编译器。
`source-before-hashes.json`、`source-after-hashes.json` 覆盖 tracked / untracked 第一方 C++ 与 CMake 输入，
`source-audit.json` 分开记录非 generated 与 generated 变化。这是前后端点一致性检查，不能检测采集中修改后又恢复的文件。
`project-snapshot-before/after` 与对应JSON保存Editor配置项目引用闭包，保留ZERO_CHECK重生成前后XML；条件未求值，实际执行仍以binlog/ETL/tlog为准。
可独立运行 `python Tools/BuildDiagnostics/Snapshot-CompileProjects.py <build目录> <本轮目录> before`（或after），不configure、不修改项目。
目录必须在 F:/AiluEngine/TestArtifacts 的任务子目录中；不允许输出到 checkout 或 C 盘临时目录。
Prepare 默认读取本轮 environment.json 的 generator_instance，也可传 `-VisualStudio` 指定用于构建分析器的安装目录，不会影响被采集引擎的编译器。
也可在采集停止后传 `-ReuseDirectory <既有完整诊断目录>` 复用固定版本分析器与运行依赖；它校验复制前后 SHA-256，并记录来源及 samples commit。
复用不重新编译分析器，适合前后诊断保持工具版本一致；不能拿旧目录的数据文件代替本轮 ETL 的分析结果。
Prepare 还将当前诊断工具源码复制至 `tool-source/`，并生成 SHA-256 清单，便于后续按本轮脚本重放。
Capture 默认从 vswhere 实例及现有 cache 的 VS 安装中选择 MSVC 目录版本最高的 vcperf；实际路径、版本以本轮日志为准。
需要固定采集器时传 `-Vcperf <vcperf.exe 路径>`。当前用户指定安装为 `D:/VS2026/Common7/IDE`。
要求该安装具有 v143（官方 samples）和 v145（轻量 exporter）、Windows SDK；binlog exporter 使用已安装的 .NET 11 SDK，无第三方包。
官方仓库按首次执行时的 HEAD 获取，实际 SHA 保存到 samples-commit.txt；SDK 固定 1.4.2。

Capture：唯一命名 session；只在 start 成功后 build；finally 只停止自身 session。没有权限或组件时保留错误，不伪造 JSON。
`/noadmin` 通常需要本机已获授权；本工具不自动修改系统授权。失败时查 vcperf-start.log，按微软文档由管理员配置权限后用全新目录重跑。
目录必须在 F:/AiluEngine/TestArtifacts 下并且未使用。完成后先检查 capture.json 的三个退出码和 vcperf-stop.log 的 dropped counters。

数据：

- raw.etl：原始 SDK 输入；timetrace.json：vcperf 官方转换，可在兼容 Chrome Trace Event 的查看器打开。
- build.binlog：完整 MSBuild 日志；msbuild-diagnostic.log：文本交叉检查；capture.json：命令、墙钟及环境。
- official-*.txt：未修改的微软 TopHeaders、RecursiveTemplateInspector、BottleneckCompileFinder、LongCodeGenFinder、FunctionBottlenecks 输出。
- insights.tsv / insights-symbols.tsv：补充 SDK 原始活动与符号；保留父活动、FE、包含者、时间频率及模板 key。
- binlog.jsonl / msbuild-spans.json：工程、target、task 时间和层级；projects.json 的工程 seconds **包含依赖等待**。
- translation-units.json/csv：FE + BE 累计活动时间；headers.json/csv：文件 inclusive/exclusive、事件次数、FE pass 数及 TU 集合。
- compile-instances.json/csv：按规范化源码路径、最近 compiler invocation 和 PID 区分编译实例，保留根 invocation 与工作目录。
  translation-units 的统计仍按唯一源码路径聚合；同一 CPP 编入多个目标会合并。headers / edges / templates 的 tu_count 也是源码路径去重数。
- include-edges.json/csv、include-chains.json：实际采集到的首次解析包含关系；PCH 内已有文件及 include guard 命中不能当作重复解析事件。
- templates.json/csv：按 specialization 名称聚合 inclusive/exclusive 时间、TU 和当时解析的文件；嵌套模板不能简单相加。
- dependency-snapshot/、tracked-dependencies.json、header-invalidation.json：CL 文件跟踪依赖及 PCH 传递失效预测，无触碰头文件实验。
- hotspots.md / timeline.svg：可重复生成的完整热点表、实际包含链和构建阶段时间轴。
- architecture-evidence.md / captured-project-graph.json / project-compile-work.json / pch-evidence.json：本轮工程引用、目录累计 FE/BE、第一方 Top30 头的工程范围、PCH 创建与 /Yu 使用命令、公共头失效范围。
  也可独立运行 `python Tools/BuildDiagnostics/Write-CompileArchitecture.py <本轮目录>`；要求采集退出码成功。
  工程边从本轮项目 XML 提取并限制到已采集节点，未求值条件，不是精确 ready-time 关键路径 DAG。
- templates-top30.json：完整保留前30项模板名称和位置集合，避免只查排名时加载巨型 templates.json；files 为活动文件，不是模板定义行号。
- template-source-locations.json/md：Locate-TemplateSources.py 为Top30补充本机第一方/MSVC源码声明行导航；文本匹配候选不是ETW精确触发行。
  可独立运行 `python Tools/BuildDiagnostics/Locate-TemplateSources.py <本轮目录>`；不会修改源码。

计量边界：FE/BE、header、template 是嵌套或重叠的 elapsed spans，不是 CPU samples。TU 工作总量不等于墙钟，也不是潜在节省时间。
当前 `/noadmin` 采集模式不采 CPU sampling；系统事件丢失计数为零不表示取得了 CPU 利用率或调度等待原因。
并行度按每个编译进程的 FE/BE 区间先取 union 再 sweep，未覆盖 compiler 启动、PDB 等间隙；不声称等于 CPU 利用率。
失效预测仅覆盖本次构建的 CL 跟踪源，未纳入未构建工程和额外 codegen 扇出。完整 include 图需结合源码；动态链只记录实际活动栈。
官方 RecursiveTemplateInspector 按 symbol key 管理根实例，不能直接当作跨 TU 全量汇总。templates.json 用原始事件按名称另行汇总。
本工具不自动给出“能节省多少墙钟”的结论；必须结合 binlog 调度、依赖门槛、PCH 屏障及尾部 TU 分析。

原始日志包含绝对路径、完整命令及工作区差异，分享前按需要检查内容。报告只链接证据，不把完整构建日志复制到 Doc。

两轮均通过核验后，可在不加载全部模板 JSON 的情况下生成前后对比：

```powershell
python Tools/BuildDiagnostics/Compare-Compile.py `
  F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-current `
  F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-optimized
```

结果写入 After 的 comparison.json / comparison.md。比较累计工作量、union、WCTR、墙钟、工程自有任务、头和两轮Top30模板并集。
保留新增/移除/变更的第一方输入路径、环境和工程 Debug 编译定义差异；单次观测变化不是某项优化的隔离加速比。

## 不编译的边界回归检查

```powershell
python ./Tools/BuildDiagnostics/Check-HeaderBoundaries.py `
  --contracts ./Tools/BuildDiagnostics/HeaderBoundaryContracts.json `
  --output F:/AiluEngine/TestArtifacts/CompileHeaderReview/header-boundaries.json `
  --inspect Engine/Inc/Objects/Serialize.h --inspect Engine/Inc/Scene/Scene.h
```

此脚本只读第一方源码，检查禁用依赖，失败时输出包含链并返回非零。
`HeaderBoundaryContracts.json` 中原有规则默认检查传递依赖。新增规则可指定 `mode` 为
`direct` 或 `transitive`，并用 `milestone` 指定启用阶段。
`--milestone M1` 至 `--milestone M5` 累计检查对应阶段及之前的规则，省略时检查全部规则。

脚本报告 `include_cycles`，每项包含强连通分量的成员和内部有向边。
先对起始源码生成包含该字段的报告，再用 `--baseline-cycles <报告路径>` 比较。
新增的循环边会出现在 `new_cyclic_edges` 中并使检查失败。未提供基线时只报告循环。
对源码副本运行时使用 `--root <源码根目录>`，并确认副本覆盖被扫描目录。
`reflection_outputs` 列出拥有 generated include 的源头、同名契约和待正常 codegen 创建的输出，不生成任何反射文件。
它同时遍历条件分支，不处理宏 include、外部树、PCH 或目标专属 include 搜索顺序，也不会解析 C++ 类型/模板。
因此通过只说明文本依赖边界符合契约，不代表可编译或已有性能收益；新反射源尚无 generated 输出时也必须在后续正常构建中验证。

组件族还可以独立检查类型原文、归属、族间依赖和聚合白名单：

```powershell
python ./Tools/BuildDiagnostics/Check-ComponentFamilies.py `
  --types-baseline F:/AiluEngine/TestArtifacts/ComponentFamilySplit-20261215/baseline-types.json `
  --output F:/AiluEngine/TestArtifacts/ComponentFamilySplit-20261215/final-component-families.json
```

合同位于 `ComponentFamilyContracts.json`。`--pending-codegen` 只暂缓生成输出及已退役旧生成源的检查；最终验收必须去掉此选项。
`--families-only` 仅供 M1 暂缓消费者迁移规则。统计为第一方文件的文本可达范围，包含头及 CPP，不是实际 TU 或性能数据。
