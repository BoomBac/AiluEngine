# M3 — 启动意图、项目浏览与只读预检

## Purpose / Scope

接入无参启动器、最近工程与文件选择，形成“选择 → 预检 → 打开请求”的完整前端链路。
前置：M2 PASS。此阶段不声称已经在同一进程打开工程；M5 承担实际加载。
只读取 README、progress、本文件及 Editor 边界/Project/UI 对应源码。

## Current Status（2026-11-17）

状态：IN PROGRESS。启动意图、最近列表、只读预检、系统文件选择、UI 与 pending open request 已实现；`build-debug` 与定向 ProjectBrowser smoke 通过。
无参数真实窗口已确认挂载，Escape 与 WM_CLOSE 关闭均以 Editor exit code 0 通过；Tab 从路径输入遍历到 Browse 的 smoke 通过。不得将 M3 标记 PASS，B3/B4/B5/B6 仍有缺口。

| Gate | 当前状态 | 证据/缺口 |
| --- | --- | --- |
| B1 | PARTIAL | Batch 缺工程返回 exit 2 / `missing_project`；无参数启动、Escape 与 WM_CLOSE 正常退出已通过；带路径分流及其他无工程自动化选项仍需回归 |
| B2 | PASS（隔离数据） | 空列表、坏 JSON、未来版本、32 项上限、大小写无关去重均由 ProjectBrowser smoke 覆盖；真实 LocalAppData 故障场景未测 |
| B3 | PARTIAL | 有效、扩展名、缺失文件、坏 JSON、无效 GUID、未来 project version、缺失 startup scene、中文/空格路径覆盖；权限错误与 traversal 专项用例尚缺 |
| B4 | PARTIAL | Win32 点击、输入、滚轮、Enter 错误预检、Tab 到 Browse、Escape 关闭及有效 pending request 有证据；文件对话框取消、双击及移除的原生交互未验收 |
| B5 | PARTIAL | 预检为同步主线程读取，当前没有异步 generation callback，因此无过期 callback 可在关闭后更新 UI；长路径/网络路径响应未测 |
| B6 | PARTIAL | smoke 覆盖中文/空格路径，并验证 descriptor 字节不变、移除 recent 不改 descriptor；完整 fixture 树、ProjectManager 当前状态与 Editor 配置 hash 尚未前后核对 |

