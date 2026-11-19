# Editor 项目启动器 ExecPlan

## Purpose

双击 `Editor.exe` 后，先使用引擎原生 UI 显示最近工程、浏览打开和模板创建窗口。
成功选择工程后，在同一进程进入可编辑的工作区；复用窗口、图形设备、字体、主题、控件与 UI 渲染能力。
本计划描述待实现目标，不代表无工程启动或回滚能力当前已经存在。

日期：2026-11-17。规模评估：大型任务。涉及 Application/EngineRuntime、资源挂载、UI 帧调度、Project 与 Editor 生命周期，
且每阶段只需任务的一部分上下文，按当前用户自定义指令拆分为目录。

## Scope

- 无工程基础应用与 Engine/Editor 内置资源初始化。
- 无 Scene、Camera 和三维 Renderer 的原生 Widget 窗口。
- 最近工程、系统文件选择、只读工程预检和错误显示。
- 模板清单与有效 Empty 工程创建，文件写入失败时不破坏用户数据。
- 启动器到完整 Editor 的同进程交接、部分加载失败清理和再次尝试。
- Light/Dark、带路径启动、Batch、图形模式、Player 与现有 GameUI 的相关回归。

## Non-goals

- 成功进入工作区后的任意热切换工程、多进程工程管理、多个引擎版本安装和升级。
- 商店、账号、网络模板、C++ 工程生成，以及首版 Empty 之外的游戏模板。
- 另建 Win32 自绘控件、浏览器、Qt 或 ImGui 业务 UI；系统文件/文件夹对话框仍可使用。
- 全面重写 ResourceMgr、渲染管线、输入或 DPI 系统；不为工具窗口创建假工程、假 Scene 或 Camera。
- 默认生成图片、模板预览图或纹理；使用现有图标和文字，缺失预览不阻塞功能。
- 自动修复或迁移用户工程；实际打开沿用已有兼容策略，预检本身绝不写入工程。

## Architecture Constraints

### Ownership 与依赖

| 层 | 目标职责 | 不应承担 |
| --- | --- | --- |
| Application | 窗口、输入、主/渲染线程调度、应用帧号、阶段编排 | 最近列表、模板卡片、具体 Editor 主题 |
| EngineRuntime | 持有基础及工程服务、阶段初始化/清理 | Editor 窗口逻辑、新的全局状态中心 |
| ResourceMgr | 内置资源加载、工程资源挂载/卸载、既有 registry 与 GPU 资源生命周期 | 工程浏览 UI、模板业务展示 |
| Project 模块 | 工程描述语义、只读校验、文件创建的通用部分 | Widget、主题、Editor 回调 |
| EditorApp | 启动器状态机、项目加载协调、工作区与插件/自动化服务 | 绕过 runtime 生命周期直接创建底层全局对象 |
| 启动器 Widget | 真实列表、表单、错误和操作请求 | 后台线程改 UI、事件回调内同步重建 runtime |

`ResourceSystem` 当前为 `ResourceMgr` 的别名，不设计两套并行资源 owner。
不新增全局管理器；接口名称在里程碑中为建议，实际实现优先沿用现有类型。
保留完整初始化入口作为兼容编排，不能以启动器新模式改变 packaged Player 的只读资源语义。

### 目标启动路径

```text
解析命令行与启动意图
  ├─ Batch/非交互：既有校验、报告、退出码；不弹启动器
  └─ 交互 Editor：基础应用 + 图形 + Engine/Editor UI资源 + UI
       ├─ 显式工程：直接加载
       └─ 无工程：项目浏览 / 创建 → 只读预检 → 工程加载请求
                                  ↓
                    工程挂载与资源 / 运行服务 / 场景 / 工作区
                         ├─ 成功：提交 → 更新最近记录
                         └─ 失败：回滚工程阶段 → 返回浏览窗口
```

基础服务在同一进程只初始化一次。工程阶段失败不调用销毁全部基础服务的 Finalize 后继续运行。
UI-only 复用现有 GPU frame slot、命令池、fence、资源退休、合成颜色空间与 Present；不写第二套绘制后端。
仅由主线程状态转换挂载工程；后台任务只进行已核实线程安全的文件工作。
先停止任务/回调，再释放业务与场景，排空渲染/GPU 后释放资源，最后销毁窗口和底层服务；具体依赖顺序以源码核实结果为准。

