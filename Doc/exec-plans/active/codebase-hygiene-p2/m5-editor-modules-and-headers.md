# M5 — Editor responsibility splits and header hygiene

## Purpose / Scope
按当前源码关闭审计 P2-3 中可证明的 Editor 单体和头依赖问题：EditorApp Launcher/workspace、EditorLayer 活跃 ImGui debug panels、DockManager 职责拆分；UITheme 死表/API；ResourceMgr.h 重型包含。

## Non-goals
不改 UI 几何、主题颜色、业务菜单、Dock/Launcher 行为、资产 wire schema、线程/owner 生命周期；不删除已确认保留的调试面板。
不以文件变小为由新建全局 owner、通用框架或迁移活跃反射字段；CommandBuffer Pimpl 和 UIStyles 活跃 override 结构只按源码评估，不机械删改。
不提交或推送，不覆盖其他任务 dirty，不改第三方或手写 generated code。

## Architecture Constraints
遵循 editor-runtime-boundary、ui-design-system、ui-layout、asset-system、reflection-codegen；Engine 不依赖 Editor。
应用仍拥有初始化/项目交接/rollback/shutdown；原线程 join、delegate unsubscribe、浮窗/Popup 销毁顺序和布局序列化保持。
Light/Dark 共用几何与交互；主题修改需检查缺字段/旧自定义 JSON 的反射加载兼容。集中改动，Debug 构建与运行串行。

## Baseline / Target Outcome
2026-12-03，master / 0ea5818b dirty，M4 已通过；已有大量其他变更保留。M4 最后 Editor/Engine binaries 用作实现前基线。
目标：按真实职责划分翻译单元，降低核心文件耦合；删除只有源码证据支持的 UITheme 死入口；头文件直接表达依赖。
以源码/函数对照、正常 codegen、Debug、Launcher/Dock/主题原生回归和必要图像比较独立验收，不声明性能收益。

## Relevant Files
Editor/{Inc,Src}/EditorApp；Editor/{Inc,Src}/{Widgets/EditorLayer,Dock/DockManager}；新增 Editor 私有职责文件；
Engine/{Inc,Src}/UI/Style/UITheme；Engine/Inc/Framework/Common/ResourceMgr.h 及直接使用方；相关 Test/CMakeLists 和现有 Launcher/UI/Dock runners。

## Milestones / Current Milestone
当前仅 M5；以下工作流并行实现，合并后共同验证，通过前不宣布整个 P2 任务完成。
1. 核对职责、owner/serialization/调用图，保存既有二进制与原生 Dock/主题基线。
2. EditorApp、EditorLayer、DockManager 分职责拆分；UITheme 和 ResourceMgr include 收敛。
3. 最小静态/兼容检查，集中 build-debug，CPU 与原生验证、架构更新和最终差异审阅。

## Progress
- [x] 读取 README/progress、架构入口和当前源码，确认 M4 门槛。
- [x] 按不重叠文件分配 UITheme、ResourceMgr 头、Dock 和 Debug panels。
- [x] 保存实现前二进制与原始源码快照，完成职责对照；前置 Dock 初始化失败与原因单独保留。
- [x] EditorApp/EditorLayer/Dock/UITheme/ResourceMgr 实现及静态 owner/ODR 检查。
- [x] 静态/兼容检查、最终 Debug 与 12 项非交互 CPU/RHI 回归。
- [x] 长期架构、审计修正和进度/证据更新。
- [ ] Launcher/Dock/Common/双主题交互与视觉：用户明确自行完成，待反馈。

## Decision Log
- 审计行数/死 API 数量是历史候选，须重新验证；不为满足旧数量删除活跃序列化或 SDK 行为。
- 不同分支不同时改 EditorApp/EditorLayer/Dock/UITheme；头依赖修复跨到其他 owner 文件时由该 owner 合入。
- 优先用同一 owner 的职责翻译单元拆分保持生命周期；只有存在清晰独立 ownership 时才引入新的 Controller。

