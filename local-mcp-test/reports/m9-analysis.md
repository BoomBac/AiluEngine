# M9 云端 Blender glTF/GLB 上传与导入验收报告

日期：2026-12-19

## 1. 实现摘要

为 Dot 云端 Blender 素材准备闭环补全本地 MCP 桥接能力，并让 Editor 自动化导入端点对齐引擎已有的 GLB 导入能力：

- `Engine/Src/Framework/Parser/GltfParser.cpp` / `Engine/Inc/Framework/Parser/GltfParser.h`：
  - 新增 `GltfParser::ReadJsonDocument`：自动识别 `.gltf` JSON 与 GLB 2.0 容器（校验 magic `glTF`、版本 2、总长度与 JSON chunk 边界，JSON chunk 上限 16 MiB，GLB 单文件上限 64 MiB，拒绝 NUL）。
  - `ValidateImportBudget` 复用该函数校验 `.gltf` 与 `.glb` 的场景/节点/accessor 预算，并可同时返回已读取的 JSON 文本。
- `Editor/Src/Automation/AutomationContentService.cpp`（`asset.import_mesh`）：
  - 源路径扩展名接受 `.gltf` 或 `.glb`；
  - `.glb` 源上限 64 MiB，`.gltf` 保持 16 MiB；继续使用现有 `AssetEditor::Import`、依赖预算与输出注册；
  - GLB 允许内置 buffer（无 `uri`，仍校验 `byteLength` 预算）与 `bufferView` 内嵌 image；外部依赖、扩展、数组预算规则保持一致。
- `local-mcp-test/ailu_bridge.py`：
  - 新增 `ailu_upload_begin`、`ailu_upload_chunk`、`ailu_upload_finish`、`ailu_upload_cleanup`、`ailu_asset_import_gltf` 5 个工具，仅在 `MCP_AILU_ALLOW_ASSET_WRITE=1` 时注册；
  - 上传清单严格要求恰好一个模型文件（`.gltf` 或 `.glb`），允许 `.bin/.png/.jpg/.jpeg/.json` 依赖；最多 80 文件、总 128 MiB、单文件 64 MiB、`.gltf` 16 MiB；拒绝路径穿越/反斜杠/绝对路径/保留设备名/重复文件名；
  - Staging 固定位于 `<project>/<asset_directory>/Staging/<upload_id>/`（`project://Staging/<upload_id>/...`）；分块串行 offset 校验，单块上限 192 KiB 并按 `MCP_MAX_BODY_BYTES` 自适应；finish 校验完整字节数与 SHA-256；
  - `ailu_asset_import_gltf` 校验来源必须是 `project://Staging/<upload_id>/.../*.gltf` 或 `*.glb`，拒绝目标进入 Staging/已存在/越界路径，自动创建缺失的父目录，调用现有 Editor Automation `asset.import_mesh`；
  - 新工具写入/清理受多角色写权限约束（observer 拒绝）并纳入审计；返回路径只含 `project://` URI。
- `local-mcp-test/start.ps1`：
  - 新增 `-AllowAiluAssetWrite`；将 `MCP_AILU_ALLOW_ASSET_WRITE` 传入子进程并在结束后恢复/清理。
- `local-mcp-test/tests/m9_blender_asset_test.py` 与 `test_m9.ps1`：
  - 本地 Blender 5.0.1 headless 生成真实 glTF Separate（Mesh + Material + 外部 PNG 贴图）与自包含 GLB（Mesh + Material）夹具，完成完整上传/导入/放置/抓图/清理验收。

## 2. 本地验收结果（PASS）

命令：

```powershell
.\test_m9.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe -BlenderExe D:\blender5.0\blender.exe
```

报告：`reports/m9-blender-asset-local.json`（`status=PASS`）

