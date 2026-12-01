# Profiling workflow

统一导航：[性能测试与分析入口](PerformanceTesting.md)（适用场景、工具选择与文档索引）。

Profiler用于定位原因；正式benchmark runner用于验证修改后的收益。先固定同一项目/场景、相机、分辨率、VSync、线程模式与配置，记录实际构建/SHA。
需要保留的Editor工作先保存；新启独立实例前处理已有实例冲突，附加现有进程时核对目标身份。诊断与正式采样分别运行，产物放在F:/AiluEngine/TestArtifacts的独立新目录。

## 1. CPU / Editor / UI 的第一轮诊断

在仓库根目录执行；`$project`必须替换为实际项目文件的绝对路径。先确认该项目的启动配置加载目标场景；脚本本身没有切换场景或动态相机参数。

```powershell
cmake --build --preset build-debug
$project = 'F:/你的项目/项目名.ailuproject'
$out = 'F:/AiluEngine/TestArtifacts/profile-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
pwsh -NoProfile -File Tools/Profiling/CaptureEditorProfileBlocks.ps1 `
  -EditorExe F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe `
  -ProjectFile $project -OutputDirectory $out `
  -WarmupFrames 120 -SampleFrames 300
```

Debug preset启用内置Engine Profiler；native入口为`--profile-capture warmup samples output.csv`。
脚本启动一个新Editor并等待其自动退出，只清理自己创建的进程；默认启动方式为Hidden，没有E2E runner的前台/空闲门禁，不能将此输出当成正式前台benchmark。
脚本使用正常Editor初始化/保存路径，不提供runner的配置/布局隔离；先固定并记录启动配置，使用任务副本项目或确认当前Editor配置适合本次诊断。
当前脚本采样上限为300帧；长时间、交互轨迹或CPU调用栈分析直接使用下节VS Profiler。此流程不调用Player，Player仍存在独立运行期故障。

## 2. 读输出，建立可验证的假设

| 文件 | 用途 |
| --- | --- |
| profile-block-summary.csv | 按block查看mean/P50/P95/max，筛选反复出现的高成本区域 |
| profile-block-events.csv | 逐帧、线程和事件原始记录，检查慢帧对应的工作与等待 |
| ui-render-stats-summary.csv | UI draw/upload/cache等统计，判断是否存在过度重绘或上传 |
| ui-widget-draw-summary.csv | 按widget检查draw node规模，缩小UI调查范围 |
| capture-report.json | PID、采样帧数和产物路径，确认实际采集完成 |

block summary会把同名block在一帧内的事件求和；嵌套区间、worker工作和主线程等待可能重叠，不能将各block相加当frame wall。
该脚本分位数使用nearest-rank索引；runner使用线性插值。Debug/Profiler扰动和统计定义不同，不直接与Release runner的毫秒数比较或计算加速比。
先回答“它是否位于整帧临界路径”“是否随固定工作量异常增长”；局部block高或UI draw下降，本身不证明整帧会变快。

## 3. 使用 Visual Studio Profiler 采集与分析 CPU

项目可通过已验证的 Visual Studio 标准采集器自动采集 ETW CPU Usage，并把 `.diagsession` 自动解析为热点、调用栈和源码位置。
CPU Usage的Total CPU包含被调函数，Self CPU排除被调函数；用Call Tree、Hot Path和Caller/Callee定位活跃计算。
采样间隔由配置决定，解析报告必须读取trace里的实际间隔；采样占比可表示相对CPU热点，但采样不能精确给出调用次数或阻塞时长。
它只采集活跃计算，低CPU占比不能说明帧没有等待。对等待链应使用包含Context Switch/ReadyThread等事件的数据和相应WPA分析；Instrumentation可测经过时长但扰动更高，需收窄范围。
不要把CPU Usage中的“.NET only”调用计数选项套到本项目的原生C++。

### 构建和符号

优先使用优化开启且保留符号的构建，核对Editor/Player及Engine DLL的实际路径、配置、PDB匹配和源码版本。
2026-11-06核对本机既有benchmark Release生成项目：Engine/Editor均MaxSpeed，但Link/GenerateDebugInformation=false，不能仅凭工程写有PDB输出路径就认为可解析调用栈。
需要完整项目符号时，可在独立构建目录开启 `AILU_ENABLE_PROFILING_SYMBOLS`。它为Release Engine/Editor生成PDB，同时保留Release优化设置：

```powershell
cmake --preset release -B F:/AiluEngine/build/profiling-release `
  -DAILU_ENABLE_PROFILING_SYMBOLS=ON
cmake --build F:/AiluEngine/build/profiling-release --config Release --target Editor
```

