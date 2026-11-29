# M4 · 从脚本变量声明收集普通资产依赖

## Purpose / Scope / Non-goals

脚本声明、现有 Inspector 和 Cook 使用同一资源引用来源。固定默认资源自动进入普通闭包，实例覆盖跟随 Scene/Prefab；additionalAssets 仅补充。
包含 Widget/Input typed 引用、源默认解析、保存/重载/发布、实例 override 兼容、源新鲜度、动态诊断、去源加载和双主题原生 Inspector 验收。
不新增独立资源窗口、手工依赖/动态范围清单、全项目打包、通用 Lua AST/执行求值、全语言数据流证明或强制资源预加载。正式 Player 首帧和游戏 E2E 仍为 M5。

## Architecture Constraints

- ScriptAsset 的 Runtime 边由源声明派生，Header.Dependencies 仅为缓存投影；保留既有 Build 职责，不保留已删除的源 Runtime 使用。
- Scene HUD、Widget 纹理和 Scene/Prefab 实例覆盖分别属于其 owner。Engine 无 Editor 依赖；UI 使用现有 Inspector 与 ObjectAssetDropdown。
- 解析为纯 CPU/无副作用；Inspector 不执行 prototype。运行时按原生命周期执行 Lua，不改变 GameUIService lifetime。
- optional `_is_override` 缺字段默认 true，保护旧资产值；新默认缓存 false，实际编辑 true。保留现有 Scene/Asset format，正常 AHT codegen。
- 不合并/推送主分支。保留本地隔离 presets，构建只用 build-debug；产物位于 F:/AiluEngine/TestArtifacts。

## Baseline / Target Outcome

基线 `768662d4`（M3a 通用资产流程已提交）。旧 M4 候选虽完成定向验证，用户指出独立窗口/手工清单方向错误，未提交且不作为本阶段验收。
目标：脚本写出 typed 变量即可形成依赖，Inspector 直接选择实例资源，两 profile 不重复维护普通页面；源码删引用使包闭包同步变化。

```lua
local Controller = {}
-- @property
Controller.pause_menu = Widget("project://Widgets/Pause.alasset")
-- @property
Controller.actions = InputAction("project://Input/Actions.alasset")
function Controller:on_create()
    ui.create_widget(self.pause_menu)
    input:load_action_asset(self.actions)
end
return Controller
```

## Relevant Files

- Engine/Inc|Src/Framework/Script/ScriptDeclarations.*：共享词法/明确声明分析。
- ScriptAssetValue、ScriptUI/Input、ScriptSystem、ScriptComponentEditor、Scene/Component：typed 工厂/loader、静态 Inspector 同步、override。
- ScriptAsset / AssetHandlers / ResourceMgr：派生 Header、失败保持、加载/重载依赖发布。
- BuildAssetGraph / PackageVerification：最新源解析、URI/GUID/type/owner 检查与链诊断。
- BuildProfileStore / BuildWindow / AutomationBuildProfileService：补充根共用持久化。
- ScriptDeclarationSmoke、ScriptDependencySmoke、ScriptAssetReferenceSmoke、ScriptResourceGraphSmoke、ScriptResourceDeliverySmoke、ScriptDeclarationsEditorAcceptance.py。

## Milestones / Current Milestone

唯一当前阶段 M4，状态 Accepted（2026-11-28）。本阶段全部门槛通过，提交当前独立分支；M5 未开始，等待后续指令。

## Implementation

1. 共享 lexer 跳过 quoted/long strings 与注释中的伪声明，解码字面量并保留行号；解析支持的 typed 资源构造、属性默认值和已知 UI/Input loader。
2. Widget/InputAction 与原有 typed 工厂接受空引用或固定 URI/GUID；保留 opaque handle，不暴露 GUID/path；UI/Input loader 接受 typed 值，LuaLS 正常生成参数和重载。
3. Inspector 使用静态声明读取 safe scalar/vector/asset 默认值，复用原生资产 picker；不执行顶层代码。仅直接 module.field 暴露属性，嵌套声明仍收资源边。
4. 源默认自动形成 ScriptAsset Runtime 边；保存使用通用原子文档入口，失败不更新 cache/registry。Reload 发布最新源边；Build 与静态 Verify 从当前源重新提取，拒绝陈旧 Header 冒充真实边。
5. 属性默认缓存与 instance override 分离。未覆盖值跟随源默认；旧属性/用户覆盖保持。orphan 与默认缓存不额外贡献 Scene/Prefab 边。
6. closed 为支持范围内的分析结果。无法闭合的动态表达式、遮蔽、拼接等按 warn/strict 诊断，Release 强制 strict。非空额外根不改变判定；warn 可显式补充动态内容。
7. profile GUI/API 共用 BuildProfileStore：去重、单 profile 替换、保留其它 profile/未知字段、失败保留旧文件。没有脚本手工依赖编辑接口。
8. 工厂/保存/Collect/Verify 统一沿反射继承链匹配类型。公开源读写为无断言二进制 IO，复用通用原子 writer，空文本与 CRLF 字节保持。
9. 包提交的备份/候选/回滚目录 rename 仅对 Windows access/sharing/lock 错误最多等待一秒；持续锁保留失败与旧包，不改变静态 Verify 和发布成功的区别。

