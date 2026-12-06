# Terrain 续接提示词 — M3 PASS / STOP

M1/M2/M3已PASS；整理/读取本文件不授权下一阶段。

## 仅核对交接状态

```text
在 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 核对Terrain交接状态。
先读 AGENTS.md 与 Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/{HANDOFF.md,README.md,progress.md,m3-validation.md}。
核对实际HEAD/status和F:/AiluEngine/TestArtifacts/Terrain/M3/20261205-01/m3-final-acceptance.json的accepted_commit。
M3 PASS/STOP，M4–M6 NOT_STARTED。仅报告状态/漂移，不启动下一阶段，不编译、不运行、不push，不同步streaming。
保留CMakePresets.json modified与CMakeUserPresets.json untracked；当前输出仍指向M3封存根，不可直接构建覆盖。
插件真实源root已恢复且20hash验证；未来native必须重新准备完整canonical runtime root，不放宽containment。
```

推进M4必须新的明确用户指令。新授权后先fresh阶段产物根/ownership/presets与源码事实核对，再加载当前获授权milestone；不要复用本轮输出覆盖M3。