## Surprises & Discoveries
- UITheme 旧审计的三张死表与源码不符：实际只有两个 Find 无 repo caller；序列化 maps 仍为旧/自定义 JSON 边界，保留。只删除十个零调用 setter，保留两个活跃 setter。
- 原 M4 二进制 NativeDock 基线在项目 runtime 初始化抛异常，继而异常退出中的 Material/AssetRegistry 析构访问冲突；尚未执行 Dock 操作，全部被测文件恢复成功。
- CDB 原始异常栈定位 Texture3D::Create → VolumetricFog::CreateLightTexture：M4 authoring adapter 丢失了旧显式 3D 工厂隐式选择 dimension 的行为。
  恢复 Render 和直接 DX12 authoring 构造边界语义，canonical 请求仍验证显式 3D；TEXTURE-CPU 补未标 dimension 的工厂创建/上传回归。
  直接 DX12 构造函数不是 DLL 导出，不为测试扩大 ABI；该入口由源码/初始化次序审阅覆盖。
  不改 VolumetricFog 业务。旧 Editor.exe/依赖已保存 baseline-editor-bin；统一构建后以同一修复 Engine 对照旧/新 Editor，原始失败保留 baseline-native-dock-01、baseline-debug/02。
- CommandBuffer::Impl 当前封装录制命令、临时 RT lease、Debug mutation guard 和捕获/同步实现，删除 Pimpl 没有本阶段必要收益，保留其边界。
- Dock 拆分首次私有头含九个类外方法定义；收尾审阅后移至 DockNode.cpp，逐函数体哈希保持，命名 inline helper 统一类型/符号身份，避免 ODR 问题。
- 新建 Launcher driver 首轮错误等待日志并假定捕获自动退出，Dark/Light runner 超时但两份 PNG 已实际完成；修正为等待 capture manifest 并主动关闭，Dark-02 runner PASS/exit0。

## Validation
所有产物 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m5/，独立运行目录并保留失败和恢复证据。
只用 cmake --build --preset build-debug；先集中实现，再编译 Engine/Editor/Harness/Player 及实际受影响 smoke targets。
CPU：Launcher browser/template、Widget/theme serialization（缺字段与旧字段）、直接头依赖/SDK 使用检查；按实际改动选择已有测试。
Native：Launcher Escape/close 与项目创建/交接/取消必要路径；现有 NativeDockAcceptance 覆盖 split/drag/float/close/layout；Light/Dark 控件和主题往返。
2026-12-03 用户明确自行完成 Launcher 关闭/Esc/项目交接、Dock 拖拽与布局保存、Common 调试窗开关和 Light/Dark 主题往返。
本轮停止上述自动桌面输入、图像对照和主题往返流程；保留已有基线失败/原始捕获与未执行驱动，不将其计为最终通过。
交付状态以实现、Debug 和非交互回归为准；该组 UI 项单独标为待用户验证，通过前不归档整个计划。
按 render-frame-validation 和 editor-theme-visual-validation 区分 transport、数值/区域图像检查与实际原生输入；不把 PNG 生成等同视觉通过。
最终源码：EditorApp 530 行，Launcher UI 1025 行，handoff/stages 1099 行；28 个搬迁方法定义唯一，方法体 token SHA-256 匹配。
EditorLayer 1410 行，ImGui 绘制移入 1636 行静态 facade，原 static 存储期与 Profile 创建/销毁调用点保留；重建旧源仅作审阅快照，不作为独立原始字节基线证明。
DockManager 核心 269 行，职责分到 workspace/layout/interaction/windows 和私有 DockNode；79 个类外函数体与原始快照逐项一致。
build-01 Engine 编译暴露 AssetHandlers 缺 DerivedDataCache、Shader 缺 FileManager 的原隐式依赖；已在使用方加直接 include，保留失败日志。
build-02 Engine 通过，Editor 的新 Launcher TU 暴露分块 append 导致的代码顺序/namespace 截断，以及缺 Input.h。此前只查方法体 token 的检查不足以证明文件结构。
主代理从单一完整 split.patch 的 Add File 内容整文件重建，仅复用已精简 include；补 Input.h，并检查全部方法 namespace depth=2、括号平衡、唯一性与29个旧方法/析构体，均通过。
坏版本、完整重建源与检查报告保留于 launcher-split/{*.broken-build-02.cpp,*.complete.cpp,full-file-reconstruction.json}。
build-03/04 收敛迁移后的局部依赖：Launcher 子控件开关 helper、filesystem alias、ImGui facade 原 Render/SceneMgr namespace 上下文。
原纹理缓存候选判断同时被 Layer 和 Reflector 使用，改为 Source 私有 EditorWidgetCache.h 的同一 inline predicate，保留规则；没有让原生 UI 依赖 debug 绘制模块。
build-05 编译通过后在 Launcher 两份同名 helper 上遇到 LNK2005，限定为 TU 内 static 后 build-06 的 Editor 已编译链接成功。
最终审阅将六个原匿名 helper 恢复为 TU 内 static，删除 Launcher 中无业务调用的 helper 副本，保留原外链 ResolveStartupScenePath。
build-06 的 Editor/Harness/Player/AiluBuild 和相关 smoke targets 全通过；build-07 复编最终 helper 修正后的 Editor/Harness 通过，exit 均为 0。
validation-01 的 12 项全部 PASS：LauncherProjectBrowser/Template、WidgetAssetValidation/Authoring、RhiTextureCreationLifetime、VolumetricFog、InspectorMultiEdit、
TEXTURE-CPU/TEXTURE-INTEGRATION/RG-CONTRACT、MemoryTelemetry/MemoryAccountingIntegration。
TEXTURE-CPU 652 checks，constructor accounting 8 checks，内存 119+38 checks；三项 RHI 调试 errors=0，complete_message_evidence=true、info_queue_poll，未启用 GBV。
独立 NativeSdkConsumer Main.cpp 的 /Zs 语法检查通过；公共 RHI 头边界 roots=17/headers=19/native seams=30/errors=0。
最终源哈希、实际二进制身份、相关 git diff --check 和运行记录汇总为 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m5/acceptance.json。
各轮失败日志保留，不将静态哈希或已有截图替代最终实际交互验证；本次没有声明性能收益或完整 Editor 泄漏验收。