## Acceptance Criteria

| 验证 | 独立通过条件 |
|---|---|
| 声明解析 | 固定 URI/GUID、空 typed 属性、注释/转义/多行/伪声明、重复/冲突/遮蔽与动态表达式有确定结果；不执行 Lua。 |
| 持久化 | 通用创建→源派生 Header→源编辑→Reload/Save→重新初始化保持 GUID/正确边；缺失/错型/锁文件失败保留原文档、cache 与发布。Build 边升级/降级兼容。 |
| Inspector | Widget/Input 未加载资产可选；双主题原生选择/修改；带顶层 error 的合法 probe 仍显示属性，证明不执行 chunk；源变更更新默认但保留覆盖。 |
| owner/兼容 | 默认边属 ScriptAsset；true override 属 Scene/Prefab；false/orphan 不重复收集。旧缺 flag 当 true，旧 Script 文档无新增状态字段可读。 |
| 正常闭包 | 两 profile 空 additionalAssets 得到 Scene HUD、Script 默认四页/Input、实例覆盖与纹理；未引用资产排除。源删唯一引用退出、另一 override 保留。 |
| 诊断/动态 | 最新源未保存 Header 仍准确收集；missing/wrongtype/下游损坏含 owner/字段/源行号链。无资源脚本通过；真正动态 warn/strict 与额外根隔离有效。 |
| 交付 | Cook/Stage/静态 Verify，包内源/typed目标完整；源项目 Assets/Library/Config 隐藏后包内原生 Widget/Input/Script 加载；不混作 M5。 |
| 回归 | build-debug、LuaLS/ScriptRegression、通用资产/Widget、Graph、PackageBuilder、静态 Verify、GameUI 定向回归；源码/diff/隔离检查。 |

## Progress / Decision Log

- 旧独立窗口、helper、手工 asset.script_resources.get/set 与其 driver 已从候选源码移除。
- 实现、集中 Debug、CPU、双主题原生创作/IO、真实重开、六张截图审查和 GameUI 定向回归全部通过；独立提交，不合并主分支。
- D23：以用户的脚本变量声明方向替代独立清单。
- D24：默认缓存不等于用户覆盖；optional override flag 保留旧值，避免陈旧默认值使旧资产永不退出闭包。
- D25：源分析以明确支持的资源声明为界，真实动态保持策略诊断；不通过执行任意 Lua 或伪造 closed 证明完整性。

## Surprises & Discoveries

既有 runtime 属性同步通过执行 prototype 得默认值，不可直接复用于无副作用 Inspector/构建。原属性只有值，无法区分默认缓存与用户覆盖。
TryNormalizeAssetUri 会把裸 GUID 当相对路径，派生解析必须先区分 URI/GUID。JsonArchive 读树与输出树分离，profile 原文使用共享 atomic text writer。
包会额外带既有 Engine runtime mesh 支持，不应把总数误当项目闭包。含 Image 的 HUD 原生实例会请求 GPU；CPU 去源加载明确限定四个无纹理页面/Input/Script。
最终共享锁反例发现旧 FileManager 读取失败会断言退出；CRLF 反例发现旧文本流写入会转换换行，使回滚字节不同。
公开内容读取改为可失败的二进制流，写入和回滚复用通用二进制原子文本入口，支持空文件；不把失败尝试记为通过。
后续普通包提交出现 Windows Access denied，失败进程退出后同目录可重命名；原占用者未捕获，不归因具体进程。
受控短暂/持续目录锁和最终普通回归通过。LNK1140 后发现 F 盘空间紧张，保留逐文件 SHA256 后清理本任务旧候选副本与链接 PDB，重生链接成功；未更改调试选项。

## Validation

本次证据根：F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/source-declarations-20261128-01。
来源为 `768662d4` 加本次 dirty 实现，VS 18/MSVC 19.52/Windows SDK 10.0.26100、Debug x64；本地 presets 不提交。
不得继承旧窗口候选 run-20261128-01 的 PASS 为本次结果。