核对实际生成设置及报告中的符号覆盖。`RelWithDebInfo`/develop此项目默认对Engine使用`/Od`、对Editor使用`/O1`；需要时可在明确诊断任务中单独采集，但它不代表优化版，不能将其吞吐与Release当成同条件性能比较。
VS Profile Blocks的Debug输出适合初步定位，不是Release耗时证明。

### VS 界面操作

1. 选择目标可执行启动项目及匹配的优化构建，设置项目文件参数和正确工作目录，核对实际场景与相机。
2. 使用 **Debug → Performance Profiler（Alt+F2）**，先选择 **CPU Usage**。CMake项目需确认启动目标是Executable。
3. 可使用Start with collection paused，让资源/Shader/PSO完成预热后再Record；复现目标操作或慢帧，再Stop Collection。
4. 选定慢区间，按线程和模块分析Call Tree/Hot Path、Total/Self CPU；确认符号实际加载。需要调用次数/elapsed time时改用Instrumentation单独采集相关模块。
5. 把原始`.diagsession`、可导出的调用树/表格、构建与符号信息保存到本轮F盘任务目录；不只保留截图或热点百分比。

### 命令行自动采集与解析

本机已验证Collector位于`E:/VS2026/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe`，版本18.13.37829.3；`AgentConfigs/CpuUsageLow.json`配置100 Hz（10 ms采样间隔）。脚本默认探测该路径，并允许覆盖Collector/config。命令检查/采样率参数以本地安装帮助为准，实际以报告记录的trace间隔为准。

直接启动尚未部署依赖的 CMake Editor 输出时，子进程 PATH 还需包含仓库的 `Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/release`、
`Engine/Ext/Packages/dxc/bin/x64` 和 `Engine/Ext/pix`。Develop/RelWithDebInfo 与 Release 均链接 release FBX；Debug 使用 debug FBX。
可仅在调用脚本的会话内临时补充 PATH，采集后恢复；不要修改系统 PATH。缺失依赖导致的 `0xC0000135` 启动失败不作为有效采集。

```powershell
$output = 'F:/AiluEngine/TestArtifacts/<任务目录>/editor-cpu'
$old_path = $env:PATH
$env:PATH = "$PWD/Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/release;$PWD/Engine/Ext/Packages/dxc/bin/x64;$PWD/Engine/Ext/pix;$old_path"
try {
  & Tools/Profiling/CaptureVsCpuProfile.ps1 `
    -Executable 'F:/AiluEngine/artifacts/out/editor/bin/x64/release/Editor.exe' `
    -Arguments @('<project-file>') -Visible `
    -WarmupSeconds 120 -DurationSeconds 30 `
    -OutputDirectory $output -SymbolPath '<matching-pdb-roots>'
} finally { $env:PATH = $old_path }
```

脚本也支持将已确认身份且可控的`-ProcessId`作为目标进程；现有交互式Editor可用Attach，独立Editor可用`-Executable`启动。`-Visible`可让新实例显示窗口；不指定则后台启动。真实窗口交互/Present工作应使用前台可见方式，并确认目标项目已进入预期场景、负载稳定。独立启动的采集进程由脚本跟踪，结束时先发主窗口关闭请求，超时后才终止该脚本拥有的进程树；Attach现有Editor时不会关闭用户进程。脚本只有在本任务会话确认进入`Running`后才会采样和停止该GUID。实测CLI在加载代理失败时也可能返回0并留下`Created`状态，因此不能仅以退出码判断启动成功；失败时不对未运行或其他采集会话发stop。

