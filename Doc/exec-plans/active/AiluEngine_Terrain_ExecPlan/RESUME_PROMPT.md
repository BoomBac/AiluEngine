# Terrain 续接提示词

选择需要的代码块发送到后续会话。整理本文件本身不授权M3，当前仍是M2 PASS / STOP。

## 仅核对交接状态

```text
在 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 核对 Terrain 交接状态。
先读 Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/{HANDOFF.md,README.md,progress.md,m2-validation.md}，再核对实际 Git 和必要 receipt。
M2源码检查点为 dbd8130930e87b7ce971f1eee41a56a5da22db0b，后续documentation-only提交应保留。
M2为PASS/STOP，M3–M6未开始。仅报告状态与真实漂移；不启动下一阶段，不编译，不启动程序，不改写M2封存目录。
```

## 明确开始 M3，并在本阶段验收后停止

```text
继续在独立工作树 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 推进 Terrain M3，减少中间编译，完成本阶段验收后停止。

先读 AGENTS.md，以及 Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan 的 HANDOFF.md、README.md、progress.md、m3-authoring-editor.md。
M2源码检查点是 dbd8130930e87b7ce971f1eee41a56a5da22db0b；保留后续交接文档提交，以实际当前HEAD继续，不reset丢文档。
M1/M2已PASS，M3尚未开始。本指令只授权M3，不提前实现M4–M6，不自动同步asset-system-streaming的新提交或未提交变化。

先核对工作树、HEAD、ownership与本地dirty。已有CMakePresets.json修改和CMakeUserPresets.json是隔离配置，不覆盖、不提交。
当前presets及AHT/plugin bin junction仍指向M2产物目录，禁止直接用它们构建；先将新阶段build/binaries/player/install、TEMP/TMP、
AHT/plugin输出转到新的 F:/AiluEngine/TestArtifacts/Terrain/M3/<fresh-run>/，保全M2的全部封存文件。
Editor插件需使用manifest与library位于同一canonical root的合规运行布局，按HANDOFF核对恢复记录；不得放宽containment检查。

按 Doc/architecture/index.md 只读相关架构并核对源码。新增Editor UI前必须读ui-design-system.md、ui-layout.md和editor-theme-visual-validation.md。
依据当前M3文件落实完整范围/验收，不从旧聊天猜接口；将当前状态、决定、发现、证据与下一步持续写入progress。
保持CPU immutable snapshot权威，沿用AssetEditor/Registry与现有命令/Undo架构；明确持久化、失败回滚、派生revision/epoch和主/render线程边界。
不要用原地修改published TerrainData实现编辑，也不将GPU/碰撞ready与CPU发布混为一谈。

可以按不重叠ownership使用子代理，先冻结共享接口。尽量合并关联修改后一次编译，只用cmake --build --preset build-debug。
先最小充分CPU/业务检查，再Debug，阶段需要的原生UI/图像验证使用ailu-render-frame-validation skill；所有产物写新F目录。
保持真实MT/jobs/async PSO策略，不靠关闭它们签收；capture transport、数值/图像分析、原生输入和实际视觉验收分别记录。
M2已通过的未受影响检查不无故重跑；有新变化、失败或未决风险时做必要回归，证据身份要准确。

完成M3实现、全部本阶段验收、相关architecture/progress更新、diff检查与本地检查点；然后STOP M3，不进入M4、不推送。
如果阶段硬性验收未过，明确记录原因并继续在M3内解决，不把失败转成PASS或后续TODO。
默认禁止图片生成；需要视觉证据时使用真实Editor/Player capture，不用占位图或静态覆盖层模拟完成。
```
