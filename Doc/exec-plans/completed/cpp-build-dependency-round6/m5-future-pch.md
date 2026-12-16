# Round 6 M5 — future 私有 PCH（已应用）

## Purpose

将已证实存在重复依赖读取的future纳入各目标私有PCH，交付可独立启用/回退的Engine-only和Editor-only候选。
来源：I:/Downloads/2026-12-15-cpp-build-dependency-round6-execplan.md的M5；2026-12-15用户追加“进行m5”。

## Scope

用户随后明确要求“直接应用到主线”。Engine/Editor两份补丁已应用到当前主线工作区，各只新增一行 #include <future>；build-debug已通过，性能A/B仍Pending。

## Non-goals

不加入list/set/数学头，不改业务include、宏顺序、PCH排除、构建默认策略；M6/M7不实施。M1–M4构建证据不作为M5候选通过依据。

## Architecture Constraints

遵循cpp-build-boundaries.md：Engine、Editor、EditorTestHarness各建私有PCH，保留各自宏和编译选项，不使用跨目标REUSE_FROM。
Application/ThreadPool/JobSystem及Editor业务头保留自身future依赖。不把Scene/Type/Shader/sol2/generated业务头放入PCH。

## Baseline

主树M1–M4已通过build-debug；M5改动前Engine PCH已有dirty修改，EditorPch.h为untracked，均按当前字节内容生成候选。

| 源文件 | 未应用基线SHA-256 |
| --- | --- |
| Engine/Inc/pch.h | d9f5c29117b9674ed9e1c07a64d695c6654258bd22ff4808180c9835f09e574d |
| Editor/Inc/EditorPch.h | 984d8af3b7fff9e1a8887a665970d243ae67566ffa8df012faf924c7891aec21 |

当前CL.read.1.tlog中Engine有489条记录，PCH依赖303行且无future，普通future读取77条；Editor有208条记录，PCH依赖264行且无future，普通future读取68条。
这是现有依赖记录快照，可能保留增量历史；不等于编译实例/解析事件计数。具体路径、时间与例子见性能笔记。

## Target Outcome

两端future已进入当前主线工作区，保留独立补丁作为逐端回退边界。编译验证通过，实际性能Pending，无固定提速承诺。

## Relevant Files

- Engine/Inc/pch.h、Engine/framework.h；Editor/Inc/EditorPch.h。
- Engine/Inc/Framework/Common/{Application,ThreadPool,JobSystem}.h。
- Editor/Inc/Automation/AutomationService.h、Editor/Inc/Widgets/BuildWindow.h。
- Engine/CMakeLists.txt、Editor/CMakeLists.txt与F:/AiluEngine/build/debug下实际Engine/Editor/EditorTestHarness.vcxproj。
- candidates/m5-engine-future.patch、candidates/m5-editor-future.patch。
- 性能笔记：[future-pch-candidate](../../../performance/2026/2026-12-15-future-pch-candidate.md)。

## Milestones

仅M5：审计真实依赖→形成两份独立候选→静态验收。性能A/B为后续独立验证，不推进M6。

## Current Milestone

M5已应用当前master工作区，静态及反向补丁检查通过；build-debug exit 0，性能Pending。

## Progress

- [x] Engine未来任务合同实际使用future/promise/packaged_task，保留直接include。
- [x] Editor AutomationService/BuildWindow等实际使用future，具备独立候选依据。
- [x] 查现有PCH读取记录确认future尚未被PCH传递覆盖。
- [x] 两候选各1行新增、0删除，分别可回退；不改宏、业务头和构建规则。
- [x] 记录三套私有PCH的真实输出、目标宏与既有排除规则。
- [x] 单独及联合git apply --check通过；内存模拟回退精确恢复原文，源文件hash保持。
- [x] 性能笔记交付，候选编译与性能结果保持Pending。

## Decision Log

- 选择原计划明确允许的“划界补丁”交付。当前主树混有M1–M4和此前dirty/untracked内容，不创建混合提交，不将候选默认应用。
- Engine与Editor各一份补丁，只在原functional include后增加future。Editor头同时供EditorTestHarness使用，但两目标仍分别创建PCH。
- 本次只做原M5要求的静态检查，不把上一轮编译授权扩大为性能A/B；没有候选构建结果。

## Surprises & Discoveries

