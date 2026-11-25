# AI Peripheral Sprint 本地并行环境

## Purpose / Scope

准备 Windows PowerShell Worktree、构建、运行、缓存和独占测试环境，并用两个真实测试 Worktree 验收。

## Non-goals

不实现 S1–S7；不修改核心源码、共享构建规则或现有产物；不提交、合并或推送用户改动。

## Architecture Constraints

固定已提交的共同基线；保留主工作树 dirty changes；第三方共享输入只读；所有可写输出物理隔离。
AHT 依赖 exe 相对目录层数，保留每个 Worktree 内的 AiluHeadTool/bin/x64/debug；不移动生成源码。
GPU、Editor、Player 原生交互共用一个 OS 独占锁。清理必须检查边界、身份、dirty/untracked 文件和运行进程。

## Baseline

2026-11-24：HEAD `8cc61d39542de835ec6566fcfa91da7268eea0fd`；主工作树已有大量未提交改动。
Sprint 计划未提交，作为单独标明来源的文档快照提供，不混入源码基线。

## Target Outcome / Relevant Files

交付 `Scripts/Parallel/PeripheralWorkspace.ps1`、验证脚本及使用说明；源码入口检查包括根和各 target CMake、
AHT、EditorApp/EditorMain、Project、DerivedDataCache、CookPipeline、AutomationSession 和 AiluMcpServer。

## Milestones

| 阶段 | 内容 | 独立验收 |
|---|---|---|
| E0 | 路径与依赖审计 | 写入路径及冲突来源有源码依据 |
| E1 | 初始化、运行及管理脚本 | 语法、路径保护、生成配置和锁测试通过 |
| E2 | 两个真实 Worktree | 配置/编译/CPU 运行及交叉污染、互斥和安全清理验证 |

## Global Rules / Known Follow-ups

遵循 AGENTS.md。测试证据写入 F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint。
环境验收不代表 S1–S7 功能或 GPU/视觉验收；未托管进程仍须人工协调。

## Resume Protocol

读取本文件、progress.md、当前 milestone，检查新增脚本及 git diff；不要读取其他功能 milestone。

## Outcomes

环境 E0–E2 已完成。使用说明与逐项报告见 `Scripts/Parallel/README.md`、`Scripts/Parallel/VALIDATION.md`。
两个真实测试 Worktree 保留；功能任务仍未开始。本记录完成后移入 completed。
