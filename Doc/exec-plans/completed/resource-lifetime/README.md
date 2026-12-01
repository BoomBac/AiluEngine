# Resource Lifetime

## Purpose
为 Graphics Analyzer 增加编译后资源生命周期原生面板，为后续 memory planner 提供真实、只读的可视化基础。

## Scope
Compiler lifetime snapshot（纹理及 buffer）、版本合并统计、时间轴、访问标记、筛选排序、逻辑内存曲线、Inspector 与共享选择。

## Non-goals
不引入 HTML runtime、heap allocator、aliasing planner；不虚构 allocation size、alignment 或 residency。

## Architecture Constraints
Engine 拥有 graph，Editor 只保留不可变值快照。复用 compiler 生命周期及 GraphicsAnalyzerModel 的选择身份。
新增采集必须按需；关闭工具无新增持续热路径分配。Imported 不计 transient；versions 共享资源只统计一次。
原生 UI 使用 B1 Light/Dark 语义主题及可见范围裁剪；保留无关 dirty changes。测试产物仅写 F:/AiluEngine/TestArtifacts。

## Baseline
2026-11-30：Graphics Analyzer 已有 Events/Resources/Graph；snapshot 包含纹理与 pass access，无 buffer/lifetime DTO。
Compiler version lifetime 目前只在 output 设置 first、input 设置 last，须核实 write-only/imported 的端点。
工作区已有 allocator/render scratch 等并行修改，禁止覆盖。Doc/exec-plans/TEMPLATE.md 当前不存在，按仓库要求手工建目录。

## Target Outcome
可在真实编译顺序上查看所有 graph resources；内存数字明确为 estimated logical demand，不等同 pool、allocation 或 VRAM。

## Relevant Files
Engine/{Inc,Src}/Render/RenderGraph、ResourcePool；Editor/{Inc,Src}/Widgets/GraphicsAnalyzer*、ResourceLifetime*；Test。

## Milestones
1. M1 snapshot 与统计模型：真实 compiler 区间、描述、版本、按需采集；手工峰值与规模 CPU 验证。
2. M2 native UI 与协同：筛选/排序、时间轴/曲线/Inspector、共享选择；Debug build、原生验证。

## Milestone Overview
详见 m1-data.md、m2-panel.md；每阶段独立检查后推进。

## Global Rules
仅 build-debug；尽量合并构建。源码/构建/CPU tests/视觉/原生输入证据分开报告。

## Known Follow-ups
Physical Memory View 仅在未来有真实 allocation/heap/aliasing telemetry 后实现。

## Outcomes
M1 / M2 Accepted，已实现并验收原生面板。具体证据、限制和失败轮次处理见 progress.md / validation.md。

## Resume Protocol
读取本文件、progress.md、当前 milestone；检查 git diff 和当前源码。勿默认加载其他 milestone 或历史任务。
