# M2 Lua 文件迭代：重复工作、采用边界与恢复成本

日期：2026-12-16。M2 实现与真实隐藏 Editor 样本；不外推到网页 A/B、完整项目或帧率收益。

## 问题与背景

ScriptSystem 已有 prototype、instance、reload queue 和 on_reload；Editor 已有 asset.write_script 的 compile-only、hash 与原子替换。
外部创作者仍需自行区分保存、编译、排队、实例采用与第一有效帧。把 queued 误报 ready 会得到虚假的低延迟。
本任务不做 C++ hot reload、通用状态迁移或新 Lua VM，普通逻辑更新沿既有 owner 在同 Editor/run 生效。

## 根因与确认过程

- 旧实例重建丢自有字段，保留整表又会留下旧闭包、userdata/UI handles；不能靠复制所有状态换取低延迟。
- tool 和 watcher 可分两次通知同一文件，仅按 pending 队列去重不能避免后一通知重复 on_reload。
- FileManager 文本读取规范 CRLF 并补尾换行，Editor 却 hash 原始字节，造成已采用仍显示 source/active 不匹配。
- package.searchpath 不是实际 require 来源，preload/native/custom searcher 和 cache 都可能先命中。
- 依赖 DAG 按每条路径递归会重复访问共享子图，旧边只追加则使无关编辑也触发重启。

## 实现机制

```text
审查 URI + GUID + source hash
 → 一次 asset.write_script
 → compile-only / prepare temp / identity-revision-hash 再检查 / atomic replace + normal Save
 → 原 source-change queue / main safe point
 → candidate / bounded state / cleanup
 → active-source hash / generation / adopted-observed
 → telemetry、位置或 HUD checkpoint 证明真实效果
```

SDK 不隐式先 validate 再调用本来就校验的写入口；显式预检可用，但 owner 始终做最终检查。
同 active 源字节 hash 的重复通知跳过，避免重复解析、generation、订阅清理和 UI 重建；原始字节读取统一 hash/CAS 口径。
只迁移显式 self.state 的有界一层标量 map，整数保持 Lua integer，其余字段重新注入或初始化，on_reload 重绑 handles。
这牺牲复杂状态无缝迁移，换取可解释的生命周期；不是通用克隆器。

沿原 require 和实际 stock file searcher 记录路径与嵌套边，保留多返回/错误语义。候选依赖成功才替换，失败保留旧集。
反向可达遍历为 O(V+E)，不按路径重复走共享子图。模块使用保守 restart_required，最后旧实例销毁后只清相关 package.loaded，不 reset 全 VM。

## 原理与取舍

减少的是协议重复、重复重载和错误失效范围；真正 Lua 编译/执行仍存在。状态查询按需读取，不在每帧重新 hash 所有脚本，但仍有 IO/实例计数成本。
候选直接全局写保护不等于任意副作用事务：嵌套/native 行为可能已执行。故障后由可信 caller 停本任务 run、保留诊断再修复，不假称任意回滚。
Windows ReplaceFileW 没有面对任意非协作 rename 的路径级 CAS；准备后再查 hash 和原子替换保护正常流程，极窄竞态仍保留。

## 验证与限制

- 32/32 SDK/CLI 请求契约通过，覆盖严格 GUID/hash、权限、预算、校验失败退出码和不重放。
- Debug、ScriptRegression 16/16、GameUINoLuaCompile 和 Physics3DNoLuaCompile 已通过；NoLua 是针对受影响源的编译层检查。
- 正式 HeadTool 输出包含真实手工注册的 gameplay.has_event_sink / emit_event；未虚构 API 或手改 generated。
- snapshot03 的 iteration06 隐藏 Editor 全流程 PASS：同 run 好→坏→好、独立双实例、模块 restart_required/任务重启、初始化 fault 后 caller-stop/清理/恢复和真实 CLI。PNG 传输/数值/视觉证据分别记录；整体 M2 状态以 progress 为准。
- 无网页 A/B，无 CPU/GPU 帧率提升或固定秒级保证，不为笔记增加无关 Benchmark。

## 可迁移经验

先定义可观察的“完成”，再减少重复工作。去重依赖一致的内容口径；依赖失效依据真实来源/反向可达，而非路径猜测或全局清空。
状态迁移和恢复规则越明确，热迭代越容易复用和验证。

## 源码索引

