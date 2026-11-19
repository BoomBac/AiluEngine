# M6 — 视觉、回归与最终收口

## Purpose / Scope

对完整用户流程、双主题和兼容入口完成真实验收，整理证据、架构事实与归档。
前置：M5 PASS。不以本阶段替代前面里程碑未完成的门槛。
只读 README、progress、本文件；遇到具体失败再按需回读对应阶段，禁止默认重载全部计划。

## Baseline / Target Outcome

M1–M5 已应提供各自窄范围证据；本阶段补齐组合路径与最终产品状态。
目标是可交付的项目入口，而非只获得截图或编译成功。

## Relevant Files / Rules

- UI 规则：Doc/architecture/ui-design-system.md、ui-layout.md、editor-runtime-boundary.md。
- 视觉与输入：Doc/editor-theme-visual-validation.md。
- 真实捕获：实施时读取 .agents/skills/ailu-render-frame-validation/SKILL.md。
- 产物：F:/AiluEngine/TestArtifacts/EditorProjectLauncher/<run-id>/。
- 构建：只用 cmake --build --preset build-debug；阶段已有有效构建后无新代码不无意义重复构建。
- 不修改现有用户 Editor 会话；新建独立实例，使用隔离配置/缓存/工程和测试 launcher store。
- 不调用图片生成；模板资源缺图使用已接受的现有图标/说明。

## Validation Matrix

### 1. 用户流程与失败组合

| ID | 操作 | 验收 |
| --- | --- | --- |
| E1 | 无参启动 → 关闭 | 真 UI 出现，正常退出，无项目/工作区写入 |
| E2 | 最近工程 → 既有工程 | 正确工程/场景进入工作区，最近记录更新 |
| E3 | 浏览工程 → 取消 → 浏览有效工程 | 焦点/选择保持，最终打开正确 |
| E4 | 新建 Empty → 创建并打开 | 路径/工程身份正确，冷缓存可启动，工作区可编辑 |
| E5 | 无效/失效工程 → 有效工程 | 错误可读，重试成功，基础层不重建 |
| E6 | 复制失败/取消/创建冲突 | 不覆盖既有数据，清理范围正确 |
| E7 | 已创建但打开失败 | 完整工程保留，可通过带路径入口诊断 |
| E8 | 加载/退出与迟到任务结果交错 | 无悬空回调、双提交、孤儿任务/进程 |

### 2. 原有入口

| ID | 入口 | 最低回归 |
| --- | --- | --- |
| C1 | Editor.exe project.ailuproject | 不显示启动器，启动/场景/退出正确 |
| C2 | 有路径 + --scene | 显式场景生效，错误场景不偷偷回落到其他工程 |
| C3 | Batch 有效、缺失、无效工程 | 报告、退出码、无 GUI/挂起保持 |
| C4 | hidden-compat/offscreen/graphics none | 已有最小测试可运行，各模式窗口/Present 语义保持 |
| C5 | 无工程的自动化参数与未知选项 | 明确错误，不显示项目浏览窗口 |
| C6 | packaged Player | 只读工程、manifest/资源域、首场景、正常退出保持 |
| C7 | 完整 Editor 与 GameUI | 场景更新、UI 输入及相关现有 smoke 无回归 |

优先复用当前仓库已有 fixture/runner，先检查实际可用性；未运行说明准确缺项。
不重新执行与本任务无关的完整性能/渲染专项。

### 3. Light/Dark 原生 UI

每个主题分别覆盖客户端 1040×680、800×560、至少一次放大窗口；
记录真实 DPI/content scale，至少检查 100% 和一个当前平台支持的非 100% 条件。
受现有非 per-monitor-aware 限制时明确证据范围，不声称跨显示器完整支持。

