### M1 — Undo 头文件隔离

**问题：** Undo.h 的多个非模板函数内联访问资产会话、反射遍历和 Scene，导致 30 个解析 TU 被动承担复杂依赖。

**实现步骤**

1. 核对 Undo.h 全部类型和成员、直接消费者、继承类与构造调用，建立 include → 用途列表。保留 ICommand、AssetEditCommand、AssetSnapshotCommand、TransformCommand、SceneQueuedCommand、CommandManager 等现有公开类型及函数签名。
2. 新增 Undo.cpp：
   - AssetEditCommand 的 Execute/Undo/PublishWorking 外移，保留首次执行、重做、恢复 revision 及失败返回的原顺序。
   - CaptureAssetObject / ApplyAssetObjectSnapshot 外移，严格保留从实际类型沿 BaseType 遍历且在 Object::StaticType 停止的逻辑；不得直接用只枚举当前类型的 SerializeReflectedProperties 替代整段行为。
   - TransformCommand 两个构造函数、Execute/Undo 外移，保留本地变换及 ResetRenderInterpolation 条件。
   - SceneQueuedCommand 构造、析构、Execute/Undo/ToString 外移。Scope<ISceneCommand> 的所有构造和销毁操作置于完整类型可见处；检查析构隐式声明与 noexcept 语义，不增加公开所有权 API。
   - CommandManager 的 ExecuteCommand、Undo、Redo 等普通逻辑外移；保留 BeforeHistoryChange 触发时机、栈/视图更新顺序。可保留纯访问器和轻量默认实现。
3. 消除上述重头直接 include；按需添加真实轻量头（SmartPtr、String、Vector/List、Delegate、Transform、stack、vector 等），在正确命名空间前置声明 AssetEditSession、ECS::TransformComponent、SceneManagement::Scene/ISceneCommand。Transform 被 vector 按值储存，不强行去掉 Transform.h。
4. 核对宏 DECLARE_COMMAND、inline static String、g_pCommandMgr 唯一定义；不复制 EditorApp.cpp 中的全局定义。
5. 逐个检查 Undo.h 消费者及其派生类，添加使用者自身必要 include，尤其编辑器各资产编辑器、Inspector、Automation、TransformGizmo。将新 CPP 纳入 Editor 现有真实 source 收集规则；如果明确使用 glob，确认新路径会被收录且无需另增工程；不改第三方 target。

**静态 Acceptance Criteria**

- [x] 重型头只出现在 Undo.cpp 或真实使用者，Undo.h 的直接依赖收窄；提供前后 include 列表。
- [x] 非模板方法声明/定义唯一、签名一致，无重复全局定义或遗漏源文件。
- [x] 所有不完整类型、unique_ptr 构造/析构点、直接消费者及必要 include 已逐项核查。
- [x] Undo/Redo、revision、快照范围、日志、delegate 顺序与基线一致。
- [x] git diff --check 通过；无未经授权的行为变化；标记编译和运行验收待办。


## 实施与静态验收 — 2026-12-15

状态：Static passed；构建/链接/运行 Pending。16 个定义迁入新 Undo.cpp，迁移时函数体逐一去空白比对相同；两个构造 initializer 保留原表达式。

| 原 Undo.h include | 当前归属 |
| --- | --- |
| Log.h、Assets/AssetEditor.h、AssetSystem.h、JsonArchive.h、Type.h | Undo.cpp 与真实消费者 |
| CoreComponents.h、Scene.h、SceneCommand.h | Undo.cpp 与真实消费者 |
| Transform.h、Delegate.h、stack | 头中保留，按值/声明需要 |

新增直接头：SmartPtr、Types、String、List、Vector、memory、utility、vector。AssetEditSession、TransformComponent、Scene/ISceneCommand 在正确 namespace 前声明。
SceneQueued 的构造、析构与默认 move 构造/赋值在完整 ISceneCommand 可见处定义，保持原可移动性/noexcept；不增加 release/reset 等所有权 API。
AssetEditCommand 只在 CPP 访问 session/revision。快照仍逐级 BaseType 遍历到 Object 前停止。Transform 的条件 ResetRenderInterpolation、日志和 CommandManager delegate/栈/视图顺序保持。

消费者审计：PhysicsComponentCommand/MultiComponentEditor 补 Scene.h；后者补 Guid.h；WorldOutline 补 SceneCommand.h；独立复查发现并补 TransformPropertyCommand.cpp 的 Scene.h。真实反射 API 消费者补 Type.h（见 M2 清单）。DECLARE_COMMAND 与 s_name 不变，Editor 源树 g_pCommandMgr 唯一定义仍在 EditorApp.cpp，新 CPP 不定义该全局。

Editor/EditorTestHarness 通过 CONFIGURE_DEPENDS 的 Src glob 收录。Test/CMakeLists.txt 只改五处 source 根，覆盖19个独立目标：InspectorMultiEditSmoke；VfxAuthoringSmoke及其12个复用目标；Physics3DAuthoringAutomationSmoke及其2个复用目标；SceneStreamingAutomationSmoke；EditorStreamingUiSmoke。各集合在读取 SOURCES 前加入 Undo.cpp；未更改构建策略。

scoped git diff --check 通过。未执行编译，文本审计不能证明完整类型、符号导出或链接已经通过。

## 追加授权后的构建验收 — 2026-12-15

用户追加授权编译，执行 cmake --build --preset build-debug，exit 0。正常codegen及Engine/Editor编译链接通过，本项涉及的主目标源码/生成源已收录。
未执行EXCLUDE_FROM_ALL独立目标或运行测试；行为与性能验收仍Pending。日志与警告摘要见progress.md的“后续构建验收”。此节更新前述静态阶段的编译/生成Pending状态。