- **门禁关闭**：`MCP_AILU_ALLOW_ASSET_WRITE` 未开启时工具集仍为 42 个，5 个资产工具不注册。
- **门禁开启**：工具集为 47 个；5 个新工具 Schema/输出 Schema/annotations 校验通过。
- **负向清单校验**：路径穿越、非法扩展名、两个 `.gltf`、同时包含 `.gltf` 与 `.glb`、非法 SHA-256、超限 gltf 大小、重复文件名共 7 类均准确拒绝。
- **glTF 上传**：开始上传返回 `source_path=project://Staging/<upload_id>/crate.gltf`、`max_chunk_bytes=196608`；错误 offset 返回 `upload_offset_mismatch`；3 个分块原始文件上传并 finish 通过。
- **哈希与清理**：错误 SHA-256 的上传在 finish 被 `upload_hash_mismatch` 拒绝；`ailu_upload_cleanup` 成功删除 staging 目录。
- **导入负向校验**：非 Staging 的 `.gltf` 源、非 Staging 的 `.glb` 源、Staging 内目标、路径穿越目标、已存在目标 `project://Scenes` 共 5 类均拒绝。
- **glTF Separate 导入**：`ailu_asset_import_gltf` 成功导入为 3 个输出：
  - `Ailu.Render.Mesh`：`project://Imported/M9_Crate/M9_Crate.alasset`（GUID `3a5d0352-d45b-484e-9343-1c853726bcbf`）
  - `Ailu.Render.Material`：`project://Imported/M9_Crate/MAT_M9_CrateWoodTextured.alasset`（GUID `e0acea51-f227-4332-b908-72e838125a55`）
  - `Ailu.Render.Texture2D`：`project://Imported/M9_Crate/wood.alasset`（GUID `64acc8d7-4c31-40b6-b73b-d1e23d02594d`）
  - 资产查询 `path_prefix=project://Imported/M9_Crate` 返回 3 条；重复导入同一目的目录被拒绝。
- **GLB 上传与导入**：单一 `crate.glb` 上传（1 分块）后返回 `source_path=project://Staging/<upload_id>/crate.glb`；导入 `project://Imported/M9_CrateGlb` 成功并返回 2 个输出：
  - `Ailu.Render.Mesh`：`project://Imported/M9_CrateGlb/M9_CrateGlb.alasset`（GUID `c956da9d-cd47-48f1-b2f9-e424172c336d`）
  - `Ailu.Render.Material`：`project://Imported/M9_CrateGlb/MAT_M9_CrateGlbWood.alasset`（GUID `93fc218f-1dab-49db-ab25-92a9625282f8`）
  - 资产查询返回 2 条；重复导入同一目的目录被拒绝。
- **场景可用性**：glTF Mesh 与 GLB Mesh 同时放入场景事务（含灯光/天空），`ailu_inspect_entity` 分别包含导入 Mesh/Material GUID；抓图生成 640×360 PNG（136900 bytes，两个箱体均可见且渲染正常），场景文件 SHA-256 前后一致。
- **清理**：两个上传的 `project://Staging/<upload_id>` 均已删除；导入资产保留在 `Assets/Imported/M9_Crate/` 与 `Assets/Imported/M9_CrateGlb/`；停止服务后 runtime 清理。
- **安全**：服务端日志与报告无 Token、Bearer、Pipe 路径、本机绝对路径泄露。

## 3. 回归

- `cmake --build --preset build-debug` 通过（Engine、Editor 及默认目标）；
- `test_m6.ps1` 在最终代码上 PASS（默认工具集 42 个、L0/L1/L2/Undo/冲突/场景文件不变）；
- `test_m8.ps1` 在最终代码上 PASS（多角色、租约、TTL、Undo 归属、审计、清理）；
- `python -m py_compile ailu_bridge.py server.py tests/m9_blender_asset_test.py` 与 `start.ps1` PowerShell 语法解析通过。

## 4. 边界与 Notes

- 引擎 `GltfParser`（cgltf）与 `AssetEditor::Import` 原本支持 `.glb`；本次为 `asset.import_mesh` 补齐了 GLB 容器预检（JSON chunk 与预算）与内嵌 buffer/image 条目校验，使自动化入口不再拒绝 GLB。
- `asset.import_mesh` 支持 glTF 2.0 `.gltf` 与 `.glb`：要求 `extensionsUsed`/`extensionsRequired` 为空；`.gltf` 依赖必须为项目内相对路径、文件名唯一，贴图使用外部图片文件；`.glb` 单文件内嵌 buffer 与材质。GLB 中内嵌 `image.bufferView` 贴图当前由 `GltfParser::ResolveTexturePath` 仅告警、不导出为独立 Texture 资产，需要完整外部贴图资产链路时使用 glTF Separate（外部 PNG/JPG）。
- 目标目录父目录若不存在会由桥接层在 project asset 根内安全创建；目的目录本身必须不存在，防止覆盖已有资产。
- 导入同步执行并受 Named Pipe 20s/默认 HTTP 30s 超时约束；大资产建议先按模块拆分，每次导入保持预算内。
- 当前仍不暴露 `scene.save`；场景编辑完成后仍需人工保存。
