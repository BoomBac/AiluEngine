# C++ 编译依赖优化 Round 6 — M1–M4 主线与 M5 独立候选

来源：`I:/Downloads/2026-12-15-cpp-build-dependency-round6-execplan.md`。2026-12-15 用户授权推进 M1–M4，实现及静态验收；不执行构建、codegen 或运行测试。M5随后追加授权，独立候选见m5-future-pch.md；M6/M7未授权实施。

## 1. Purpose

继续降低 Engine / Editor 的编译前端重复工作和公共头失效范围。当前已经完成广泛的依赖治理，此轮优先解决 Undo、JSON 序列化、完全特化及资产值合同四个局部热点，再将 PCH、Lua 生成文件分片、构建调度列为独立实验，避免为了编译时间破坏运行时架构。

本次交付属于实现与静态检查任务。各 Milestone 必须完成独立静态验收才进入下一项；不要求中途编译、Rebuild、运行 Editor 或进行 Smoke 测试。性能实验及运行验收由用户随后在 Windows 机器独立进行，不能报告未经执行的结果。


## 2. Scope

- M1：Editor Undo 普通实现迁移到 CPP，切断无关资产、序列化、反射、场景依赖。
- M2：JsonArchive 复用已有反射 helper，普通 Object 操作外移。
- M3：Matrix4x4f、Color、Quaternion、Transform 的序列化完全特化迁 CPP。
- M4：AssetDependency 与资产编辑会话值合同收窄。

M1–M4 为本次授权范围，在同一工作树完成实现及各项独立静态验收。M5随后按用户要求将Engine/Editor补丁应用到当前主线工作区；M6/M7保留为原计划后续项。


## 3. Non-goals

- 不再次拆分已优化的 AssetDocument 族头、DrawSubmissionRegistry、Transform、Utils 或 Log；仅修复与本轮变更直接相关的消费者。
- 不全面 PImpl 化 Type、Scene、Shader、RenderGraph、AssetEditor，不新增虚函数、堆分配或运行时访问间接层来减少解析。
- 不改变资产文件格式、反射名称、枚举值、反射属性、Lua API、绑定行为、Undo/Redo 行为、线程/生命周期语义。
- 不为编译性能改动 Debug 优化级别、关闭 EditorTestHarness、移除诊断、缩减功能、启用 Unity Build、跳过正常的生成代码。
- 不为追求墙钟承诺未经测量的固定提速；不在当前任务执行实际构建、链接、运行测试、增量触碰测量或采集 ETL。
- 不整理全项目风格、不进行无关重命名、不覆盖用户既有工作区变更。


## 4. Architecture Constraints

1. 优先使用已有 helper、窄值类型头和普通函数 CPP 外移；保留开放模板的可见实现和真正按值依赖。
2. 头文件必须具有自身所需的直接 include，不依赖 PCH、相邻 include、Unity 或偶然传递依赖。Ref/Scope 的不完整类型必须满足具体使用位置的要求；析构、构造异常清理、move/reset 等实际触发完整类型的位置均检查。
3. Engine / Editor 的 PCH 仍分别建立，保持所有目标自己的宏和编译选项；不复用跨 DLL/目标的 PCH。
4. 保持名称空间、公开函数签名、const/ref/noexcept、默认参数、DLL 导出/导入属性、反射宏、模板特化可见性、类型别名和成员布局。必要的头迁移不改变类型身份。
5. 生成文件不是手工实现入口。修改反射声明或生成器后，核实实际 codegen 输入、输出映射与 stale 文件清理；若生成器更新必须依赖编译生成器或运行构建，记录待重新生成，不手工补造产物。
6. 维护当前工程 160 列代码风格；新增变量使用 snake_case，成员 _snake_case，静态变量 s 前缀、常量 k 前缀加驼峰，类型和函数使用驼峰。不得为本任务批量重命名旧代码。
7. 每个 Milestone 记录改变前的依赖机制、处理方式、静态证据和未验证事项；所有性能数字标记为基线或后续实测，不填写推测为实测。


## 5. Baseline

同一台 Ryzen 9 7950X（16C/32T，约 32 GB RAM），Windows 11，MSVC 19.52，C++20，Debug /MP /Od /Ob0，Unity OFF，Engine/Editor 私有 PCH，构建目标 Editor 及其依赖。报告为两次单次 Build Insights Level3 观测。

