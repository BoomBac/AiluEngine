# VS CPU Profiler：Develop / Release Editor 实测

日期：2026-11-30（Asia/Shanghai）。本次修复采样单位、固化自动捕获/解析流程，并分别运行真实 Editor。

## 结果

两个 Editor 均构建成功、完成有效的稳态采集并正常退出。相同场景的一次顺序采集中，Release 平均进程 CPU 占用比 Develop 低约 **42.2%**。
这是构建配置对比：Develop Engine 为 `/Od`，Editor 为 `/O1`；Release 两者为 `/O2`。它不是 FrameAllocator 优化前后 A/B，也不是帧率提升结论。

| 指标 | Develop / RelWithDebInfo | Release |
|---|---:|---:|
| 正式目标 PID | 38828 | 56352 |
| Process.TotalProcessorTime 测量窗口 | 30.005s | 30.016s |
| 窗口内累计 CPU 时间 | 25.984375s | 15.015625s |
| 平均占整机 CPU（12 逻辑处理器） | 7.217% | 4.169% |
| 单核等效占用 | 86.600% | 50.026% |
| ETL 时间范围长度 | 32.295s | 32.249s |
| 目标样本数 | 2732 | 1519 |
| 实际采样间隔 | 10ms | 10ms |
| 栈覆盖率 | 97.33% | 97.10% |
| 丢事件 | 0 | 0 |
| 名称命中率（含导出符号+偏移） | 99.63% | 99.54% |
| 退出码 | 0 | 0 |

CPU 百分比来自脚本在 Running 状态下的独立进程 CPU 时间差，除以实际窗口和逻辑处理器数。ETL 包含 attach/stop 边缘区间，
与约 30s 的进程 CPU 窗口不同；`capture.json.actual_capture_seconds` 还包含 stop/打包返回时间，不应用作 CPU 百分比的分母。
10ms 间隔下，2732/1519 个样本分别近似表示 27.32/15.19 单核 CPU 秒，不能按旧文本当成 2.732/1.519 秒，也不等于墙钟时间。

## 工作负载与构建

- 项目：`F:/AiluEngine/AiluTestProj/empty.ailuproject`；显式场景 `project://scene/pref_test.almap`，6 个实体，edit 模式。
- 固定相机位置约 `(17.52, 11.4631, 11.1806)`、FOV 60；相同旋转、曝光与 AA/SR 设置。
- 两次客户区均为 1491×902、SceneView 896×512。采集书挡检查均为可见、未最小化、非前台焦点；没有模拟输入或移动相机。
- 每次就绪后预热 120s，再取相隔 5s 的状态，确认帧号持续增加。Develop：7555→7880，采集后 10434；Release：7571→7890，采集后 10365。
  这些书挡跨度包含采集启动/停止开销，仅证明持续运行，不作为精确 FPS。
- 两次使用独立 `--editor-user-dir` 和相同配置/dock-layout 种子；VSync、多线程渲染、graphics jobs、增量绑定、异步 PSO 均保持原配置开启。
- Engine Profiler 关闭，Tracy 按原 preset 保留 ON/on-demand，本次未连接 Tracy。没有编译进程与正式采集并行。
- 当前工具 shell 找不到 `ailu` 命令，因此执行其对应的仓库 `develop/release` CMake presets：

```powershell
cmake --preset develop -DAILU_ENABLE_PROFILING_SYMBOLS=ON
cmake --build --preset build-develop --target Editor -- /p:LinkIncremental=false
cmake --preset release -DAILU_ENABLE_PROFILING_SYMBOLS=ON
cmake --build --preset build-release --target Editor -- /p:LinkIncremental=false
```

新增的 `AILU_ENABLE_PROFILING_SYMBOLS` 默认 OFF；本次 ON 为 Release Engine/Editor 添加 `/Zi /DEBUG:FULL /OPT:REF /OPT:ICF`，保留 `/O2`。
Develop 的实际生成配置为 Engine `/Od /Zi`、Editor `/O1 /Ob1 /Zi /Zo`。实际 vcxproj 设置及 EXE/DLL/PDB SHA256 已保存，
不根据 BuildIdentity 中未包含 target override 的通用 flags 字符串推断优化级别。