### 数据与持久化

- 产品最近列表：`%LOCALAPPDATA%/AiluEngine/Launcher.json`；基础缓存：同级 `Cache/Launcher/`。
- 测试使用显式配置覆盖到 F 盘任务目录；覆盖字段经应用上下文传入，不依赖全局 CWD 或伪工程。
- Engine/Editor 资源根显式解析；项目配置只能影响成功挂载后的工程服务，不能提前破坏启动器基础路径。
- 最近列表读取有界、路径规范化去重、安全替换写入；损坏文件不阻塞启动。
- 工程预检无目录创建/资源导入；实际打开可能产生的已有缓存/迁移行为单独记录，不能宣称实际打开零写入。
- 模板创建提交后成为用户工程；首次打开失败保留该工程，不能按“事务回滚”删除整个工程。
- Light/Dark 共用控件几何、信息与操作；Engine 通用 UI 不认识 Editor 主题资源路径。
- 反射结构变动走正常 codegen；不手工修改生成代码。

## Baseline

2026-11-17 只读复核，不包含构建或运行测量。开始实施时必须重新核对。

| 源码入口 | 已确认现状 | 对实现的约束 |
| --- | --- | --- |
| EditorMain | 无工程参数报错；位置参数及选项解析依赖工程位于第二项 | 先归一化启动意图，保留旧参数/Batch 契约 |
| Application::Initialize | 先打开工程、配置 ResourceMgr，再创建窗口/Runtime | 拆基础阶段，不是删除一次空路径判断 |
| EngineRuntime::Initialize | jobs、物理、图形、资源、脚本、音频、UI、SceneMgr 集中创建 | 各阶段需完成标记及失败清理 |
| EngineRuntime.h | ResourceSystem = ResourceMgr | 复用同一资源 owner |
| ResourceMgr::Initialize | 通过 FileManager::SetCurPath 设置内部相对路径基准；默认按 ProjectManager 状态设置 DDC 并挂载 project 域，然后加载数据库 | 内置资源与项目挂载要显式拆开；FileManager 路径不等于进程 CWD |
| UIManager/UIRenderer | Application 图层/帧号、默认材质、Shader、字体与 GPU slot 依赖 | 核实 UI 启动资源闭包和帧调度 |
| Application 帧循环 | UpdateScenes/RenderFrame/PresentFrame 有 SceneMgr/RenderPipeline 假设 | 为 UI-only 建立明确执行路径 |
| Application/EditorApp::Finalize | 全量关闭服务并可能保存 Engine/Editor 配置 | 分离工程回滚与最终退出；无工程不保存工作区 |
| ProjectManager | OpenProject 创建目录；CreateProject 更改当前工程且无启动 Scene | 预检与创建不能直接当“当前工程已打开” |
| ProjTemplate/empty | 描述文件引用的 Main.almap 不存在 | 首先补齐真正可打开的模板 |
| 工作树 | 已有 GameUI/UI/Runtime 等无关 dirty changes | 实施前记录基线，逐文件合并，禁止覆盖 |

## Target Outcome

1. 无参启动出现真实原生项目窗口，关闭后正常退出且不触碰任何项目。
2. 既有工程可从最近列表或文件对话框进入工作区；错误工程显示原因并允许重新选择。
3. Empty 创建产生独立工程身份和可加载的启动场景，可从启动器和带路径入口打开。
4. 同进程加载失败后，可成功打开另一个工程；无重复设备、服务、订阅或旧场景/资源串用。
5. 所有必需回归及双主题原生输入/视觉验收有证据，证据不足的项目明确标记未通过。

## Relevant Files

| 范围 | 入口/拟新增位置 |
| --- | --- |
| Application/Runtime | `Engine/{Inc,Src}/Framework/Common/{Application,EngineRuntime}.*` |
| 资源 | `ResourceMgr.*`、Assets/AssetRegistry、DerivedDataCache、ShaderArtifactCache、Font/TextRenderer |
| 工程 | `Engine/{Inc,Src}/Project/`、ProjectDescriptor/Settings、JsonArchive |
| UI/渲染 | `Engine/{Inc,Src}/UI/{UIFramework,UILayer,UIRenderer,Widget}.*`、GraphicsContext、FrameResourceManager、RenderPipeline |
| Editor | `Editor/{Inc,Src}/EditorApp.*`、`Editor/Src/EditorMain.cpp`、Widgets/EditorTheme、EditorLayer、EditorStyle |
| 新增业务 | `Editor/{Inc,Src}/Launcher/`；通用工程文件逻辑按职责放 Project 模块 |
| 模板 | `Engine/Res/ProjTemplate/`、正式 Scene 资产及必要元数据 |
| 测试/构建 | `Test/CMakeLists.txt`、`Editor/CMakeLists.txt`、新增任务专用 smoke/runner |
| 架构 | `Doc/architecture/{runtime-lifecycle,asset-system,editor-runtime-boundary,ui-layout}.md` |

