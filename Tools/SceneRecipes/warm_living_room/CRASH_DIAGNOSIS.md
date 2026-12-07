# Editor crash diagnosis — Kenney rugRectangle

2026-12-03 23:04 Asia/Hong_Kong。场景创作已按用户要求暂停。本次仅诊断，没有修改引擎源码或直接写入场景序列化文件。

后续更新：用户另行授权按最终子网格 indices 修复。修复、版本升级、静态/蒙皮/原地毯回归和新 Editor 渲染重开验证已完成，见
`Doc/exec-plans/completed/fbx-submesh-bounds.md`。下文“未实施”描述的是诊断结束时的历史状态；客厅创作仍暂停。

## Confirmed finding

`rugRectangle.fbx` 经当前 Editor 的公开 `asset.import` 导入后，Mesh 有两个子网格，但 `Mesh::_bounds` 只有两个 AABB。
引擎约定 `_bounds[0]` 是整体包围盒，`_bounds[submesh_index + 1]` 是对应子网格包围盒，两个子网格应有三个 AABB。

`Scene::UpdateBounds` 将组件 `_transformed_aabbs` 调整为 Mesh `_bounds` 的长度，故组件也只有两个 AABB。
`SceneRenderPreparation::BuildScenePrimitives` 处理 `submesh_index == 1` 时访问 `_transformed_aabbs[2]`，触发 MSVC
`vector subscript out of range` 断言，随后进程以退出码 3 结束。

公开实例化调用本身可能先返回成功，崩溃发生在随后的实际渲染。因此客户端正在发出的茶几、建筑或查询调用只是连接中断的观察位置，
不是可靠的触发资产判断依据。

## Runtime and owning source

- Executable: `F:/AiluEngine/TestArtifacts/EditorContentAuthoring/20261201-m1/binaries/out/editor/bin/x64/debug/Editor.exe`。
- Engine: 同目录 `Engine_d.dll`；匹配 PDB 实际解析了源文件、行号和结构字段偏移。
- Editor build ID: `b863bec55e775a20f4ddba2bf3ee40b903c85ff33ff94dcc5d8266c400d7c4b4`。
- Engine build ID: `e5ea0209e85bc5659a7d197892cc4dc875bd69ff839fb314aa69ea6fd982eb24`。
- Source revision reported by binary: `b4f09f65af4571fefa3fd5502ea5b9673e08d3e9`, dirty=true。
- Owning checkout: `C:/Users/BoomBac/.codex/worktrees/editor-content-authoring/AiluEngine`，不是当前主 checkout 的新构建。

源码位置（相对于 owning checkout）：

- `Engine/Src/Render/SceneRenderPreparation.cpp:242-245`：Primitive 构造中的无检查下标访问；PDB 返回聚合表达式起始行 242，数组访问在 245。
- `Engine/Src/Scene/Scene.cpp:1067-1069`：把组件 AABB 长度调整为 Mesh bounds 长度。
- `Engine/Src/Framework/Parser/FbxParser.cpp:1472-1506`：静态 Mesh 顶点去重；只在新顶点分支累积子网格 AABB，复用顶点分支仅写索引。
- `Engine/Src/Framework/Parser/FbxParser.cpp:1514-1540`：按 AABB map 输出 bounds，另按非空 indices 输出 submeshes，二者可能不一致。

源代码中的缺陷机制：顶点去重跨材质/子网格复用顶点，但 AABB 更新依赖“是否新建顶点”。当某个非空子网格只复用已有顶点时，
它有 indices，却没有对应 AABB。渲染端又直接假定数量和次序始终正确。运行时数据和单资产复现与此机制吻合。

## Evidence

证据根：`F:/AiluEngine/TestArtifacts/warm_living_room_20261203/`。