| 指标 | 上轮 | 当前基线 |
| --- | ---: | ---: |
| Rebuild 墙钟 | 141.729s | 120.360s |
| MSBuild 本体 | 134.719s | 120.115s |
| CMake 外层差值 | 7.010s | 0.245s |
| FE 累计 | 2194.723s | 1893.712s |
| BE 累计 | 348.028s | 296.052s |
| FE+BE 累计 | 2542.751s | 2189.764s |
| FE 实例 | 919 | 932 |
| 唯一源路径 | 918 | 931 |
| 模板事件 | 5,874,720 | 5,109,620 |
| Engine CL 任务 | 67.322s | 57.556s |
| Editor 主 CL | 28.263s | 25.438s |
| Engine / Editor PCH 创建 | 1.656 / 1.535s | 1.645 / 1.601s |

当前热点为 Undo.h 20.761s / 30 TU；JsonArchive.h 27.316s / 203 TU；AssetEditor.h 26.848s / 88 TU；AssetCommon.h 26.014s / 232 TU；Type.h 46.427s / 289 TU；future 28.026s / 145 次（包含 ppltasks 23.330s）；ScriptUI.gen.cpp 14.881s（FE 13.454s，BE 1.428s），在本轮 Engine 主批次末尾比第二个完成 TU 晚 3.614s。PCH 未改；单 MSBuild node，根 CL 调用 17 次、union 100.518s，峰值 32 活跃 FE/BE，平均 18.193（不是 CPU 利用率）。

解释边界：总墙钟下降 21.369s，其中 6.765s 来自 CMake 外层变化；本轮实际源码输入与生成文件均变化。头 inclusive 时间存在嵌套，不能直接相加或折算成可省墙钟；WCTR 与尾部 gap 不能当作精确关键路径。报告已证明现有 Rebuild 成功，未证明运行/旧资产/Lua 行为。


## 6. Target Outcome

- Undo.h 不再引入实现所需的 AssetEditor、AssetSystem、JsonArchive、Type、Scene、SceneCommand、Log、CoreComponents；仅保留真正完整类型或公共声明需要的轻头。
- JsonArchive.h 不再为了枚举属性直接依赖 Type.h；普通 Object 序列化在 CPP 实现，并维持所有原有行为。
- 四个完全特化只有声明留在公共头，模板定义不再包含这些完整特化的方法体。
- AssetDocumentHeader.h 只透过窄依赖值合同获取 AssetDependency 与格式版本；编辑会话轻量消费者不再为了 session 引入完整 AssetEditor。
- M5两端future已应用当前主线工作区，build-debug已通过，性能A/B待验证；M6/M7不实施。
- 静态验收目标以消除不必要依赖边为准。110s 是下轮可争取的工程目标，100s 为后续理想目标；均非静态验收门槛或收益预测。


## 7. Relevant Files

以下路径均相对仓库根目录。报告的压缩包只包含 Engine/Editor 源码部分；实际实现者需在完整仓库确认 CMake/codegen、诊断脚本与工程文件的真实路径和收录方式。

| 范围 | 路径 |
| --- | --- |
| Undo | Editor/Inc/Common/Undo.h；拟新增 Editor/Src/Common/Undo.cpp；Editor/Src/EditorApp.cpp（全局 manager 的已有定义） |
| 序列化 | Engine/Inc/Objects/JsonArchive.h；Engine/Src/Objects/JsonArchive.cpp；Engine/Inc/Objects/Serialize.h；Engine/Src/Objects/Serialize.cpp；Engine/Inc/Objects/SerializeObject.h |
| 特化 | Engine/Inc/Objects/SerializeSpecializations.h；Engine/Src/Objects/SerializeSpecializations.cpp；Framework/Math 下对应值类型 |
| 资产 | Engine/Inc/Assets/AssetCommon.h；AssetDocumentHeader.h；AssetEditor.h；AssetDatabase.h；AssetRegistry.h；AssetResidency.h；AssetArtifact.h；Engine/Src/Assets/AssetDocument.cpp；Framework/Interface/ImportSettings.h |
| Lua | Engine/Inc/Framework/Script/ScriptUI.h；generated/ScriptUI.gen.h、ScriptUI.gen.cpp；ScriptEntity 对照；Engine/Src/Framework/Script/ScriptUI.cpp；报告指向 AiluHeadTool.cpp 约 1461/1502 行（在完整仓库定位，不假设固定行号） |
| PCH | Engine/Inc/pch.h；Engine/Src/pch.cpp；Editor/Inc/EditorPch.h；Application.h、ThreadPool.h、JobSystem.h 等 future 消费 |
| 构建 | 顶层、Engine、Editor CMakeLists.txt；CMakePresets.json 或当前实际 preset；实际 codegen target；Tools/BuildDiagnostics/{Capture-Compile.ps1,Prepare-Analyzers.ps1,Analyze-Compile.ps1,Compare-Compile.py} |


