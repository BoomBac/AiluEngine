# M3 · 建立可发现、可持久化的 Widget 创作与登记入口（P1）

**前置** M2 通过。**目标** 用户和 AI 能创建、保存、定位和复用项目 Widget，重开仍使用同一 GUID；全程无需编辑 Library/AssetDatabase.json。登记与是否被场景/脚本引用分开，创建 Widget 不自动加入 additionalAssets。

## 实施步骤

1. 追踪 AssetTypeRegistry、Asset Browser 的 CreateWidgetAsset → ResourceMgr::CreateAsset/SaveAllUnsavedAssets，再检查 AutomationContentService、已有 Widget 编辑器和 schema 帮助。先验证可用操作；GUI 与缺失自动化能力共用项目域创建保存通路，返回 URI、类型、稳定 GUID 和定位诊断。
2. 用 HUD、主菜单、暂停、升级、结算五个界面覆盖新建、保存、同目录重名、已有合法资产登记/导入。沿用 WidgetAsset 文档与控件树，冲突不能覆盖他人资产或悄悄生成第二个 GUID。样例不再把手工写库作为标准路径。
3. 保存/导入前校验可识别控件树和 child slot 契约，复用元数据/布局实现。以 Button 文本子节点使用错误 slot 为最小反例，返回项目路径、控件位置和实际/预期类型，避免延迟到 Play 断言。
4. 资产 owner 正常发布和持久化，失败重试后文件/目录/数据库一致。资源引用编辑与闭包在 M4 验收；本阶段只为其提供稳定已登记资产。涉及 Editor 控件遵循总览 UI 契约。

## Acceptance Criteria

- 空项目分别经可发现 Editor 与公开自动化入口新建/保存；五个 Widget 重开后按 URI/GUID 均可解析，文本修改不改身份；旧 Widget 可读取再次保存。
- 正常 Play 可实例化，重复请求及名称/GUID 冲突有确定结果，原引用有效，失败不留半注册项；仅创建不会产生 profile additionalAssets 副作用。
- 错误 slot 在创作侧得到定位诊断，Editor 保持可用，改正后同一工作流成功；操作记录与 diff 证明没有脚本直写资产库。
- 保存 GUI/自动化记录、重开前后 GUID 对照、正负例、定向 smoke 和 build-debug 结果。正常依赖使资产进入包由 M4 单独签收。

**交接** M4 使用这五个已登记资产，通过场景和脚本依赖表达资源使用关系。

## 实施结果 · 2026-11-28

状态 **Accepted**。来源为 M2 提交 `7e066f6b` 加本次 M3 dirty 实现；继续使用隔离 worktree / Debug x64 / VS 18 / MSVC 19.52 / SDK 10.0.26100。
总证据：[acceptance-summary](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/acceptance-summary.json)。

- `Editor/Assets/WidgetAuthoring` 是 GUI 与公开 `asset.create kind=widget` 的共享服务；结果返回 URI、类型、稳定 GUID、created/reused/registered。
- GUI 的 Create 子菜单保留 New Widget Asset，增加 Register Existing Widget；共用现有 TextInput、主题、日志和内容刷新，不新增资产数据库。
- 新建候选沿现有 `ResourceMgr::SaveAsset` / Widget handler 保存，再以 `SaveAssetDB(project, pending)` 持久化索引，成功后才 `RegisterAsset` / 发布资源。
  不使用先注册再回滚的 `CreateAsset` 待保存裸指针队列；文件/数据库打开失败时不留下半登记资产。数据库中途写失败不声明为跨文件原子事务。
- 默认重复请求或相同 body 请求复用 GUID；不同内容/类型/同路径不同身份拒绝覆盖。已有合法文档在原 URI 显式登记，保留 header GUID，跨路径 GUID 冲突拒绝。
- `WidgetAssetValidation` 在反序列化前及 handler 写盘前检查现有文档格式，诊断含 asset/control path、actual/expected type、code/message。
  child slot 来自 `UIElement::ChildSlotType()` 的真实 parent factory，不硬编码平行布局 schema；旧缺失元素 GUID 保持构造默认，保存后持久化。
