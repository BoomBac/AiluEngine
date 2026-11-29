# S5 游戏模板品质提升

## Purpose / Scope / Non-goals

让七个 S5 模板从 Launcher 创建后即可作为可游玩、可读、可继续开发的完整游戏样例。保留 Empty 的空工程用途，沿用 Lua、正式项目资产和标准 Player。

## Architecture Constraints / Baseline

基线 d2d86802。源项目位于 Engine/Res/ProjTemplate。上一轮已能发布，但 FirstPerson 只有试验墙，另有默认面板、单色场地和单一机制等问题。原用户改动 Editor/dock_layout.json 独立保留。外部资源须记录可复用许可与出处。新增脚本接口复用已有运行时 owner。

## Target Outcome / Relevant Files

验收对照 UE 官方游戏模板的可编辑能力、首次试玩、关卡节奏、材质与视觉层次、输入与视听反馈。UI/RPG/展示类按照自身题材验收。覆盖 Engine/Res/ProjTemplate、Test/ProjectTemplatePlayerMatrix.py 和必要的 Lua 音效入口。

## Milestones / Known Follow-ups / Resume Protocol

各模板独立经过设计制作、正式发布与输入检查、截图评审及返修。见 [制作范围](m1-content.md)、[进度和关键修正](progress.md) 与 [最终验收](acceptance.md)。原始证据保存在 F:/AiluEngine/TestArtifacts/S5Quality/20261129-01。比较层级限定为游戏示例模板，逐项记录证实结果与差距。
