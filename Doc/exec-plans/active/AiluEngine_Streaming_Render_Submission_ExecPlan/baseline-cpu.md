# M1 continuation — Debug / Develop CPU baseline

## Purpose / Scope

按 2026-12-03 用户续跑要求，在进一步修改调度器前，冻结当前 M1 工作区并建立 Debug、Develop 两套 CPU 基线。
本基线只测 CPU；不采 GPU timestamp、PIX 或图像，不包含 M2 实现。此数据不是最初 `0737b9e2` 未修改版本的基线。

## Architecture Constraints / Baseline

- 当前 M1 仍在 `WaitForMain` 后消费整帧；RenderPipeline 在下一次前端渲染前等待上帧完成。
- `--submission-profile-capture` 在主线程 `_after_update` 读取稳定的 `DisplayData`；此 delegate 后才触发 `NotifyRender`。
- 异步行的 `snapshot_frame_id` 对应上一已完成渲染帧；`observed_main_frame_id` 与 `frame_interval_ms` 对应主线程观察区间。
- 不添加等待、不改变队列语义；预分配样本，采样结束后统一写 CSV。每帧进程内存查询有少量测量扰动。
- M3 启用同帧 streaming 前必须将该观察点迁移至同步 CPU-complete 快照接口，不能继续依赖 M1 admission。

## Target Outcome / Relevant Files

入口：`Editor/Src/EditorMain.cpp`、`Test/RunStreamingSubmissionBaseline.py`；独立重算/对照检查：`Test/AnalyzeStreamingSubmissionBaseline.py`。
复用 `Test/E2eBenchmark.py::Stage` 隔离 runtime/项目、现有 CREATE-SCENES fixture generator；不使用强制串行的 E2E 帧采样器。
每套配置、每个场景运行 3 个独立进程，每次 180 帧预热、300 帧采样；每个进程启动前保留 CPU 空闲门禁观测。

| 场景 | 用途 | 固定设置 |
|---|---|---|
| `editor.idle` / EmptyEditor | 小场景/固定开销 | CPU state batching on |
| `render.cpu.prepare.16k` | 16K primitive 场景准备/剔除压力 | 固定相机、CPU state batching on |
| `render.cpu.submission.4k.mixed` | 高 DrawCall/多状态命令录制压力 | CPU state batching off，检查至少 3000 实际 SceneDraw |

共用：VSync off，async render on，Graphics Jobs on，async PSO off，固定相机/seed17，主窗口 1280×720，实际 SceneView 目标 768×384。
`--render-size 704x384` 是 GameView 请求；SceneView 按 Dock 量化，不混用这两种尺寸。
每次采样保留实际实体数、尺寸、线程开关和 Engine build configuration，用于拒绝错误负载。

## Validation / Results

PASS。Debug 使用默认 `build-debug`；Develop 为本次用户明确要求的数据构建，使用 develop build directory 的 `RelWithDebInfo` Editor target。
编译开关、实际 Optimization、二进制 SHA256、源码快照及 tracked patch、场景/配置哈希、启动命令、退出状态、原始 CSV 与 P50/P95/P99 保存到本轮 F 盘目录。

最终仅使用以下两个 cohort，共 18 进程、5400 个样本：