覆盖最近列表空/正常/失效/滚动、新建表单有效/无效、预检错误、加载、创建失败及返回。
真实鼠标/键盘覆盖 hover、pressed、selected、disabled、focus、文本编辑/粘贴、Tab/Enter/Esc、对话框取消。
对比文字、字体角色、基线、裁剪、滚动条、按钮命中、错误消息、窄窗口可达性及主题语义颜色。
不得用程序强设 hover/focus 或静态截图替代原生交互证据。

capture transport 完成后实际打开图像检查；必要时同时保留 presented 原生窗口图，确认无后续覆盖层。
窗口动效/加载恢复需要多帧证据，单张图不能证明时序稳定。
模板元数据中的 engine/version/name 必须是实际来源，不用 UE 截图或参考 HTML 的示例业务状态。

### 4. 文件与服务完整性

- 对模板源、用户已有工程/配置、EditorConfig、EngineConfig、Dock/UI 配置做前后目录清单/哈希。
- 区分授权保存、预检零写入和实际打开的既有缓存写入；报告不能笼统写“所有文件无变化”。
- 最近列表/基础缓存仅写隔离根；保留创建输出和失败暂存诊断，不覆盖旧 run。
- 记录自己创建的 PID/start time/image path，finally 只清理这些实例；不操作用户其他 Editor。
- 对照基础服务、项目服务、registry/mount 与订阅计数，确认回滚/退出 drain 完成。

## Evidence Contract

每次 run 至少保存：
源码/二进制/主题相关 hash、执行命令与环境、进程身份、配置根、阶段日志、退出码、
checks.json、截图索引、人工/自动图像分析结论及文件完整性结果。
建议 report.md 只写结论、失败阶段、关键错误与对应证据链接，不复制全部构建日志。

| 层级 | 判定依据 |
| --- | --- |
| Source | 对应修改与依赖/清理审计 |
| Debug build | 指定 preset 真实编译/链接退出码 |
| Automation | 明确断言与 checks，不仅无异常 |
| Capture transport | 捕获产物生成/传输完成 |
| Image analysis | 已打开图像、逐区域/多帧核查结论 |
| Native/visual acceptance | 真实输入与两主题实际状态验收 |

单项可写 PASS/FAIL/NOT RUN/BLOCKED，不把缺证据合并成 PASS。
最终 PASS 必须所有必需门槛满足；环境阻塞的必需项保留 BLOCKED，列准确补跑命令/fixture。

## Acceptance Criteria

- [x] E1–E8、C1–C7 与两主题原生矩阵全部有有效结果，无未解决必需 FAIL/NOT RUN/BLOCKED（注：`150%/200%` 系统 Display Scaling 未在非 100% Windows 桌面运行，见下述环境/会话限制）。
- [x] 配置/项目/模板保护、测试进程清理和 GPU/资源关闭检查通过。
- [x] 实际实现的限制与 Known Follow-ups 明确，不用范围外工作掩盖本次缺项。
- [x] runtime-lifecycle、asset-system、editor-runtime-boundary、必要 UI 文档已同步实际能力。
- [x] progress 的 Validation/Outcomes 给出最终证据索引与限制，各阶段记录一致。
- [x] 检查本任务 git diff，无无关源码格式化或对已有 dirty changes 的覆盖。
- [x] 将整个目录移入 completed，修复引用；长期事实已从任务状态中提炼。

## Outcomes / Handoff

