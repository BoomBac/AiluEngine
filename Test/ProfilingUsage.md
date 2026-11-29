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

## 3. 使用 Visual Studio Profiler 深入采样 CPU

项目默认选择VS Profiler，不要求Tracy。通常先使用CPU Usage采样热点，只有需要精确调用次数、逐函数elapsed time或等待时再单独使用Instrumentation。
CPU Usage的Total CPU包含被调函数，Self CPU排除被调函数；先选择目标时间区间及线程，再看Call Tree、Hot Path和Caller/Callee。
CPU Usage采样的是活跃计算，不能据低CPU占比断言没有帧等待。Instrumentation记录wall time，含阻塞等待且扰动更高，应收窄采样范围。
不要把CPU Usage中的“.NET only”调用计数选项套到本项目的原生C++。

### 构建和符号

优先使用保留匹配PDB的优化构建，核对Editor/Player及Engine DLL的实际路径、配置、PDB匹配和源码版本。
2026-11-06核对本机既有benchmark Release生成项目：Engine/Editor均MaxSpeed，但Link/GenerateDebugInformation=false，不能仅凭工程写有PDB输出路径就认为可解析调用栈。
需要时建立独立的Release优化+符号诊断构建，并核对实际生成设置和VS符号加载结果；不覆盖既有benchmark二进制或改变日常preset。
本页没有替用户构建该诊断产物；Debug Profile Block输出仅作初步定位，不作为Release耗时证明。

### VS 界面操作

1. 选择目标可执行启动项目及匹配的优化构建，设置项目文件参数和正确工作目录，核对实际场景与相机。
2. 使用 **Debug → Performance Profiler（Alt+F2）**，先选择 **CPU Usage**。CMake项目需确认启动目标是Executable。
3. 可使用Start with collection paused，让资源/Shader/PSO完成预热后再Record；复现目标操作或慢帧，再Stop Collection。
4. 选定慢区间，按线程和模块分析Call Tree/Hot Path、Total/Self CPU；确认符号实际加载。需要调用次数/elapsed time时改用Instrumentation单独采集相关模块。
5. 把原始`.diagsession`、可导出的调用树/表格、构建与符号信息保存到本轮F盘任务目录；不只保留截图或热点百分比。

### 命令行采集（工具存在时）

先通过vswhere或明确安装路径查找`Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe`及AgentConfigs，并核对本机帮助。
2026-11-06本机vswhere只登记Visual Studio 2026 Build Tools，未找到该Collector及CPU配置；这不排除另有未登记的安装或Remote Tools，实际采集前需定位可用工具。
下例为微软文档的CPU attach流程模板，本机尚未实际采集验证。`$target_pid`应为已预热且身份已核对的目标进程，`$session_id`为未占用的1～255编号；不使用保留变量`$PID`。

```powershell
$collector = '实际安装路径/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe'
$cpu_config = Join-Path (Split-Path $collector) 'AgentConfigs/CPUUsageLow.json'
# 替换为任务进程、未占用会话编号和本轮F盘产物目录
& $collector start $session_id "/attach:$target_pid" "/loadConfig:$cpu_config"
# start成功后复现有界操作；结束或异常时，仅停止本任务成功创建的会话
& $collector stop $session_id "/output:$out/cpu.diagsession"
```

执行时检查每次退出码；start失败不可继续stop同编号，以免影响其他会话。采样率/配置及实际命令留档。
CLI导出的diagsession在VS中打开分析；采集完成不等于符号/调用树分析已完成。原生C++的CLI Instrumentation还需对应原生插桩准备，不能把CPU attach模板直接换配置冒充已支持。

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