- ScriptSystem.h / ScriptSystem.cpp / ScriptSystemImpl.h：窄状态、reload/state/require/hash/fault cleanup。
- AutomationContentService.cpp：严格写、validate/status 与资产边界。
- Tools/GameCreation/ailu/sdk.py / __main__.py：薄 SDK/CLI；lua-iteration.md：短入口。
- Test/ScriptRegression.cpp：原生 Lua；Tools/GameCreation/tests/lua_iteration_acceptance.py：真实 Editor/MCP。

## 后台文件变化推进

真实排错发现原文件分发只在 Editor OnGetFocus；后台保存源文件会停留 pending。不能用抢焦点掩盖这一能力缺口。
新增 PollFiles 复用既有基线与 dispatcher，在 before_update 的 steady-clock 250ms 节流点检查已追踪 source/module 路径。
这是 O(K) 文件时间查询，K 为已追踪路径数；不逐帧 hash 源码、不周期扫描整个资产树。仍有按K增长的文件系统成本，未测大规模路径的 frame-p95。
首次路径 Added 与删除/重建保留，subset polling 不清其他文件基线，原全量 focus 流程不变。NoLua 空列表不触发脚本扫描。
后台验收使用隐藏进程与只读可见性/前台PID审计，不用 NativeInput.Foreground 或 synthetic 假业务回调。

## 实测样本与证据口径

同机隐藏 Editor、960×540 capture、manual GameplayRunSession，两 mover 实例；请求经本地 MCP。一次 v1→v2 仅改 Lua，不编译 C++、不重启 Editor。
计时从候选准备后到 validation 请求、保存返回、active hash/generation/adopted 查询通过及第一个任务 telemetry checkpoint。
最后一段包含30次固定模拟步和轮询，不能当作纯Lua执行或自动模式端到端延迟。

| 运行 | validation | apply返回 | adoption | first observation | total |
| --- | ---: | ---: | ---: | ---: | ---: |
| iteration05 / snapshot02，复核补丁前诊断PASS | 44.5ms | 100.2ms | 482.9ms | 436.1ms | 1.064s |
| iteration06 / snapshot03，最终运行PASS | 23.8ms | 45.0ms | 322.8ms | 351.7ms | 0.743s |

这是两个实际样本，不是受控前后Benchmark：二进制存在后续改名通知/失败详情修复，调度和轮询相位也会变化。
不能将第二次更快归因于某项优化，未测p95、长时稳定性或大型项目成本。共同证明该小型用例能够在同一run内采用新代码并观察效果。

正确性证据：`m2/unit-tests-04.txt`；`build-20261216-06/logs/`；`script-regression-04/`；`iteration-06/report.json`、trace、CLI JSON、v2.png。
原生回归直接验证重复通知不增加generation/on_reload，raw CRLF/no-tail hash、一层整数状态和真实rename旧路径失效。
共享模块按实际依赖保守重启；普通热更没有清VM。非协作外部改写叠加Save失败的native竞态未注入，恢复不完整的结构化详情由源码复核和SDK锁写回归验证。

## 失败尝试带来的边界

- iteration01 owned popup阻挡正常hit-test：改成正常隐藏popup fixture，保留真实路由；未force点击。
- iteration02 前台排错证明focus-only watcher不适合后台；新增节流追踪轮询后最终仅用SW_HIDE/MCP，只读审计task HWND和foreground PID。
- iteration03旧layout revision被拒绝：driver仅对此无副作用冲突有界重观察，不取消revision检查。
- iteration04旧句柄返回invalid_handle：按原接口的明确拒绝验证不可用，不将有效旧引用视作成功。
- full watcher将rename合并成新/旧路径事件，若只通知新路径，旧路径已移出基线会永远漏报。现在两路径沿同一owner通知，新增rename回归。
- 构建时暴露旧smoke对间接include和未限定Camera的依赖，补直接依赖后重编；失败日志未覆盖。没有删除测试断言或换Lua编译配置。

后台轮询只比较mtime，同时间戳外部编辑可能被漏检；未声称具有OS级事件watcher的保证。UI截图仅确认蓝色速度反馈和两cube可辨；棋盘材料、无地面、按钮文字不可辨不属于成品美术验收。
现有GameUIRuntimeSmoke热更子集最终PASS（ui-hot-reload-01），覆盖借用HUD、owned list/tween和复制callback epoch；1313次20ms窗口采样均隐藏且非前台，采样间隙不可证明。整体M2最终PASS，未进入M3。