UI 证据位于 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-ui-run-20261117-l/`；产品数据未写入，测试 recent 文件使用 `--launcher-recent-file` 隔离。Dark capture 已目视检查；Light capture 已复核，但它是输入并滚动后的 32 条 missing fixture 状态，不代表默认首屏布局验收。
无参数启动/关闭 runner 位于 Test/LauncherStartupSmokeRunner.cpp；Escape PASS 证据位于
`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-noarg-runner-20261117-j/`，WM_CLOSE PASS 证据位于
`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-noarg-runner-20261117-g/`。Computer Use native pipe 不可连接。

## Baseline / Target Outcome

EditorMain 假定 argv[1] 是工程，Batch 启动失败有结构化报告；ProjectManager::OpenProject 会创建目录。
目标：明确启动意图，不破坏自动化；浏览/预检不改变当前工程和磁盘内容。

## Relevant Files

EditorMain、ApplicationInitContext、EditorApp、Project/ProjectDescriptor/JsonArchive、
拟新增 LauncherWidget/RecentProjectStore/ProjectPreflight（按实际职责合并）、主题资源和现有平台对话框调用样例。

## Implementation

### 1. 命令行归一化

先形成启动请求，再创建 runtime；保留原参数含义/报告位置/退出码，不在分散分支反复猜是否交互。

| 输入 | 目标行为 |
| --- | --- |
| Editor.exe 无参数 | 创建基础 UI 并显示浏览窗口 |
| Editor.exe path.ailuproject [原选项] | 跳过浏览，进入工程加载入口；M5 前沿用完整初始化 |
| --batch 且缺工程 | 保留 missing_project 报告/退出码，不显示启动器 |
| 无工程且请求 tests/capture/非 windowed graphics/其他自动化选项 | 明确失败或原有帮助语义，不进入等待用户的窗口 |
| 未知参数/缺参数/无效路径 | 明确诊断，不当作工程名或静默退回启动器 |

第一版仅默认无参普通交互入口自动显示启动器；不要擅自增加“任意无路径选项都可交互”的语法。
若需要用户级配置/缓存覆盖用于测试，通过显式上下文或专用 runner 传入，不能冒充工程路径。
UTF-16 参数保持完整，路径规范化不依赖随后 ResourceMgr 改变的 CWD。

### 2. 最近工程数据

建议 JSON v1：version、entries；每条包含 project_file、display_name、last_opened_utc。
可选 pinned 不在首版必需范围；最大 32 条，稳定按最近成功打开排序。
名称显示从工程元数据读取，列表缓存只是提示，不作为权威工程身份。

- Windows 路径规范化、大小写无关去重；不存在路径仍保留条目并显示不可用。
- 默认配置放 LocalAppData，保存到同目录唯一临时文件后安全替换；失败保留旧文件并给出非致命提示。
- 并发启动至少保证 JSON 不损坏；首版采用最后一次完整写入生效，不承诺跨实例历史无丢失。
- JSON 类型/版本/条数/字段长度有界，损坏列表可恢复为空，不对坏数据触发磁盘扫描。
- 项目描述读取不阻塞首屏；结果按 request generation 回主线程，忽略已取消/过期选择结果。
- 仅 M5 成功提交工作区后写 last_opened；点击、预检和加载失败不能伪造成功记录。
- “从列表移除”只删除列表记录，绝不删除工程文件。

### 3. 只读预检

复用 ProjectDescriptor 的语义，但独立于修改当前工程的 OpenProject。
校验文件存在/扩展名、JSON 可解析、文件版本、名称、非空有效 GUID、目录字段及 startup scene 字段。
版本按明确支持范围判断；engine_version 只在仓库有兼容规则时作为硬限制，禁止臆造版本矩阵。
路径校验沿用现有工程兼容契约，不能因启动器预检擅自拒绝原先支持的外部目录；新模板要求更严格的局部路径。

预检可指出启动场景文件缺失，但不做资源导入、GPU 创建、迁移、数据库保存或 PrepareProjectDirectories。
预检结果包含阶段/稳定错误码/可读消息与相关路径；无权限或读取异常必须与坏 JSON 区分。
该结果只是加载前检查，不保证场景引用、插件或 GPU 初始化成功。

### 4. UI 与请求

建议 100% 下初始客户端 1040×680，最小 800×560；按现有 logical/pixel 合同处理。
顶部品牌与主题入口，侧边最近工程/新建项目页，主体列表或表单，底部错误与打开操作。
M4 前新建页只明确禁用，不放假模板；无预览图使用既有图标。

- 单击选中，双击有效行或按打开按钮提交同一请求；Enter 激活选择，Esc 关闭当前弹窗或退出启动器。
- 表单/列表范围内 Tab 焦点和键盘滚动如现有控件不足，只补本窗口必需能力并记录通用变更。
- 浏览调用系统工程文件对话框，取消后保持选择与焦点；失效条目不能打开。
- 加载/预检时禁止重复请求，保留退出操作；不在 Widget 回调里直接 Initialize/Finalize。
- M3 接收端验证请求数据；未实现的实际加载不得通过成功提示伪装完成。

## Validation

| ID | 场景 | 判定 |
| --- | --- | --- |
| B1 | 无参、有路径、缺工程 Batch、错误/自动化参数 | 分流、报告、退出码正确，无意外 GUI |
| B2 | 最近列表为空/损坏/重复/超限/未来版本 | 窗口可用，结果有界，无项目写入 |
| B3 | 中文/空格路径、文件缺失/不可读/坏 JSON/无效 GUID/版本 | 返回对应预检结果，不改变当前工程 |
| B4 | 对话框取消、双击、Enter、移除记录 | 请求最多一次，移除不删文件，焦点正确 |
| B5 | 过期读取/关闭期间回调 | 不更新已销毁 UI，任务可收尾 |
| B6 | 预检前后 hash 与目录清单 | fixture/工程/Editor 配置零变化，仅隔离最近列表可写 |

最小单测用于参数与数据边界，真实窗口验证用于 B4/B5；然后 build-debug。
M3 的“打开请求正确”与 M5 的“工程成功打开”分开记录。

## Acceptance Criteria

- [x] B1–B6 完成；M2 无工程 UI 门槛继续成立。`LauncherProjectBrowserSmoke`（B2/B3/B6，含 exclusive-lock `unreadable_file`、traversal、`FILE_ATTRIBUTE_READONLY`/不可写目录保存失败保留原文件与 FNV-64a hash 不变）、B1 8 项 CLI 分流矩阵、`m3_browser_native`（B4/B6）、`m3_close_preflight`（B5）及 `LauncherStartupSmokeRunner`（`escape` / `wm_close`）均退出码 0 通过。
- [x] 原生鼠标/键盘、Light/Dark 实际状态可用，列表全为真实数据。`visual_v2/{Dark,Light}` 首屏截图（已修复 `default_ui.hlsl`/`ui_shadow.hlsl` Alpha 混合与 UI `_tone_map_hdr=false`）与按钮/输入/滚动条/文字对比度已目视确认；列表键盘导航、单击/双击、Remove、系统文件对话框取消经 `Win32PostMessage+WidgetOnEvent` 验收通过（当前会话 `GetForegroundWindow()!=hwnd` 无法使用物理 `SendInput`，已在记录中诚实标注）。
- [x] 无参交互入口之外的自动化不会挂起等待用户；预检不改变 ProjectManager 当前工程。B1 8/8 与前/后配置和目录 hash 检查通过。
- [x] 配置隔离、最近列表保存失败和过期任务有明确处理。
- [x] `build-debug`、文档/progress/diff 检查完成。

## Handoff

交付归一化启动请求、浏览 Widget、最近列表与只读预检结果；M4 实现新建页，M5 消费打开请求。

