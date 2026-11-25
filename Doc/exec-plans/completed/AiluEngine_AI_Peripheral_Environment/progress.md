# Progress

## Current Milestone

E0–E2 COMPLETE；仅环境准备。

## Progress

- [x] 检查现有 presets、CMake 输出、AHT、SDK、项目和 Session 路径。
- [x] E0 归档审计结论。
- [x] E1 脚本实现及最小检查。
- [x] E2 两个真实 Worktree 验证及报告。

## Decision Log

- 固定 HEAD，不把主工作树未提交源码放入共同基线。
- 使用独立环境目录；不覆盖 F:/AiluEngine/build 或 artifacts。
- AHT 保留 Worktree 内原有目录布局，避免破坏向上六层定位源码的逻辑。
- 第三方快照使用新目录 ACL 只读，原 SDK ACL 不变；允许读取 OneDrive cloud reparse 输入，拒绝路径别名。
- 每任务禁用 MSBuild 节点及 C# compiler server 复用；MCP 使用已安装引用包离线恢复。
- 清理先保存完整哈希归档和恢复点，保留构建产物及分支；不自动 prune 其他 Worktree。

## Surprises & Discoveries

- 根 presets 使用共享绝对路径，不能直接在 Worktree 使用。
- AHT 与两个 Editor 插件产物落在源码树，需要独立物理 checkout。
- CMakeUserPresets 不能用重复 preset 名覆盖项目 preset，需要任务本地的隐藏上游 preset bridge。
- Doc/exec-plans/TEMPLATE.md 当前不存在；按 AGENTS 要求的字段建立拆分式记录。
- Git for Windows 可能先注销 Worktree 再删除失败；已加入归档核验后的原生 PowerShell 残留清理和 removing 状态恢复。
- .NET 首次网络 restore EOF，改为现有本机引用包 fallback；初始失败证据保留。
- 两轮间现有 dirty 的 RenderGraphTextureWindow.cpp / TaaGpuAcceptance.cpp 更新；各轮前后哈希分别一致，最终使用最新成功快照。
  本工具不写这两个主工作树路径，外部 writer 未归因，保留原样并记录差异。

## Validation

E1 parser / read-only SDK / GPU-Desktop contention / lock reacquire PASS。
证据：F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-env-20261124/e1-checks.json。
E2 两个真实 Worktree：configure、AHT/反射/CPU smoke 的 build-debug、46/0 CPU 检查、全部 target artifact 路径和文件写入隔离 PASS。
41 项隔离检查、9 项保护/实际清理检查 PASS；两个 MCP Server 离线编译 PASS。
1,728 个主工作树/既有产物保护文件与 2,437 个依赖快照文件哈希保持不变。
证据根下 validation-summary.json 汇总原始报告和最终状态；详细层级见 Scripts/Parallel/VALIDATION.md。

## Blockers

无。

## Next Step

环境交付。后续 S1–S7 须另行授权；不自动启动。

## Outcomes

环境验收 PASS；源码/产物/运行路径隔离已实际验证，GPU/Editor 原生输入、完整编译、真实 MCP/Cook 不冒充 PASS。