- 本机MSVC future第24行包含ppltasks.h，说明成本可能包含该层；依赖计数不是耗时证据。
- 实际Debug vcxproj：Engine带AILU_BUILD_DLL/AILU_VECTOR_FORMAT_EXPORTS，Editor不带；三目标均各自保留_DEBUG/NOMINMAX/WIN32_LEAN_AND_MEAN等设置。
- Engine第三方imgui、Lua源、miniaudio、ImGuiBackendAdapter保留SKIP_PRECOMPILE_HEADERS，不宣称这些源获益。

## Validation

- git apply --check对Engine-only、Editor-only与两份联合均exit 0。
- 两份补丁只各自操作一个PCH，1 insertion / 0 deletion，无共享路径或相互依赖。
- 按原CRLF/LF在内存中模拟增加/移除future可精确恢复；主树两PCH和三个业务头字节hash保持。
- git diff --check检查已有受影响tracked路径；新增补丁/文档额外检查尾空白与换行。
- 未执行编译器、codegen、build、touch失效测量、运行测试、ETL采集或A/B。不声称编译/性能通过。

## Known Follow-ups

后续A=主线基线、B=Engine-only、C=Editor-only，必要时D=两者；固定源码/生成状态/preset/工具链及后台负载。
按同一采集方式比较PCH创建/读取、FE总量、墙钟、峰值提交；先验证编译，再以稳定A/B决定是否采用。不得与Lua分片或并行策略混测。

## Outcomes

M5两端future已应用到当前主线工作区，保留原独立补丁供逐端回退；构建验证通过，实际收益Pending。没有新增业务逻辑、全局状态或运行时语义变化。

## Resume Protocol

先读本文件及progress.md，检查PCH基线和两补丁；静态检查通过并不代表可以跳过后续编译与性能对照。
以下命令从仓库根执行。当前两份补丁已经应用，启用命令仅供回退后的重新应用；可用git apply -R --check确认当前启用状态：

Engine-only启用：

```powershell
git apply --check Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-engine-future.patch
git apply Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-engine-future.patch
```

Editor-only启用：

```powershell
git apply --check Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-editor-future.patch
git apply Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-editor-future.patch
```

各候选独立回退（仅已应用的补丁，check成功后再回退，不使用checkout覆盖既有修改）：

```powershell
git apply -R --check Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-engine-future.patch
git apply -R Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-engine-future.patch
git apply -R --check Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-editor-future.patch
git apply -R Doc/exec-plans/completed/cpp-build-dependency-round6/candidates/m5-editor-future.patch
```

后续普通编译验证仅使用 cmake --build --preset build-debug；A/B不要把PCH失效导致的首次增量构建与既有报告Rebuild直接比较。

## 用户追加主线应用 — 2026-12-15

用户明确要求直接应用到主线，覆盖此前未应用候选的交付决定。已通过git apply应用两端各一行future，保留其他dirty内容；单独补丁仍可回退。联合git apply -R --check及scoped diff --check通过。正在运行cmake --build --preset build-debug；性能A/B不在本次执行范围。前面的未应用/hash保持/未构建记录是最初候选阶段历史。

## 主线应用后的构建验收 — 2026-12-15

- 当前分支master；Engine/Inc/pch.h与Editor/Inc/EditorPch.h各新增一行future，已应用工作区，未提交。
- cmake --build --preset build-debug完成，实际进程exit 0；Engine与Editor重新创建各自PCH、编译及链接成功，默认工具/测试目标也构建完成。
- 正常AHT仅检测PCH输入变化，没有反射业务声明变化或手改generated文件。
- 构建后CL.read.1.tlog的两条PCH源记录中，各有唯一MSVC include/future与include/ppltasks.h读取项；确认future实际进入两套PCH。不能据此把普通TU旧读取条目当作解析耗时或计算提速。
- 编译错误0；2条C4273与1条C4244，均与前次build-debug相同位置。未额外构建EXCLUDE_FROM_ALL的EditorTestHarness，未执行测试/Editor或性能A/B。
- 两补丁联合git apply -R --check通过，scoped diff --check通过；保留其他dirty内容。
- 日志：[build-debug-20261215-230304.log](F:/AiluEngine/TestArtifacts/CppBuildDependencyRound6_20261215/M5/build-debug-20261215-230304.log)。本节更新最初候选阶段的未应用/未编译状态。