默认采集结束后调用`Tools/DiagSessionProfiler/Analyze-DiagSession.ps1`，输出`report.md`、`profile.json`、`prompt.md`、采集身份与run日志；用`-NoAnalyze`可暂缓解析。`capture.json`还记录Process.TotalProcessorTime窗口、目标进程CPU秒及单核等效/整机百分比；这些独立于ETW热点样本，异常退出时保留null而不伪填0。支持`-NoSystemSymbols`避免联网下载系统符号，`-SymbolPath`提供项目PDB目录，`-AnalyzerDll`和`-DotNet`可指定解析器位置。CPU样本有栈比例和项目模块符号覆盖率须分别检查；跳过系统符号后不能称全报告符号覆盖100%。解析器按照实际采样间隔报告采样单位；样本计数是统计权重，不是每次函数调用计数。

本机已用带匹配PDB的优化CPU进程验证过自动启动/采集/停止/解析全链路。此次8秒有界采样得到501个目标进程CPU样本、499个有栈样本，项目模块49个地址全部解析；没有覆盖完整Editor界面/场景验收。原始包和报告见当次任务目录，不将这项工具验证当成项目Editor的性能结论。

2026-11-30 另完成了 Develop/Release 真实 Editor 的同场景采集：120s 预热、30s CPU 窗口、连续帧推进检查、正常退出、匹配项目 PDB 和系统符号解析。
启动期 DXC 长耗时与失败运行单独保留，未混入稳态数据；结果、编译参数及可信度边界见
[实测报告](../Doc/exec-plans/completed/vs-profiler-workflow/editor-cpu-comparison.md)。该 CPU 验证仍不代表完整视觉验收。

VS Profiler命令行Instrumentation需要单独的原生插桩准备，不是把CPU Usage配置替换后即可用的同一流程；需先核实具体安装版本与受支持工作流。

官方依据：[CPU Usage](https://learn.microsoft.com/en-us/visualstudio/profiling/cpu-usage?view=visualstudio)、
[Instrumentation](https://learn.microsoft.com/en-us/visualstudio/profiling/instrumentation?view=visualstudio)、
[VSDiagnostics CLI](https://learn.microsoft.com/en-us/visualstudio/profiling/profile-apps-from-command-line?view=visualstudio)。

## 4. GPU与图像分析

- GPU Pass、提交和Present/Fence等待：单独做PIX诊断，使用相同场景和配置记录队列/Pass关系。调试层、PIX、DRED等配置需明确留档。
- 图像或动态时序变化：按仓库render-frame-validation技能采集对应pass/resource与相机序列，验证修改的正确性；Profiler不是图像验收。

runner的gpu_queue_elapsed_ms包含队列空隙，并非GPU busy；当前生产逐pass/busy无可信来源的字段仍unavailable，不能拿旧rolling timer补成正式数据。
Player出现device removal/异常退出时，先利用保存的Windows事件/minidump及独立DRED对照定位稳定性，失败运行不作性能比较。

## 5. 修改后回到Release runner

一次只改变一个待验证因素，先做相关正确性检查，再跑同机、同case/version、同场景/分辨率/模式的Release完整三轮。
关闭Tracy、Engine Profiler、PIX和调试采集开关；比较逐轮P50/P95/P99、噪声区间及预算，而不是只比较局部block。
VS诊断会话也应先停止；正式runner不附加VS Profiler或调试器。
真实退化或收益不稳定时采用A/B/A；保留所有失败，不删慢帧，不用诊断运行替代正式配置。
现有E2E case使用固定的小型RHI fixture；若优化针对pref_test等真实项目场景，应先新增匹配的runner case与正确性oracle，不能据小fixture结果宣称目标场景收益。

冻结/比较命令见已归档计划的[HOWTO](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md)，
下次runner优先补采项见[BenchmarkUsage](BenchmarkUsage.md#next-full-runner-backfill)。

本流程的项目级skill为[ailu-performance-profiling](../.agents/skills/ailu-performance-profiling/SKILL.md)，可用`$ailu-performance-profiling`调用。
