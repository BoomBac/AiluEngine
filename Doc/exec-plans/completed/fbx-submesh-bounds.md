# FBX final-index submesh bounds

## Purpose
修复共享顶点跨材质子网格时缺少或缩小包围盒，造成渲染端 AABB 下标越界的问题。

## Scope
当前主工作区 FbxParser 按最终非空子网格索引计算 AABB；递增 importer version；覆盖静态/蒙皮、共享全部/部分顶点、空材质槽和 Artifact 重载。

## Non-goals
不恢复客厅美术搭建，不改造渲染器，不覆盖其他工作区，不修改场景序列化格式。

## Architecture Constraints
Mesh bounds 顺序为整体 AABB + 最终子网格 AABB；保持既有 padding。Importer 行为变化用 importer version 失效 DDC，不清空整个缓存。
保留已有 dirty changes；用户本轮明确授权修复引擎，覆盖此前仅场景创作时的禁止源码修改约束。

## Baseline
运行的旧独立 Editor 来自 editor-content-authoring 工作区。当前主源码同样存在去重分支漏算 AABB；Mesh importer version 为 5。
此前空场景仅 rugRectangle 稳定触发 vector 越界，两个子网格仅有两个 AABB。

## Target Outcome
每个最终非空子网格的 AABB 覆盖其全部索引顶点；count = submesh_count + 1；地毯两个子网格对应三个包围盒。

## Relevant Files
- Engine/Src/Framework/Parser/FbxParser.cpp
- Engine/Inc/Assets/AssetArtifact.h
- Test/FbxSubmeshBoundsSmoke.cpp、Test/CMakeLists.txt
- Doc/architecture/asset-system.md

## Milestones
M1：代码修复、专属回归、Debug 编译及地毯复现验证。验收：共享顶点用例和真实地毯通过，Artifact 重载保留正确 AABB。

## Current Milestone
M1 完成。同一修复已在原 Editor 隔离工作区完成 Debug、CPU 回归和真实渲染重开验证；2026-12-04 主干整理时，主工作区 Debug 构建阻塞已解除，当前配套 DLL 的 CPU fixture 回归再次通过。

## Progress
- 已移除顶点新建分支中的 AABB map 累积，改为按最终 indices 计算。
- Mesh importer version 5 -> 6；文档同步。
- 增加 SDK 生成的共享顶点静态/蒙皮 fixture 与原地毯测试入口。
- 主工作区 build-debug 因既有渲染改动中的 VectorMath.hpp/std::atomic<u64> 错误失败；未修改这些代码。
- 将同一函数修复同步到原 Editor 所属隔离工作区，修改前确认该函数与主工作区 HEAD 完全一致，并备份相关文件。
- 隔离 Mesh importer version 4 -> 6；其过期 CMakeUserPresets 依赖路径已备份并改为本机现有 Packages/FreeType/Jolt；独立 Debug 构建进行中。
- 隔离 build-debug 通过，新增测试第一次执行因漏初始化 TimeMgr 断言；补齐测试入口初始化后增量 build-debug 和回归均通过。
- 原地毯经公开 asset.reimport 重导入后真实渲染成功，独立场景保存、切换原 empty、重新打开后仍成功，两个材质槽解析且无 fallback。
- 2026-12-04 主干整理：使用当前主工作区已构建的 FbxSubmeshBoundsSmoke 后台重跑静态/蒙皮 fixture 与 Artifact round-trip，退出码 0；本次未重跑真实地毯或场景视觉验收。

## Decision Log
- 修复当前主工作区，并同步至实际出错 Editor 的隔离工作区作完整验证。两个分支各自构建配套 Editor/Engine，不混拷 DLL。
- 不添加仅用于当前地毯的特例或坏数组静默补零。

## Surprises & Discoveries
旧实例化 RPC 可能先成功返回，随后渲染才断言，因此最后一个未返回的 RPC 不是可靠的触发资产判断依据。

## Validation
证据根：F:/AiluEngine/TestArtifacts/fbx_submesh_bounds_20261203/。