## Blockers
当前无实现/自动验证阻塞；待用户完成约定的交互验收。保留原 .git/index.lock 与其他任务变更。

## Known Follow-ups
活跃 UIStyles 反射/override 生成体积和 CommandBuffer Pimpl 不因旧审计建议而自动变更；最终记录源码评估结论及确实剩余范围。
主题现有 Widget smoke 不覆盖 UITheme；EditorThemeAcceptance 覆盖 shipped JSON 的完整往返和热重载，但不覆盖自定义 sentinel 遍历全部 maps 或旧 JSON 缺 maps 的默认。
本阶段没有修改 maps/反射字段/schema/PostDeserialize，保留全部兼容边界；不宣称缺字段和全 map 自定义资产矩阵已经运行通过。
原 M4 初始化异常曾触发 Material/AssetRegistry 析构二次访问冲突；本阶段修复触发该异常的 Texture3D 兼容问题，未另外修改通用异常展开/清理路径。

### User Validation Checklist
- Launcher：关闭/Esc 正常退出，项目交接后可进入工作区，退出无遗留 worker；需要时覆盖复制中关闭/取消。
- Dock：拖拽重排、拆分/浮窗/关闭和布局保存，重启后恢复。
- Common：Toolbar Menu → Window → Common Debug 可开关，保留调试内容与 Profile 生命周期。
- Light/Dark：主题往返后控件几何/交互保持，旧/自定义主题保存重载内容保留。
以上四组由用户执行并反馈，不计为本轮自动验证 PASS。

## Outcomes
ReadyForUserValidation：代码实现与自动验证完成，仍在 master，未提交或推送。四组交互/双主题项由用户自测，阶段未整体验收，计划暂不归档。

## Resume Protocol
只读 README、progress、本文件；核对当前源码/二进制和 acceptance.json。接收用户四组自测结果，必要时修复并复验；通过后更新阶段状态和归档，保留历史失败证据。