## Milestones

| 阶段 | 任务文件 | 验收 |
| --- | --- | --- |
| M1 | [m1-undo.md](m1-undo.md) | 独立静态验收；编译与运行 Pending |
| M2 | [m2-json-archive.md](m2-json-archive.md) | 独立静态验收；编译与运行 Pending |
| M3 | [m3-specializations.md](m3-specializations.md) | 独立静态验收；编译与运行 Pending |
| M4 | [m4-asset-values.md](m4-asset-values.md) | 静态及追加Debug构建通过；运行Pending |
| M5 | [m5-future-pch.md](m5-future-pch.md) | 已应用主线工作区；build-debug已通过，性能Pending |

## 全局规则

保留所有既有 staged/unstaged 修改，以本次开始时源码为基线。M2/M3 独立准备，里程碑状态按 M1→M4 顺序验收。生成文件不手改，正常 codegen 结果待后续验收。性能笔记：`Doc/performance/2026/2026-12-15-cpp-build-dependency-round6.md`。

## 14. Known Follow-ups

- 获取真实 Build Insights hotspots.md、architecture-evidence.md、timetrace/ETL/binlog，精确确认剩余依赖的传播链与调度瓶颈。
- 上一轮反射 generator metadata/访问域改变尚未进行 Lua/旧资产行为验证，本轮不扩大语义改动。
- Type、Scene、Shader、RenderGraph 仍较重；若后续证据支持，继续小步外移普通方法或分离窄合同，不默认处理完整布局。
- 通过增量编译矩阵建立日常开发的失效范围回归记录。后续是否扩大 PCH、调度策略以实测决定。


## 16. Resume Protocol

1. 从本文件 Current Milestone / Progress / Decision Log 读取当前状态；加载当前 Milestone 的实现及验收细节，不重做已完成工作。
2. 查看 git status / git diff 与用户已有变更，定位基线和上一项静态证据，确认本轮哪些文件可改。
3. 执行当前 Milestone；完成独立静态验收，记录真实路径、检查结果、surprise、下一步及 blocker，然后推进后续项。
4. 主线全部完成后进行一次联合静态检查，保留候选独立回退边界。不得因 context compaction 忘记“实现 + 静态检查，不实际构建/运行”的限制。
5. 交付时简要总结存在问题、设计思想、实际代码改变、静态验证证据、仍需运行的实机验收；如果用户之后要求运行验证，按照其授权和 M7 的单变量方案操作。

## 追加构建授权 — 2026-12-15

用户在静态交付后要求“编译一下看看”。已运行正常 cmake --build --preset build-debug，exit 0；codegen、Engine/Editor编译链接完成。原文中的不构建约束描述最初阶段，后续结果以progress.md的构建验收为准。运行回归和性能实测仍Pending。

## M5追加授权 — 2026-12-15

用户要求进行M5，已按原计划完成Engine-only和Editor-only独立候选补丁，各自一行future include，未应用主树。启用/回退及静态证据见m5-future-pch.md，性能笔记见Doc/performance/2026/2026-12-15-future-pch-candidate.md。M1–M4成功构建不能替代候选构建/A/B。

## M5追加主线应用 — 2026-12-15

用户明确要求“直接应用到主线”，两端future补丁已应用当前工作区，原补丁保留为独立回退边界。build-debug已通过，性能A/B待后续验证；本节更新前文未应用候选的历史状态。

## M5主线构建结果 — 2026-12-15

Engine/Editor两端future已应用master工作区，cmake --build --preset build-debug exit 0，PCH重建及编译链接通过。
构建后的PCH依赖记录各自包含future和ppltasks.h，确认已覆盖预期头；独立补丁保留为回退边界，未提交。
无编译错误，3条既有位置警告；未运行测试/Editor、未做性能A/B，不宣称提速。日志：[M5 build-debug](F:/AiluEngine/TestArtifacts/CppBuildDependencyRound6_20261215/M5/build-debug-20261215-230304.log)。
