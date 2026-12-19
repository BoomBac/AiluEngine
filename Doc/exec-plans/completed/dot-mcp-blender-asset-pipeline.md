# Dot MCP 云端 Blender 资产导入能力

## Purpose
补全本地 MCP 桥接能力，使 Dot 云端 Blender 可将生成的 glTF 2.0 资产（`.gltf` 含外部 buffer/贴图，或自包含 `.glb`）分块上传到本地工程受控 Staging 目录，并通过现有 Editor Automation `asset.import_mesh` 导入为 AiluEngine 项目资产，供场景构建/抓图迭代使用。

## Scope
- `local-mcp-test/ailu_bridge.py`：新增受 `MCP_AILU_ALLOW_ASSET_WRITE=1` 门禁的 Staging 上传、清理与 glTF/GLB 导入工具；
- `local-mcp-test/start.ps1`：新增 `-AllowAiluAssetWrite` 与 `MCP_AILU_ALLOW_ASSET_WRITE` 环境传递/恢复；
- `Engine/Src/Framework/Parser/GltfParser.cpp`、`Editor/Src/Automation/AutomationContentService.cpp`：为 `asset.import_mesh` 与导入预算预检补齐 `.glb` 容器支持；
- 本地验收测试：使用本地 Blender 生成真实 glTF Separate 与 GLB 夹具，验证上传、路径/大小/SHA-256/门禁、导入与场景放置、无泄漏与清理；
- 文档：README、架构文档与验收报告。

## Non-goals
- 不开放任意文件系统读写、任意 shell 或本地 Blender 写脚本；
- 不修改 M5 Blender 只读工具语义；
- 不实现 `scene.save`、`asset.delete`、`asset.write_script` 或任意资产覆盖。

## Architecture constraints
- 复用 Editor 现有 `asset.import_mesh` 与引擎 `GltfParser`/`AssetEditor::Import`（支持 glTF 2.0 `.gltf` 与 `.glb`、无扩展、项目内相对依赖与已有限额），不在 Python 侧重写导入器；
- Staging 固定位于 `<project>/<asset_directory>/Staging/<upload_id>/`，路径严格校验，禁止 `..`、绝对路径、反斜杠、设备名、重复文件名与越界；
- 分块大小按 `MCP_MAX_BODY_BYTES` 自适应，单块上限 192 KiB，总预算对齐引擎导入限额（总 128 MiB、单文件 64 MiB、gltf 16 MiB、glb 64 MiB、最多 80 文件）；
- 新工具仅在 `MCP_AILU_ALLOW_ASSET_WRITE=1` 时注册，默认工具集保持 M6–M8 验收基线不变；
- 所有错误与审计遵循现有脱敏和角色权限约定。

## Milestones
### M1 实现与本地验收
- [x] 实现 bridge 上传/导入工具（`ailu_upload_begin`、`ailu_upload_chunk`、`ailu_upload_finish`、`ailu_upload_cleanup`、`ailu_asset_import_gltf`）
- [x] 更新 `start.ps1` 开关与 README / `reports/m9-analysis.md`
- [x] 本地 Blender 5.0.1 真实 glTF Separate（含材质与外部 PNG 贴图）与 GLB（含材质）完整上传→导入→资产查询→实体放置→抓图→清理闭环
- [x] 验证门禁关闭 42 工具不变、门禁开启 47 工具；验证路径穿越、哈希不符、重复名、超限、缺失/错误 offset、双模型清单、重复目的目录等负向行为
- [x] 回归 `test_m6.ps1`、`test_m8.ps1`、`cmake --build --preset build-debug`、Python 编译与 PowerShell 语法解析

## Progress
- [x] 实现 bridge 上传/导入工具
- [x] 为 `asset.import_mesh` 与 `GltfParser::ValidateImportBudget` 补齐 GLB 容器预检与内嵌资源校验
- [x] 更新 start.ps1 与文档
- [x] 编写并运行本地 M9 验收测试
- [x] 回归 M6/M8 工具集及语法/构建检查