| Check | Result |
| --- | --- |
| 40 个已有 Mesh 后添加 12 个空实体 | 成功，排除 45 个实体上限猜测 |
| 再添加 12 个引擎 basic.cube | 成功，64 实体、52 个 Mesh |
| 原 tableCoffee 单独实例化 | 成功，不能认定茶几损坏 |
| 精确重放沙发、地毯等顺序 | 两次捕获同一 AABB 越界栈；出错 renderable index=43，submesh_index=1，对应地毯 |
| 空场景只实例化原 rugRectangle | 实例化返回成功，随后渲染断言；出错 entity_index=0 |
| 从 I: 原始 FBX 全新导入到新目录，再在空场景实例化 | 同一断言，排除原场景和旧资产文档历史 |
| 串行渲染且关闭 graphics jobs 的独立配置 | 仍可复现，关闭这些选项不能修复 |

原始文件：

- `debug_events.jsonl`：断言文本、异常栈、局部变量及只读目标内存片段，含 fresh-import 复现。
- `crash_analysis.json`：原地毯单实体复现的离线 PDB 字段解析，Mesh bounds=2、component AABB=2、submesh_index=1、entity_index=0。
- `calls.jsonl`：所有已返回的公开 RPC 及响应。
- `requests.jsonl`、`transport_failures.jsonl`：后期添加的调用前记录与连接中断记录。
- `repro_attempts.jsonl`：空实体和引擎立方体对照调用。
- `editor_profile/EngineConfig.json`：独立串行诊断配置；未更改用户全局 EngineConfig。

PDB 字段偏移：StaticMeshComponent `_transformed_aabbs`=120；Mesh `_bounds`=368、`_submeshes`=336。
原地毯和 freshly imported 地毯内存片段的 bounds 区间长度均为 48 字节，即两个 24 字节 AABB。
fresh-import 的 submesh 存储区间为 112 字节，`Mesh::Submesh` 为 56 字节（32 字节 indices vector + 24 字节 AABB），即两个子网格。
第 2 个子网格访问 AABB 索引 2，长度只有 2，直接越界。

## Reproduction

仅在独立诊断环境运行；以下步骤会复现并终止 Editor，不用于继续美术搭建。

1. 以原二进制、工程和 `--automation-grant=all` 启动；`debug_editor.py` 可记录 OutputDebugString 和 PDB 栈，不修改目标内存。
2. 执行 `node Tools/SceneRecipes/warm_living_room/repro_rug.mjs`，创建独立空诊断场景，再实例化原地毯。
3. 或执行 `repro_fresh_import.mjs`，从原 FBX 导入到唯一新目录并在独立空场景实例化。
4. 检查 `debug_events.jsonl` 中的 `assert_stack`、`frame_locals` 和 `exited`。

## Suggested repair, not implemented

1. 在导入器按最终非空子网格的 indices 计算 AABB；不把 AABB 累积放在顶点去重的新建分支。保证压缩后子网格和 bounds 顺序一致。
2. 导入/加载时校验 `bounds.size() == submesh_count + 1`。渲染入口也应验证组件 AABB 一致性，不能让坏数据成为 STL 下标断言。
3. 修改导入器后处理 importer/DDC 版本与重导入；仅保护渲染端不等于修复错误资产。
4. 增加多个材质共享顶点、且某一非空子网格没有独有顶点的回归 fixture，覆盖导入、保存重载和真实渲染。

用户当前约束禁止修改引擎，因此上述修复未执行。若后续恢复纯场景创作，可以暂时避开该地毯 Mesh，使用现有几何和材质替代；尚未实施。

## Preserved state and limitations

- 保存的客厅检查点仍为 40 个建筑实体，路径 `project://AI Content/SunroomStories/SunroomStories.almap`。
- 家具库导入资产、12 个专属材质、脚本与日志保留。完整场景和首次完整截图尚未完成。
- 本轮诊断结束时复现 Editor 已退出；没有继续自动重启或恢复美术搭建。
- 最初全目录 combined 导入中断没有调试栈，不能将其归为同一原因。
- 一次可选离线汇总重跑因自动审批服务 403 Forbidden 未执行；此前的 PDB 解析与后续只读原始数据核对均已提供必要证据。