| 层级 | 本次结果与证据（相对上述证据根） |
|---|---|
| 正常 codegen / Debug | 全部定向目标和官方 package_player 通过，build-08-console.log；去除临时诊断后 PackageBuilderSmoke build-10-console.log 通过。 |
| 纯解析 / opaque typed 引用 | ScriptDeclarationSmoke 71、ScriptAssetReferenceSmoke 32 PASS，*-04.log / references-04/report.json；包含直接/嵌套属性、空引用、URI/GUID、派生 Mesh 类型和错误类型。 |
| 源依赖持久化与发布 | ScriptDependencySmoke 43 PASS，dependency-04/report.json；保存/重载/重开、Build 职责、失败不改变文档/cache/registry、派生类型与反向拒绝。 |
| Graph | ScriptResourceGraphSmoke 62 PASS，graph-04/report.json；当前源优先、默认/override owner、orphan/旧值兼容、missing/type/subasset/动态链诊断和两 profile。 |
| 完整 CPU 交付 | ScriptResourceDeliverySmoke 47 PASS，delivery-06/report.json / ScriptResourceDeliverySmoke-08.log；两正常 profile 空补充根、源删边/实例保留、warn/strict、Cook/Stage/静态 Verify 与缺目标负例。 |
| 去源加载 | 同 delivery-06：真实隐藏私有 Assets/Library/Config，manifest-only CPU ResourceMgr 加载/克隆四个无纹理菜单、Input、Script；纹理 HUD 仅闭包/制品验证，恢复源且包字节保持。 |
| 通用/Widget 回归 | 通用67、Widget创作76、控件树41、旧 Graph PASS，*-04.log；PackageBuilder 最终版含真实150ms目录锁恢复、持续约一秒失败回滚，package-builder-08/result.json / smoke-progress.log。 |
| 静态/脚本回归 | PackageVerificationSmoke 82、ScriptRegression 13/13、ScriptSmoke PASS，*-09.log / package-verification-08/report.json；runtime 仍 not_run。 |
| 双主题原生创作/源 IO | editor-11/result.json PASS，Editor 正常退出；原生 picker A→B、默认刷新/覆盖保持、顶层 error 未执行、真实源读取锁/文档替换锁下字节与revision=4保持、空源清边后CRLF恢复；四张创作截图父级已审查。 |
| 实际重开 / GameUI | editor-reopen-13/result.json、editor-runtime-13/runner-result.json PASS，Editor 正常退出；两主题四字段值/override flag/六资产身份保持，GameUIRuntimeSmoke-13.log 实际 typed Widget/Input 创建、加载及销毁清理通过。 |
| 图像 / 源码 / 隔离 | 六张 Inspector PNG 均直接查看审查 PASS，visual-review.json；仅认证这六状态、96 DPI/1600×1000，不认证完整B1或未观察的popup。Python AST、160列、62相对链接、diff check和隔离Check PASS；main_widget/原材质逐字节恢复，EditorConfig恢复。 |

本阶段总结果为 [acceptance-summary.json](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m4/source-declarations-20261128-01/acceptance-summary.json)。

原生失败尝试保留：editor-runtime-03 的旧读取断言、editor-05 的 CRLF 回滚失败均已修复；07/09/12 前台激活失败未发送错误窗口输入。
目录提交失败保留在 package-builder-04/05、delivery-05；原占用者 unknown，临时活进程探针未触发后已移除。
退役的31份旧 `.previous-*` 候选副本逐文件路径/大小/SHA256 见 retired-previous-candidates.json，保留日志、已发布包和失败 stage；非删除源资产或主分支产物。

## Known Follow-ups / Outcomes

M4 Accepted：普通资源声明自动派生，现有 Inspector 配置实例引用，独立窗口/手工依赖清单不再存在；按本次验收结果提交当前分支。
通用 Lua 数据流/计算出的默认值/任意外部加载器不在本轮保证。原始间歇目录占用者仍 unknown，保留失败证据与有限恢复边界。
M0 通用测试进程退出崩溃等历史限制保留；真实磁盘满/关闭失败与多文件全事务未认证。M5 未开始。

## Resume Protocol

先读 README、progress 和本页；只用当前独立 worktree/suite/task。查询源码/检查 git diff，恢复本证据根的 build/测试日志，不使用撤回候选窗口接口。
本阶段已完成；恢复时核对当前提交与汇总，不继承旧窗口候选结果。不得合并主分支或自动进入 M5。