## Decision Log
- Staging 使用项目资产目录下的 `Staging/<upload_id>`，使 `project://Staging/...` 可同时被仓库路径校验与 Editor `ResolveWritablePath` 使用；
- 上传/导入默认关闭，按需通过 `-AllowAiluAssetWrite` 显式开启；
- 导入仅允许 `project://Staging/.../*.gltf` 或 `*.glb` 作为源，目的目录不可覆盖已有资产；缺失的父目录由桥接层在项目资产根内安全创建；
- 上传清单强制 SHA-256 声明与 finish 校验，分块大小按 `MCP_MAX_BODY_BYTES` 自适应；
- 引擎 `GltfParser`/cgltf 已支持 GLB 几何与材质导入，因此 `asset.import_mesh` 扩展为接受 `.gltf` 与 `.glb`，并新增 `GltfParser::ReadJsonDocument` 从 GLB 容器提取并校验 JSON chunk（≤16 MiB，GLB 单文件 ≤64 MiB）；
- GLB 内嵌 `image.bufferView` 贴图暂由现有解析器告警跳过，完整外部贴图资产链路使用 glTF Separate。

## Surprises & Discoveries
- 本地 test harness 若由 PowerShell 7 启动 Python 再调用 `powershell.exe`，继承的 `PSModulePath` 可能让 Windows PowerShell 5.1 无法自动加载 `Set-Acl`；M9 测试 `runPowershell` 显式设置 Windows PowerShell 模块路径解决，属测试环境问题而非产品缺陷。
- Blender 5.0.1 `GLTF_SEPARATE` 导出生成 `.gltf` + `.bin` + 外部 PNG，`GLB` 导出生成单一二进制 `.glb`；现有 `asset.import_mesh` 对 glTF 产出 Mesh/Material/Texture2D，对 GLB 产出 Mesh/Material 并可渲染。
- 现有 `GltfParser::ValidateImportBudget` 原先直接把整个文件当 JSON 解析，导致 GLB 预检失败；改为按容器 magic 提取 JSON chunk 后即可复用同一套场景/预算校验。

## Validation
- `cmake --build --preset build-debug` PASS（Engine/Editor 及默认目标）
- `.\test_m9.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe -BlenderExe D:\blender5.0\blender.exe`
  - 报告：`local-mcp-test/reports/m9-blender-asset-local.json`，`status=PASS`
  - 工具：门禁关闭 42 个、开启 47 个（新增 5 个）
  - glTF 导入输出：Mesh + Material + Texture2D；GLB 导入输出：Mesh + Material
  - 预览图：`F:\AiluEngine\TestArtifacts\dot-mcp-m9\local\m9-af52dc6f\m9-crates-preview.png`
  - 负向用例：7 类清单校验 + 2 类上传语义（offset/SHA）+ 5 类导入路径/覆盖拒绝均通过
  - 场景文件 SHA-256 前后一致，staging 清理成功，日志/报告无凭据/路径泄漏
- 回归：`test_m6.ps1` PASS、`test_m8.ps1` PASS；`py_compile` 与 PowerShell parser 校验通过。

## Outcomes
- 交付 `ailu_bridge.py` 5 个资产上传/导入工具、`start.ps1 -AllowAiluAssetWrite`、`GltfParser::ReadJsonDocument`/GLB 预检、`asset.import_mesh` GLB 支持、`tests/m9_blender_asset_test.py`、`test_m9.ps1`、`reports/m9-blender-asset-local.json`、`reports/m9-analysis.md`。
- 后续可按需补：GLB 内嵌贴图导出为独立 Texture 资产、`ailu_save_scene` 受控保存、Blender 导出规范/示例生成脚本、更大资产的异步导入任务；当前未开放 `scene.save`。