| Check | Result / Evidence |
| --- | --- |
| 当前主工作区 build-debug | 未通过：既有 RHI 改动导致 VectorMath.hpp:238/240 对 std::atomic<u64> 访问 .data（C2039/C2672）；未修改这些代码；build-debug.log |
| 原 Editor 隔离 build-debug | 通过；build-debug-isolated.log、build-debug-isolated-test-init.log |
| 静态共享顶点 fixture | PASS，3 submeshes / 4 AABBs，完整共享、部分共享和空 slot 压缩顺序均核对 |
| 蒙皮共享顶点 fixture | PASS，3 submeshes / 4 AABBs，同样覆盖共享顶点 |
| 真实 Kenney rugRectangle | PASS，2 submeshes / 3 AABBs |
| Artifact round-trip | 所有三个导入用例序列化、反序列化、CreateMeshFromArtifact 后 AABB 数量与每个索引顶点覆盖正确 |
| CPU 回归日志 | native-smoke-retry.log，退出码 0；fixture 目录 native_232244 |
| 真实 Editor | 新配套 Editor/Engine，PID 47052；地毯重导入、渲染捕获、保存、重新打开、再次捕获通过；持续存活 |
| 材质与实体保留 | 3 个回归实体；地毯 GUID 保留、2 个材质 resolved=true / is_fallback=false；render_validation/rug_after_reload.json |
| 视觉检查 | 已查看两张 1280×800 原生捕获：中心和边框几何均显示，重开后布局保留；不是客厅美术验收或时间稳定性验收 |

重开前后 RGB 平均绝对像素差为 [0.1002, 0.1311, 0.2475]/255，RMS 为 [0.8855, 0.9599, 1.2261]/255；没有声明字节或逐像素完全相同。
原生捕获工具临时写在工程 Saved/Automation/ViewCapture；两个完成的专属 job 已验证源/目标绝对路径后归档到 render_validation/transport。
render_validation/*.png 为通过 capture_view_read 保存的最终证据。
Editor 与回归程序的 Engine_d.dll SHA256 均为 AC74CC48D7F225BC04EC654C576C37D0A7E6999925263243BF2AA4CA472565A3。

2026-12-04 主干复核证据：`F:/AiluEngine/TestArtifacts/MasterCheckpoint_20261204_01/fbx-current-master.log`，两组 fixture 均为 3 submeshes / 4 AABBs，程序 PASS、退出码 0。
本次测试目录配套 Engine_d.dll SHA256 为 `b572133f029c22f67a62d3cc2b998dad769fb6a1a8250dec32516ed4adde48d0`。
主工作区的后续 build-debug 成功记录见 Streaming Render Submission ExecPlan 的 Validation；上表编译失败与隔离渲染结果保留为历史记录。

## Known Follow-ups
隔离验证源码路径 C:/Users/BoomBac/.codex/worktrees/editor-content-authoring/AiluEngine；备份在 F:/AiluEngine/TestArtifacts/fbx_submesh_bounds_20261203/isolated_before。
旧 Editor 二进制不会因新源码自动更新。验证后的配套 Editor 路径为
F:/AiluEngine/TestArtifacts/EnvironmentReadinessRepair/20261202-01/binaries/out/editor/bin/x64/debug/Editor.exe，当前保留运行于独立回归场景。
主工作区当时的 VectorMath/std::atomic 编译阻塞已由后续渲染任务解决；该历史失败不代表当前主干构建状态。

## Outcomes
用户要求的最终索引包围盒修复已完成，导入器版本升至 6，文档同步；保留既有 padding 与文件格式。
修复同时覆盖静态/蒙皮、完全/部分共享顶点，真实地毯不再触发 AABB 越界。未继续客厅美术搭建，未提交或推送。

## Resume Protocol
修复已完成。后续先读取本文件与具体证据，勿重放会故意触发旧版崩溃的脚本；勿将旧测试目录二进制误当修复后版本。
恢复客厅创作仍需用户指令；本次主干 CPU 回归与历史隔离场景视觉验证分开报告。