- Win32 设备名、非法字符及路径别名拒绝；Widget 创建/登记不修改 profile additionalAssets，正常资源引用闭包仍由 M4 独立处理。
- 真实图像审查发现 Light 模态表单暗底导致低对比，已将模态表面及 Light/Dark Popup Button/Input/Border 使用既有主题实色；各状态颜色与几何保持，窗口后遮罩和 ListView 菜单模糊保留。

## Validation evidence

| 层级 | 实际结果与证据 |
|---|---|
| Debug 构建 | Editor、WidgetAssetValidationSmoke、WidgetAuthoringSmoke、PackageVerificationSmoke 编译链接 PASS；[最终整体构建](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/build-07.log)，最终测试宿主修改另见 build-test-host-final.log。 |
| 控件树/handler | 41/41 PASS：Button Text 错 CanvasSlot 在 Deserialize 前定位拒绝且不 assert；保存失败旧字节保持、修复重试、未知/非 UI 类型、slot、GUID、children、design size、旧缺省和实例隔离。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/widget-validation-final/report.json)。 |
| 创作/登记持久化 | 76/76 PASS：通过 Empty 模板和公开资源 API 初始化索引；五个树创建/保存、重复/冲突、文本修改身份不变、已有文档保留 GUID、文件/数据库打开失败恢复、shutdown/reinit 后 URI/GUID 同 owner、profile 原字节不变。所有 Widget 索引条目来自共享服务，无脚本直写项目数据库。[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/widget-authoring-public-index/report.json)。 |
| 公开自动化 | 真实 Editor registry 可发现 widget/body/register_existing；五个 Widget 创建、重复、登记复用、URI/GUID inspect、内容冲突、错误 slot 定位/无残留/修复成功。[result](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/editor-ready/result.json)、同目录 rpc.json 保存完整请求/结果。 |
| GUI 原生输入与图像 | 1600×1000；Light/Dark 均通过前台/命中 PID 检查及 SendInput，滚动到可见菜单、新建、Ctrl+A/文字输入、OK 后登记成功。六张唯一目录截图完成并审查，新建对话框文字可读；[Light](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/editor-ready/gui-light-create-dialog/session_2/window_0000.png)、[Dark](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/editor-ready/gui-dark-create-dialog/session_5/window_0000.png)。初轮未记录 DPI；仅签收本次 Widget 工作流/可读性，不认证整套 B1、多 DPI 或未捕获的 pressed/disabled/键盘导航状态。 |
| 实际 Play 实例化 | 公开 script/recipe 创建测试使用者，经真实 Editor Play/GameUIService/Lua 创建五个 Widget，3 个固定步后五个创建事件及 scene_error_count=0，6/6 PASS；见上述 result 的 play_instantiation。Play 已停止，未保存临时场景更改。不是 Player、首帧或普通输入游戏 E2E 认证。 |
| 实际重开 | Editor 正常 exit 0 后重开，五个自动化与两个原生 Widget 的 URI/GUID/类型逐项一致，第二次也正常 exit 0。[重开 result](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/editor-reopen/result.json)、[进程结果](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/editor-runtime-reopen/runner-result.json)。 |
| 回归与恢复 | M2 静态验证 76/76 PASS，[report](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m3/run-20261128-01/package-verification-final/report.json)。模板 Main 场景 SHA 不变；原主题/鼠标/窗口、私有 bin EditorConfig、源码 main_widget 布局均已恢复，无遗留 Editor/Player；`git diff --check`、Python AST、主题 JSON 定向结构检查和隔离 Check PASS。 |

早期失败记录保留：文档 Serialize API 用错、测试宿主缺 TimeMgr / Enum 初始化，以及原生 driver 误点被裁切菜单和过快 Ctrl+A，均修正后重跑；未放宽验收条件。
首次完整交互断言通过仍因 Light 图片不可读而未签收，实色表面修复后再验收。早期隐藏窗口清理曾终止本任务 PID，最终两次真实 Editor 均正常退出。
M3 无阻塞；长定位文字可能受既有弹窗单行标题裁切，完整诊断仍在 RPC / Console。磁盘满/关闭失败与跨文件原子性沿用全局 follow-up。
M4 尚未开始；本分支不合并、不推送。