## 热点分析

下表分母分别是 2732/1519 个目标样本。包含统计只覆盖有栈样本；父子项不能相加。

| 路径 | Develop | Release | 判断 |
|---|---:|---:|---|
| `GpuCommandWorker::RecordCommandGroup`，inclusive | 1057 / 38.69% | 608 / 40.03% | 7 个 worker 上的命令录制是主要 CPU 工作，Release 样本绝对量明显下降 |
| `D3DContext::ProcessGpuCommand`，inclusive | 1037 / 37.96% | 578 / 38.05% | 上一行的内部路径；不能与上一行累加 |
| `Material::CaptureDrawState`，self | 80 / 2.93% | 32 / 2.11% | 逐 draw 状态/绑定捕获是可操作的项目热点 |
| `CommandPool::DeAlloc`，self | 25 / 0.92% | 28 / 1.84% | 少量样本，绝对量接近；不能把占比增大解释成明确回退 |
| `Engine.dll`，模块 self | 1713 / 62.70% | 666 / 43.85% | Engine 未优化代码在 Develop 中占用较高 |
| `nvwgf2um.dll`，模块 self | 273 / 9.99% | 267 / 17.58% | 驱动绝对样本接近；Engine 变轻后其相对占比升高 |
| `D3D12Core.dll`，模块 self | 95 / 3.48% | 103 / 6.78% | 同样不能仅比较百分比判断成本上升 |

主要源码入口为 `Engine/Src/RHI/DX12/D3DContext.cpp` 的命令录制/资源状态路径、`Engine/Src/Render/Material.cpp:472` 的
`CaptureDrawState`，以及 `Engine/Inc/Render/GfxCommand.h:389` 的命令回收。Develop 还显露出资源状态 unordered_map 查找、
Fnv1a hash、资源状态转换等未优化 STL/小函数成本；应优先使用 Release 判断生产热点。

线程 self 分布：主线程（入口/主循环栈推断）Develop TID 53036 为 987/2732（36.13%），Release TID 50060 为 456/1519（30.02%）；
渲染/提交线程（`GpuCommandWorker::RunAsync` 栈推断）TID 57308 为 635/2732（23.24%），Release TID 8968 为 426/1519（28.05%）。
其余主要 CPU 分散在命令录制 worker。ETL 未提供可用线程名，因此上述角色是栈/源码推断，不是原始 ThreadName 标签。

直接映射到 `FrameAllocator.cpp:11` 的 self 样本只有 Develop 3 个、Release 2 个。内联和锁/运行库成本可能归到其他位置，
不能据此声称分配器成本为零；此采样精度也不能验证先前约 11% 的分配微基准变化。没有在本次任务中继续迁移或优化业务模块。

## 启动诊断与符号质量

裸 CMake 输出首次因缺少运行时依赖以 `0xC0000135` 退出；随后仅为子进程 PATH 补充 release FBX、DXC、PIX 目录，未修改系统 PATH。
一次 Develop 的 60s 预热后 RPC 超时，过早清理；诊断重试后来恢复到第 1236 帧并正常退出。Release 首次冷启动超过 180s 就绪期限，
其额外 20s 采样中 `dxcompiler.dll` 占 1945/2103 self 样本（92.5%），`CompileDxcStage → ComputeShader::Compile` 占 2011/2103 inclusive 样本。
这支持同步 Shader 编译阻塞主循环的诊断，不能将旧 Sprite 预览错误日志直接当作根因，也没有证据将它归因于 FrameAllocator 锁。
上述异常/启动运行全部保留，未混入正式稳态比较。Release 将就绪期限放宽到 600s 后重试，约 10.093s 就绪，再完成 120s 预热与正式采集。

