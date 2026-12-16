# M2 — Lua File-first Iteration

> 前置 M1 PASS。目的：让普通游戏脚本的修改→检查→运行→观察接近网页刷新，不为每次修改编译 C++ 或重启 Editor。

## Purpose / Scope / Non-goals

完善真实 Lua 源文件更新、依赖诊断、reload readiness、脚本错误定位与可恢复更新；明确热更新与重启策略。优先利用当前热重载，不替换 ScriptSystem、不承诺任意 Lua 全局状态或外部副作用可事务回滚；不在本阶段实现玩法库。

## Baseline / Relevant Files

`Engine/Inc/Framework/Script/ScriptSystem.h`（ValidateScriptSource、OnScriptFileChanged）、对应 cpp、ScriptDeclarations / ScriptLuaBindingRegistry、ScriptEntity、ScriptEngine、`AiluHeadTool/AiluHeadTool.cpp`、`.ailu/lua/`、`Editor/Src/Automation/AutomationContentService.cpp` 的 asset.write_script、Editor 文件监控/reload 实际 owner、`Doc/architecture/{content-authoring,game-ui,runtime-lifecycle}.md`、`Test/ScriptRegression.cpp`、`Test/NativeUIUsabilityAcceptance.py`、GameplayRunSession、M1 SDK。

## Architecture Constraints / Target Outcome

### A. 文件优先与诊断

SDK 提供 `script.update(uri, source, expected_hash)`（复用 asset.write_script，保留 destructive 权限）及 `script.validate/status` 的便捷包装。若现有更新入口对已登记文件有单独 watcher 流程，直接复用并回读 hash，禁止同时两路写。脚本可直接在项目中编辑，Watcher 通过 owner 同一更新路径；对 tool 写入用原子源文件替换和 hash CAS。不能擅自覆盖用户刚编辑的源码；错误时显示当前/预期 hash。LuaLS 声明与真实注册对应，由 HeadTool 生成，不添加不存在的 API；提供一个精简生命周期、资源引用、输入、事件和错误示例。

返回 script URI/GUID、source hash、active prototype/reload generation（如现 owner 已暴露等价字段则复用）、status、line / message / stack（可以提供时）、受影响实例计数、ready/failed/restart_required。区分“已保存”“已编译”“实例已采用”“首次有效运行帧”。无 API 能证明新代码生效时不得假称 ready；允许通过明确 telemetry checkpoint 验证。

### B. 安全 reload 策略

1. 读 ScriptSystem prototype、instance/cache、on_reload/on_create/on_destroy、owner epoch 和 UI 订阅清理实现；以目前真实生命周期为准。
2. 编译校验不执行 chunk；语法错误拒绝 tool 更新并保留旧 source/active prototype；直接磁盘编辑的错误允许工作文件保留以便修正，但仍应保持可安全使用的旧 prototype 或明确暂停。不得在坏代码下继续报告 ready。
3. 普通函数/逻辑改动尽量使用现有热重载，保留明确可序列化的玩法状态（仅当现有 on_reload 支持或确有需要才新增小型 opt-in；默认不拷贝任意闭包、userdata、协程或 C++ 对象引用）。同一 prefab 的多实例不得串状态。
4. 模块 require 依赖：先查现有 loader/package.loaded 管理。最小方案针对 project-local 模块，记录已解析路径及反向依赖；不静态猜所有动态 require。仅失效已知受影响模块，按依赖顺序重新加载；循环/dynamic 不确定、全局副作用、属性 schema 变更等报告 restart_required。禁止重置全局 Lua VM 破坏未相关组件。
5. 对初始化失败：若能在不触发 runtime side effect 的候选阶段校验则保留旧运行状态；一旦新逻辑已经执行并影响 ECS/UI/physics，不能声称任意回滚。安全停止本次 run、归还订阅/handles，保留 diagnostics、建议用旧已确认源码重启；tool 不静默降低权限恢复。
6. 复用 ScriptSystem 与已有 scene clone、GameplayRunSession pause/step/stop。必要新增 owner 的窄状态查询，需在 main safe point，避免 frame 热路径全量扫描。NoLua 构建明确 unavailable。

### C. 真实迭代用例

基于 M1 工程新增 Lua 移动物体 + UI 值（若已有 HUD 方便则使用），事件记录速度/状态，运行并捕获。一次更改速度/反馈，观察同 session 新 revision 及事件、位置变化；再提交有语法错误的文件，验证旧版本继续可用或受控暂停；提交正确修复，再验证真实变化。另构造两个脚本共用模块、一个无关脚本、资源引用和订阅生命周期；模块更新影响前两者且无关脚本不重启。若无法安全局部更新，按 restart_required 验证快速重启仅影响本 task，Editor 不重启。不把预期“不支持复杂 reload”当失败；必须覆盖成功的简单脚本更新。

记录编辑完成/请求→validation→apply→first observation 的阶段耗时及 reload 类型，建议以秒级体验为优化目标，不设脱离硬件的刚性时间门槛。只测实际同条件样本，不加无意义 sleep。

## Validation / Acceptance Criteria

- [x] Agent 普通逻辑修改仅改 Lua，无 Engine 编译/Editor 重启；至少一项真实同运行会话更新，状态/revision 读回匹配。
- [x] 语法错误、初始化错误、旧 hash、同 URI 多实例、共享模块/无关脚本、scene stop/restart 均有上述明确行为，无残留 callbacks/UI 或失效引用。
- [x] 诊断含定位、active/source 区别、是否需重启；好→坏→好运行回归真实通过。
- [x] 脚本 API 文档和 LuaLS 与真实接口一致，相关 ScriptRegression/NativeUI hot reload、受影响 NoLua 检查通过。
- [x] progress 记录实际延迟样本、运行证据、限制及 PASS。

## Known Follow-ups / Outcomes / Resume Protocol

复杂状态迁移、动态 require 沙箱、通用调试器、实时 C++ hot reload 后续另立。未完成事件/回滚证据不进入 M3。初始 NOT_RUN，状态写 progress。

## Final outcome — PASS (2026-12-16)

全部Acceptance Criteria通过，逐项证据、延迟和局限见progress的M2 final outcome。最终隐藏Editor iteration06、ScriptRegression16/16、SDK/CLI32/32、受影响NoLua编译和现有UI热更生命周期子集通过。全部失败run保留，未进入M3。