这些是定位入口，不要求为每个表项创建新类或改动文件。

## Milestone Overview

| Milestone | 交付与独立门槛 | 文件 |
| --- | --- | --- |
| M1 | 基础/工程服务分层，内置资源可无工程加载与退出，现有入口兼容 | [m1-runtime-resources.md](m1-runtime-resources.md) |
| M2 | 无工程 GPU UI 窗口、真实输入、稳定帧调度与退出 | [m2-ui-shell.md](m2-ui-shell.md) |
| M3 | 启动意图、最近工程、文件选择、只读预检与请求 | [m3-project-browser.md](m3-project-browser.md) |
| M4 | 模板清单、Empty 内容、创建事务与可启动工程 | [m4-template-creation.md](m4-template-creation.md) |
| M5 | 同进程进入工作区、分阶段回滚、失败后成功重试 | [m5-editor-handoff.md](m5-editor-handoff.md) |
| M6 | 双主题、回归矩阵、证据收口、架构同步与归档 | [m6-validation.md](m6-validation.md) |

每个 Milestone 的 Acceptance Criteria 全部满足后才进入下一阶段。
M1 可用专用最小宿主验证，不等待项目浏览 UI；M3 请求正确不等于已完成实际打开，M4 用已有带路径入口独立验证新工程。

## Global Rules

- 用户当前消息提供的新版自定义指令优先于磁盘上尚未同步的旧指令。代码命名和 160 列规则照当前指令执行。
- 保留 dirty checkout；先记录本任务触及文件的 diff/哈希，不 reset/checkout 覆盖无关修改。
- 当前任务已获用户授权实施；只执行 progress 指定的当前里程碑。
- 默认构建只用 `cmake --build --preset build-debug`，先最小验证再构建；不调用 build-develop。
- 所有测试工程、日志、缓存、截图和报告使用 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/<run-id>/`。
- 产品正常用户级数据与隔离测试数据分开；测试不得修改真实最近列表或配置。
- UI 实施先读 UI 设计/布局文档；图像验证使用仓库 render-frame-validation skill，并按主题指南做真实输入。
- 不生成图片。截图是运行证据，不是生图；模板无预览时使用现有图标与真实说明。
- 源码、Debug 构建、自动化、capture transport、图像分析、视觉/原生输入分别记状态。
- 完成每阶段：实现 → 当前阶段检查/构建 → 更新 progress → 检查 diff → 确认门槛后进入下一阶段。
- 架构文档只同步已实现事实；不提前把目标结构写为现有能力。

## Known Follow-ups

- 完整 Editor 内切换工程、项目锁/多实例冲突、多引擎版本选择、工程文件关联。
- 更多模板、预览缩略图、脚本/代码模板升级和在线下载。
- 全局 DPI/per-monitor 改造、通用独立工具 SDK、启动性能专项。
- 当前启动器必须对既有能力范围内的 DPI/输入正确；上列 follow-up 不能用于豁免本次已承诺功能。

## Resume Protocol

1. 读当前 AGENTS/用户自定义指令、本 README、[progress.md](progress.md) 和 progress 指定的唯一当前 milestone 文件。
2. 仅按该阶段入口读对应 architecture/source；不得默认加载其他 milestone 或整个 Doc。
3. 核对 git status/diff、相关源码、产物及最后一次验证结果；源码与计划冲突时先更新发现和方案。
4. 根据 Next Step 恢复；保留失败证据，确认没有遗留测试进程/任务。
5. 阶段未通过不跳到下一阶段；完成后更新当前阶段、门槛状态和下一步。
6. 全部门槛完成才归档整个目录，更新索引/链接；不以本次文档完成代表产品功能完成。