- `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_cpu_debug_03\`
- `F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_cpu_develop_03\`

独立重算和控制变量汇总：`F:\AiluEngine\TestArtifacts\StreamingRenderSubmission_20261203_cpu_report_03\report.json` / `report.md`。
原生源码 SHA、同一场景文件/GUID、启动输入 SHA、实际配置/实体数/尺寸/线程开关、加载插件 ID/version 集合均一致；选用进程退出码全为 0，PSO miss/skip 全为 0，日志 ERROR/FATAL/assert marker 全为 0。

下表单位 ms，为三次独立运行各自 P50/P95 的中位数，不合并 900 帧重算分位数。

| 配置 | 场景 | 帧间隔 P50 | 帧间隔 P95 | native record sum P50 | submit CPU P50 | first submit P50 |
|---|---|---:|---:|---:|---:|---:|
| Debug | EmptyEditor | 6.911 | 7.598 | 2.776 | 0.943 | 3.305 |
| Debug | 16K preparation | 136.374 | 152.469 | 2.944 | 1.016 | 3.699 |
| Debug | 4K mixed / 8064 SceneDraw | 64.088 | 66.397 | 32.931 | 1.423 | 28.800 |
| Develop | EmptyEditor | 1.261 | 1.631 | 0.499 | 0.248 | 0.449 |
| Develop | 16K preparation | 52.827 | 66.975 | 0.906 | 0.422 | 0.870 |
| Develop | 4K mixed / 8064 SceneDraw | 17.336 | 18.618 | 8.641 | 0.518 | 6.701 |

CPU 指标包括：主线程边界间隔、native recording work sum、submit CPU wall sum、batch work/queue time、record wait/help、首录制/首提交延迟、groups/lists/submits、队列与 in-flight 高水位。
batch/native 工作之和可重叠，不相加推导整帧成本；主线程间隔包含 Present 与等待，不等于 exclusive CPU busy。
Develop 的 Engine 当前 `/Od`、Editor `/O1`，不是 Release；两套配置分别形成后续同配置 A/B 的基线，不宣称二者差值等于某个优化收益。

## Milestones / Current Milestone / Progress / Outcomes

这是 M1 后、M2 前的 CPU preflight，不增加新的实现 milestone。前置已完成；M2 尚未实施。
新增的轻量入口不连接 Tracy、不使用内置 Profiler 录制、不采 UI/widget 明细；每帧仅保留 CPU 快照及进程内存，结束后统一写盘。
最终 C++ 源码相对实际构建/采样的冻结源码只有 CLI 分行格式变化，已检查去空白内容相同；无需为此重复采样。

## Decision Log / Surprises & Discoveries

- 初次 Debug fixture generator 是旧 ABI exe，退出 `0xC0000139`，未产生计时样本；已单独构建 RhiValidation。
- Debug `_02` 拦下请求/实际 SceneView 尺寸不一致；完整 `_03` 使用实际 768×384。
- Develop `_01` 单独生成 fixture 改变资产 GUID，不参与最终对照。后续配置/A/B 必须 `--fixtures-root <首次Debug目录>/fixtures`。
- Develop `_02` 发现自动加载 Blender 插件为旧 ABI、启动 `LoadLibrary error=127`；重编该插件，完整重采为 `_03`，未对白名单放行该错误。
- Develop `_03` 在采样前冻结自动加载插件 manifest/DLL，并在每次进程前后校验 hash 和实际加载成功。Debug 插件补充归档至该 cohort 的 `autoload-plugins/`，其 DLL mtime 早于所有采样且本轮未重编 Debug 插件；采样后补档这一限制记录于 `supplemental-plugin-freeze.json`。
- 旧 `stage.json` 的 runtime 路径别名含 staging 前配置索引；实际输入以 `run.json.input_hashes` 和 `inputs/` 为准，汇总已重新校验。未来 runner 已修正路径键。

复现后续 Develop / A/B 的关键参数：

```text
python -B Test/RunStreamingSubmissionBaseline.py --configuration Develop
  --executable <Develop Editor.exe> --build-directory F:/AiluEngine/build/develop
  --rhi-executable <Debug RhiValidation.exe>
  --fixtures-root F:/AiluEngine/TestArtifacts/StreamingRenderSubmission_20261203_cpu_debug_03/fixtures
  --output-root F:/AiluEngine/TestArtifacts/<fresh-task> --warmup-frames 180 --sample-frames 300 --repeats 3

python -B Test/AnalyzeStreamingSubmissionBaseline.py <Debug-root> <Develop-root> --output <fresh-report-root>
```

## Non-goals / Limits

无 GPU busy、队列空洞、GPU 正确性、视觉或 leak-free 验收。Debug 退出日志中的既有 Type::InitBaseTypeInfo 分配泄漏警告保留。
SW_HIDE 是启动请求，未持续验证前台/原生可见性；CPU idle 为启动前门禁，未锁频或持续控制温度/背景负载。
主帧 ID 为 180..479，异步后端快照为 179..478；属于逻辑应用帧关系，不充当 GPU/context frame ID。

## Known Follow-ups / Resume Protocol

本轮完成后，后续改动必须使用相同场景、开关、采样方法与构建配置对照。CPU 等待链的精确分解、GPU busy/队列空洞与视觉正确性不属于本轮证据。
先读 README、progress、本报告，再读取当前 milestone。M2 尚未开始；不把只读预审或本轮基线当作 M2 验收。
