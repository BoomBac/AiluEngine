# M4 · 正常资产依赖收集与动态内容补充（P1）

**前置** M3 通过。**目标** Widget、Input 等资源通过持久化引用从场景递归进入 Cook 闭包，依赖跟随使用者而非每个 profile 重复维护。additionalAssets 保留为动态内容的补充根。本文件保留原名兼容链接，已替代“所有动态页面均添加 profile 根”的方案。

## 依赖所有权与表示

- 固定场景 HUD 优先使用既有 Scene._game_ui_asset_guid，运行脚本读取 scene HUD，避免再创建同一份 HUD。
- 脚本实例配置的资源可用既有脚本组件资产属性 GUID；脚本普遍使用的菜单/Input 等由 ScriptAsset 显式声明持久运行时依赖。复用 Header.Dependencies 进入正常收集，不另建 Widget 专用数据库或 profile 页面清单。
- 任意拼接路径、外部配置选择、尚不可静态闭合的内容可由 additionalAssets/已有内容集合补充；不自动把所有 Widget 或全项目资源打入包。
- 原 ui.create_widget(path)、input:load_action_asset(path) 运行 API 保持可用。声明表达打包关系，不强制资源预加载，不改变 GameUIService 的实例 lifetime。

## 实施步骤

1. **确认与复用正常边**：核对 Scene HUD、脚本组件资产属性、Header.Dependencies、Widget→纹理现有收集。Neon 最小样例使用 Scene HUD 和 Scene→ScriptAsset→四个页面/Input→下游纹理的普通引用；样例这些资源的 additionalAssets 为空。场景不同/脚本实例不同的资源配置按其 owner 保存，未引用资源不被收入包。
2. **公开声明与持久化**：给 ScriptAsset 资源依赖提供 GUI/自动化查询、增删、类型/存在性校验与保存，先复用已有 asset reference 编辑能力。Header.Dependencies 是持久依赖表示，若需要 runtime 编辑状态则作为其投影，不另建需人工同步的第二份列表。检查 ScriptAsset、AssetDocument、handler、AssetRegistry 的 load/save/reload/发布；保存重建 Header 时保留/重建合法依赖，覆盖重开、脚本源编辑和再次保存，不允许声明悄悄消失。反射/schema 变化明确旧文档缺字段语义并走正常 codegen。
3. **脚本声明状态与诊断**：移除“发现任意 ScriptAsset 即报 DYNAMIC_REF_NOT_DECLARED”的条件。采用可持久化的最小声明状态区分资源引用已显式闭合、允许动态加载、旧数据未知；明确状态的 owner、序列化与公开编辑入口。无资源脚本可声明空的闭合集，有合法依赖的脚本可声明完整集，二者不因类型而报警；这属于作者契约，不宣称工具分析了全部 Lua。旧文档缺状态按 unknown 处理，不自动冒充已闭合。真正动态/未知状态遵循 warn/strict；strict/Release 要求明确闭合声明或可核验的动态内容范围，不能仅因 additionalAssets 非空就放行所有脚本。报告给出声明状态和修复入口；运行时遗漏仍由独立 smoke/E2E 发现。
4. **保留补充根与兼容**：复用 BuildWindow 已有 Widget 根的选择/去重/写回/移除及 BuildProfiles.json，按需补足 Input 等类型。GUI/自动化使用同一 profile 逻辑，保留其他 profile/未知字段和失败回滚。区分未登记资产、缺正常依赖边、动态范围未声明、下游损坏；collect 输出 profile、owner/字段、URI/GUID 和依赖链，能解释每个资产为何进入包。
5. **例子与隔离加载**：从 M3 项目走公开操作，验证两个 profile 自动取得相同普通依赖；移除唯一依赖时资产退出闭包，另有引用时保留。独立动态样例才添加补充根。Cook 后移除源 Assets 的可访问条件，复用 GameUI/资产加载 smoke 验证包内 Widget 和 Input，无手改数据库/配置。实际窗口启动及首帧仍由 M5 独立签收。

## Acceptance Criteria

| 验证 | 通过条件 |
|---|---|
| 正常闭包 | additionalAssets 为空时，场景 HUD、脚本组件引用、ScriptAsset 依赖和 Widget 纹理均递归收入包，五个页面/Input 完整；两个 profile 无须逐项重复声明。无引用资产被排除。 |
| 持久化 | GUI/自动化看到同一依赖集，重复添加幂等；保存→重载→重开→源脚本修改→再次保存均不丢边，GUID 不变，冲突/失败不破坏原声明。旧 ScriptAsset 和 UI/Input 文档可读。 |
| 边的移除与错误 | 移除唯一引用使资源退出；有另一正常引用时保留。未登记 GUID、丢失必需依赖、下游纹理缺失均有 owner/字段链诊断，经公开入口修复后成功。 |
| 脚本策略 | 闭合的空资源脚本及已声明完整资源脚本在 warn/strict 下均不触发无条件错误；旧 unknown/真正动态样例按策略告警或拒绝。只有非空 additionalAssets 不能冒充逐脚本闭合；不以扫描任意 Lua 作为保证。 |
| 动态补充 | 独立动态样例经公开入口声明可核验范围/补充根，增删重开与 profile 隔离有效；正常静态样例不依赖补充根。既有 additionalAssets 和 dynamicReferencePolicy 用法有明确兼容/迁移结果。 |
| Cook 与回归 | Collect/Cook/Stage/静态 Verify 通过，去源条件下原生隔离加载 smoke 可打开 Widget/Input；保存依赖图差异、包清单、加载记录及定向 BuildAssetGraph/GameUI smoke、build-debug 结果。 |

**交接** progress 记录最终依赖/声明 schema、旧文档和策略语义、操作入口、空 additionalAssets 正例及动态补充反例。M5 用相同路线完成正式 Player 验收。
