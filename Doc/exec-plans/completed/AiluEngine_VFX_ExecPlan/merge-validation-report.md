# VFX M1–M3 主干集成验证（2026-12-04）

## Scope

将已验收的 M1–M3 VFX 任务差异集成到本地主干，不进入 M4/M5，不推送远端。
原工作树的无关 dirty baseline 不作为 VFX 提交内容。

## Integration

- 主干基线：`c1d7e972968223e8579588aece5d51871b91c37a`。
- 原 VFX HEAD：`0ea5818bdf559c62a5545e2455f509ec3288d8da`。
- 从原始 dirty baseline 到 M3 已验收 tree 提取任务差异，三方应用到主干；未整体提交原工作树。
- 主干已迁移 Editor 生命周期；VFX 创建、更新、渲染、Registry 注册和关闭接入当前
  `Editor/Src/Launcher/EditorAppProjectHandoff.cpp`。CLI 同时保留主干的 submission-profile 互斥条件。
- `ShutdownEditorServices` 先解绑入口、关闭多线程渲染并等待 GPU，再关闭 preview service。
- 源码审查未发现阻断问题。正常 code generation 没有产生额外差异；未手改 generated 文件。

## Validation

全部验证子进程隐藏／后台运行；Editor 使用 offscreen 和私有配置／工作目录，没有关闭用户 Editor。
独立构建目录：`E:/AiluEngineIsolated/vfx-main-integration`，机器专用 CMake preset 修改不入库。

| Gate | Result |
|---|---|
| Debug 构建 | PASS：Engine、Editor、Player 和全部 8 个 VFX smoke targets；一次集中构建 |
| CPU | PASS：Codec、Simulation、Authoring、RenderData、Scene、RuntimeAutomation 共 6 项 |
| 原始 GPU 像素 | PASS：17 captures，3 blend modes、HDR、flipbook、soft/depth、per-view；native errors 0 |
| 完整渲染管线 | PASS：3 views、TAA/Bloom、3 memory cycles；native errors 0 |
| Editor RPC | PASS_RPC_AND_REAL_IMAGES：8 张真实 PNG、回放／修复检查、ReadOnly 权限拒绝；正常退出 0 |
| Native 生命周期 | PASS：投影创建／调整、真实 in-flight 取消及 service/root/session 销毁；正常退出 0 |

自动化渲染检查不代表人工艺术验收、性能验收或外部 MCP 客户端验收。M3 原始完整证据仍见 `m3-validation-report.md`。

## Evidence and preservation

- 合并与构建证据：`F:/AiluEngine/TestArtifacts/VFX/MergeToMaster-20261204/`。
- 本轮运行证据：`F:/AiluEngine/TestArtifacts/VFX/M3-20261204/merge-main-{runtime,gpu,rpc,lifecycle}-01/`。
- `before.json` 保存主干 13 项和原 VFX 工作树 620 项既有改动的状态／指纹；`vfx-only.patch` 为任务差异。
- `merge-result.json` 记录实际提交、主干/VFX refs、快进结果和逐文件保护检查。
- 集成工作树：`F:/AiluEngine/Worktrees/vfx-main-integration`。
- 原工作树 `F:/AiluEngine/Worktrees/vfx-m1` 保留 dirty baseline；为使 VFX 分支指向已验证提交，
  合并过程将原工作树保留在 `codex/vfx-m1-preserved-before-main-20261204`，VFX 分支使用集成工作树。

## Next step

停在 M3。只有后续明确继续实现时才开始 M4；先核对实际 worktree/ref、README、progress 和 M4 文件。