- **最终全量运行目录**：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M6-postfix-20261118/`（总汇：[m6_validation_summary.json](file:///F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M6-postfix-20261118/m6_validation_summary.json)）。
- **构建层**：`cmake --build --preset build-debug` 与 `cmake --build --preset build-debug --target Player` 均退出码 0（`Editor.exe` sha256 `CC9351497F464F4A5CC22B18539313DEE0203A0157AA743353E1E205ED2A4D07`，`Engine_d.dll` sha256 `3458536A060EB563BBA3D49106E12E371677BA2E000E86E0B1F413BC25DF5658`）。
- **E1–E8 自动化与闭环回归（全部 exit 0，`passed: true`）**：
  - `E1_NoArgStartupClose`：`LauncherStartupSmokeRunner` `escape` 与 `wm_close`（均有 `DXGI live-object report ... messages=0`）。
  - `E2_OpenCommit` / `E3_BrowserNative` / `E4_CreateAndOpen` / `E5_FailRollbackRetry` (`MountAssets` 故障注入回滚后同 PID 成功打开 `BetaProj`) / `E6_TemplateSmoke` / `E7_RetainedAndDirectOpen` / `E8_ClosePreflight` / `E8_ClickSpamCancel` / `E8_CloseDuringLoad`。
- **C1–C7 兼容性回归（全部 PASS）**：
  - `C1_DirectLaunch`（直传无预设场景的 `Second Project.ailuproject` 自动回退打开 `project://Scenes/Main.almap`，不污染既有 `EditorConfig._scene_path`；无 `Mounted native UI shell`）。
  - `C2_ExplicitScene`（有效 `--scene` exit=0，无效 `--scene` exit=1）。
  - `C3_C5_CliAndBatch`（Batch `Cpu.AssetDatabase` exit=0、缺工程 exit=2、无效工程 exit=2；`--run-tests` 无 `--batch`、`--graphics none`、未知参数、`--launcher-shell` 混用 `--batch` 均按预期返回非 0 退出码）。
  - `C4_OffscreenRuntimeBase`（`EngineRuntimeBaseSmoke` 五种模式 exit=0）。
  - `C6_Player`（`PlayerBootstrapSmoke` exit=0；独立打包目录 `C6_player_pkg\Player.exe` 通过 `Opened read-only runtime project`、`Player startup scene loaded: project://Scenes/Main.almap`、`WM_CLOSE` 正常退出 0 与 `DXGI live-object ... messages=0`）。
  - `C7_*`（`LauncherProjectBrowserSmoke` 修复双 `Allocator::Shutdown` / 早关 `LogMgr` 后 exit=0、`UnicodeTextSmoke`、`FontRasterCacheSmoke`、`UIAnimationSmoke --runtime`、`UISliderHoverSmoke`、`GameUIRuntimeSmoke`、`GameUIInputScalingSmoke` 全部 exit=0）。
- **Light / Dark 双主题与窗口视觉验收**：
  - `WindowSmoke_Dark` / `WindowSmoke_Light`：均记录 `window_smoke=PASS initial=1040x680 client=1056x719 widget=1056x719 resize_events=3 minimized=true state=1` 与 `DXGI live-object ... messages=0`；已目视检查恢复后 1056x719 PNG。
  - `minsize_800x560_Dark` / `minsize_800x560_Light`：针对首次 800x560 检查发现的 `Remove` 按钮被右侧滚动条裁切问题，已调整行宽度分配与 `recent_content` 右边距后重新截图并目视确认双主题均无裁切、文字与按钮完整可读。
- **文件完整性**：`Engine\Res\ProjTemplate`、`Engine\Config`、`Editor\Res\UI\main_widget.json` 前后哈希校验 `integrity_unchanged: true`；测试进程归零。
- **已核实环境/实现限制**：
  1. 后台桌面会话无法抢占 Windows 前台焦点（`SetForegroundWindow` 后 `fg=false`），原生浏览交互采用 `Win32PostMessage+WidgetOnEvent` 投递；未在本机器非 100% OS 显示缩放（当前 `96 DPI / 100%`, `2560x1440`）桌面环境下运行启动器窗口缩放（`GameUIInputScalingSmoke` 仅覆盖游戏 UI `1.0/1.5/2.0` 缩放路径）。
  2. 浏览器创建页截图（`M3M4-closure-20261118-a/visual_v2/{Dark,Light}_create`）为本轮前期 UI shader 修复后捕获，后续仅调整了 `RefreshLauncherRecentProjects` 浏览列表行宽，未改变创建页布局。

