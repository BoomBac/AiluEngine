# Codebase hygiene cleanup

## Purpose
落实 `Codebase_Hygiene_Audit.md` 已确认的 P0/P1 修复与清理，减少维护噪声、修复基础缺陷，并隔离生产与验收代码。

## Scope
基础字符串/哈希/JSON/资产 helper；核实后删除死文件和接口；DX12/Render 瘦身；Editor 自动化边界与原生 UI helper/主题收敛。

## Non-goals
审计 P2 的 Render/RHI 描述符终局迁移、资产枚举/Shader 拼写协同迁移、大型类拆分属于独立专项，不在本次变更中执行。
不删除第三方源码；不改变资产 schema；不删除明确保留的 AudioEventDocument、Surfel 旧字段、活跃 ImGui 调试窗口与外部协议兼容。

## Architecture Constraints
源码是事实依据。保留 runtime ownership、GPU fence 和线程边界；Engine 不依赖 Editor，生产代码不反向包含 Test。
反射输出通过正常生成流程更新。RHI/Types 保持 SDK/Framework-free。摘要字节、有效序列化格式和活跃测试 CLI 保持兼容。

## Baseline
2026-12-02，在 master 提交全部既有修改：`0ea5818b`，341 files changed。提交后工作区干净。
审计仅提供静态证据，本次删除/迁移均须再次核实调用关系。

## Target Outcome
本轮主要 P0/P1 项完成可验证的修复；集中构建通过并运行针对性回归；明确区分静态检查、构建、自动化和视觉验收结果。

## Relevant Files
审计：`Codebase_Hygiene_Audit.md`；架构入口：`Doc/architecture/index.md`。
主要实现目录：Engine/{Inc,Src}/{Framework,Assets,BuildPipeline,Objects,RHI,Render}，Editor/{Inc,Src}，Test，各目标 CMakeLists。

## Milestones
1. M0 基线与范围核实：已完成。基线提交、审计保留项与专项边界明确。
2. M1 实现与静态集成：见 `m1-cleanup.md`。并行子任务按文件 owner 分工，集中完成，不做中间构建。
3. M2 集中构建与回归：见 `m2-validation.md`。只有 M1 静态集成通过后进入。

## Global Rules
直接在 master 修改；不推送。代码遵循仓库风格及 160 列。仅 `cmake --build --preset build-debug`。
测试产物使用 `F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-01/`。不要覆盖其他任务产物。

## Known Follow-ups
P2-1、P2-2、P2-3 需专项 ExecPlan 与独立验收。其余候选和真实验证限制列于 validation.md；未声明穷尽全部审计建议。

## Resume Protocol
读取本 README、progress.md、当前 milestone；检查 git status/diff 与代理交接。不要从聊天推断完成状态，不重复全库构建。

## Outcome record
本轮已完成并归档；参见 [验证与覆盖](validation.md)。