项目 PDB 按 trace GUID+age 校验：Develop Engine 2803/2803 地址解析（2734 带文件行），Editor 72/72（71 带行）；
Release Engine 1308/1308（1289 带行），Editor 42/42（40 带行）。它与全局名称命中率是不同指标。
NVIDIA 等模块有 `NVAPI_*`、`OpenAdapter10` 加较大偏移的命名结果，这些不能作为精确的驱动内部函数归因。

当前解析器还有一个既有边界：连续 xperf Stack 行按前一个 SampledProfile 关联，未交叉核对 Stack 自身 PID/TID。
Develop 的 WinMain 包含样本中，951 个来自主线程，另外两个 worker 各有一个零星命中，导致 `threads=3`；这不表示有三个主循环。
本报告以 self/模块计数和主要一致调用栈为依据。栈关联加强留作独立后续，不在本次单位修复中扩大修改。

## 工具变更与验证

- `ReportBuilder.cs` 两处固定 1ms 文本改为实际 `SampleIntervalMs`；JSON 采样数、占比和间隔口径不变。
- 新增 `DiagSessionProfilerSamplingTests`，通过 1ms、10ms、0.25ms 的真实报告生成与 JSON 校验；另对既有 501 样本真实会话重解析。
- 新增 `CaptureVsCpuProfile.ps1`：明确 Collector/config、独立 GUID、Running 状态门槛、有界采样、owned-process 清理、CPU 时间窗口、PDB/二进制身份及可选解析。
  mock 的启动失败/exit0+Created/attach 所有权路径及真实 native capture 均通过。
- `Analyze-DiagSession.ps1` 支持显式 dotnet/build root，默认报告/cache/bin/obj 使用 F: 唯一目录；默认路径实际解析通过，未修改 checkout 预建 DLL。
- 更新 `Test/ProfilingUsage.md`、`Test/PerformanceTesting.md`、解析器 README 和性能诊断 skill，包含验证过的
  `E:/VS2026/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe` 18.13.37829.3、100Hz/10ms 配置及真实 Editor 前提。
- 两次正式 Editor 退出 0，DXGI teardown 为 hr=0/messages=0；源场景/项目/配置哈希保持不变，原项目会话元数据已恢复，无任务 Editor 或 Running 采集会话遗留。

## 限制与后续边界

这是一次固定相机、VSync 开启、非前台焦点的单次顺序观测，未做统计重复、输入交互、图像验收、GPU busy 或帧耗时测量。
CPU Usage 采样不提供精确调用次数、锁等待时长或完整等待链；`NtYieldExecution`、SRWLock 样本不足以证明关键路径等待瓶颈。
两个配置的通用 Allocator 泄漏跟踪均关闭，不能用这次正常退出代替泄漏检测。
负面代理加载测试留下一个不运行的 Created 会话记录；CLI 无法 stop 该状态，有界 owner-only 调查未取得安全销毁接口，未修改共享服务/注册表。

若后续获授权优化，优先在 Release 对命令录制、材质 draw-state 捕获及命令回收做独立 A/B；不从本次数据自动开展业务迁移。

## 证据位置

根目录：`F:/AiluEngine/TestArtifacts/VSProfilerWorkflow_20261130/`。

- `captures/develop/`、`captures/release/`：各自 `cpu.diagsession`、`capture.json`、Collector 日志、`analysis/report.md` / `profile.json` / `run.log`。
- `captures/develop-diagnostic-stall/`、`captures/release-startup-diagnostic/`：启动补充证据，非正式比较。
- `observations/`：进程启动/退出、场景/相机/窗口/帧数书挡、失败运行；`state/`：隔离配置及引擎运行日志。
- `builds/`：构建日志、生成参数、二进制/PDB 哈希；`comparison-evidence.json`、`scene-settings-final.json`、`lifecycle-check.json`：对比及回收检查。
- `parser/`、`script/`：单位回归、真实重解析、自动捕获与 wrapper 验证。

`run-editor-capture.ps1` 是本轮负载编排证据；通用可复用入口为仓库的 `Tools/Profiling/CaptureVsCpuProfile.ps1` 与
`Tools/DiagSessionProfiler/Analyze-DiagSession.ps1`，完整复现命令见 `Test/ProfilingUsage.md`。
