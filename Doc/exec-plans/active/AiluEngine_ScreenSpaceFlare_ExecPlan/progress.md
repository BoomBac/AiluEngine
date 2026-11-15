# Progress — AiluEngine Screen Space Lens Flare

## Purpose
作为本任务包唯一的动态状态记录，支持 Context Compaction 与跨 Agent 恢复，不承载长篇算法说明。

## Scope / Non-goals / Architecture Constraints
见 [README.md](README.md)；本文件只更新进度与决策，不放 shader 实现。Agent 不修改开发者所有 VS/PS 光学算法。

## Baseline
- GitHub 当前确认过 `PostprocessStack`、`BloomPass`、`ToneMappingPass`、`PostprocessSettings`、`bloom.hlsl`。
- 尚未在用户本机编译 / 运行本任务包；无实际 GPU 验证。
- 默认 Flare `_enabled=false`；不更改无阈值 Bloom。

## Target Outcome
完成 README 所述四个独立可验收 Milestone，最终保持现有后处理链兼容，并拥有可调试的高质量屏幕空间 Flare。

## Relevant Files
仅加载 README 中的入口索引与当前 Milestone 文件；真实变更后在本节补充实际修改文件。

## Milestones

| ID | 状态 | 算法所有者 | 交付结果 |
|---|---|---|---|
| M1 | NOT STARTED | N/A；Agent 只做空桩 | RG / 参数 / 插件式集成 |
| M2 | BLOCKED_BY_M1 | 开发者 | Ghost / Warped / 色散 |
| M3 | BLOCKED_BY_M2 | 开发者 | Streak |
| M4 | BLOCKED_BY_M3 | 开发者 | Bokeh / 质量封板 |

## Current Milestone
`M1 — Pipeline Scaffold`。对应文档：[m1-framework.md](m1-framework.md)。**Next Step：核对当前分支与编译环境，按 M1 增加最小结构，Shader 只放黑输出与 passthrough 空桩。**

## Progress
- [ ] M1：记录当前源码 Commit 和 baseline 截图 / 命令。
- [ ] M1：设置结构与反射/序列化正常。
- [ ] M1：RenderGraph 节点和资源读写匹配。
- [ ] M1：Shader 空桩编译、开启与关闭零视觉回归。
- [ ] M1：Agent 验证记录并提交等待用户验收。
- [ ] M2：开发者手写 Prefilter、Ghost、Warped、Chromatic，完成验收。
- [ ] M3：Agent 仅接 Streak 链；开发者完成滤波与验收。
- [ ] M4：Agent 仅接 Bokeh 链；开发者完成卷积与整体验收。

## Decision Log
- 2026-11-13：采用 `独立 Flare Prefilter → Features → 可选 Streak/Bokeh → HDR Composite`，不主动改现有 Bloom 算法。
- 2026-11-13：M1 不预先加入光学 Baker、镜头追踪、CPU 光源检测。
- 2026-11-13：Agent 负责框架，开发者负责全部 VS/PS 数学与画质。

## Surprises & Discoveries
- 源码里 Bloom Pyramid 是**多个独立 RG 资源**，并且 Upsample 会回写较细层；不适合默认视为支持 `SampleLevel` 的单纹理 Mip 链。
- 后处理支持 per-camera pre-exposure，Flare Soft Threshold 必须显式指定亮度域，不能在曝光前后随意使用相同数值。
- 当前 `PostprocessStack` 将 Bloom 结果视为 HDR Color 输入 ToneMapping；若把此结果拿来提取 Flare 会可能产生二次光晕。

## Validation
**未执行。** 后续按 `日期 / Commit / 场景 / Bloom开关 / Flare开关 / 曝光模式 / 分辨率 / 预期 / 实测 / PASS|FAIL` 记录。

## Blockers
- 暂无确认的阻塞；未执行实际构建，可能有分支/API 差异。

## Known Follow-ups
- 未来可在视觉质量确定后再讨论 Bloom Downsample 共享；禁止为本阶段先行优化。
- 可研究 Spectral LUT、离轴畸变，但本任务包不实现物理光学 Profile。

## Outcomes
- 计划已创建；代码尚未修改。

## Resume Protocol
`README` → `progress` → 当前 `mX` → `git status/diff` → 检查用户 Shader 区域 → 只执行当前阶段的 Next Step。阶段验证未通过，不更新下个 Milestone 为 ACTIVE。
