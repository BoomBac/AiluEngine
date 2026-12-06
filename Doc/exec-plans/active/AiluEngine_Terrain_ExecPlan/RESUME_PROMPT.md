# Terrain 续接提示词 — M3 PASS / STOP

M1/M2/M3已PASS，M4–M6未开始。选择与当前意图一致的一段发送给后续会话。
**整理、保存或阅读本文件不授权下一阶段；第二段仅在用户明确发送/确认用于执行时生效。**

## 1. 仅核对交接状态

```text
在独立工作树 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 核对Terrain交接状态。
先读 AGENTS.md 与 Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan 的 HANDOFF.md、README.md、progress.md、m3-validation.md。

M3接受源码检查点是 bd068a1c715a356d251d71c8493dbb49b70a3a21。
核对实际HEAD、分支、ownership与dirty，并核对 F:/AiluEngine/TestArtifacts/Terrain/M3/20261205-01/m3-final-acceptance.json 的accepted_commit。
实际HEAD可包含后续documentation-only提交，保留它们，不reset。不要将最新文档提交或二进制内的旧HEAD标记误作验收源码身份。

M3为PASS/STOP，M4–M6 NOT_STARTED。仅报告状态与真实漂移，不启动下一阶段，不编译、不运行、不push，不同步streaming。
保留CMakePresets.json modified与CMakeUserPresets.json untracked；当前presets、AHT/plugin bin junction仍指向已封存M3目录，不可直接构建覆盖。
插件真实源root已恢复且20hash验证；完整canonical运行布局及证据身份见HANDOFF，不放宽containment。
```

## 2. 明确启动 M4，并在本阶段验收后停止

```text
继续在独立工作树 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 推进 Terrain M4，减少中间编译，完成本阶段全部验收后停止。

先读 AGENTS.md，以及 Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan 的 HANDOFF.md、README.md、progress.md、m4-ai-authoring.md。
M3接受源码检查点是 bd068a1c715a356d251d71c8493dbb49b70a3a21；保留后续交接文档提交，以实际当前HEAD继续，不reset丢文档。
M1/M2/M3已PASS，M4尚未开始。本指令只授权M4，不提前实现M5/M6，不自动同步asset-system-streaming的新提交或未提交变化。

先核对工作树、HEAD/祖先关系、ownership与本地dirty。已有CMakePresets.json修改和CMakeUserPresets.json是隔离配置，保留、不提交。
当前presets及AHT/plugin bin junction仍指向M3封存产物目录，禁止直接用它们配置、构建或运行；先将新阶段build/binaries/player/install、TEMP/TMP、
AHT/plugin输出转到新的 F:/AiluEngine/TestArtifacts/Terrain/M4/<fresh-run>/，只迁移必要隔离路径，保全M1–M3全部封存文件。
Editor插件使用manifest与library同一canonical root的合规运行布局。按HANDOFF及M3 baseline/plugin-runtime-layout-restored-final.json核对恢复记录，
保留原plugin源目录和tracked hashes，记录临时布局与最终恢复，不得放宽containment。
冻结exe仍可能加载source-side plugin输出，构建前确认无owned Editor占用，不并行重链接这些输出。

按 Doc/architecture/index.md 只读相关架构并核对源码；新增或修改Editor UI前读ui-design-system.md、ui-layout.md和editor-theme-visual-validation.md。
完整范围及硬性验收以当前m4-ai-authoring.md为准，不从旧聊天猜接口；先确认现有Automation Registry、权限、command/Undo、asset与capture实际入口。
将当前状态、决定、发现、命令/配置、证据身份与下一步持续写入progress；保持源码检查、Debug、业务测试、capture transport、数值/图像、原生输入和视觉验收分层。

保持CPU immutable TerrainAsset snapshot为权威，复用M3 TerrainAuthoring、Recipe、TerrainEditSession与既有AssetEditor/Registry、命令/Undo及Automation架构。
不原地修改published TerrainData，不复制一套编辑算法/Undo，不把CPU发布当作GPU/碰撞ready；明确revision/epoch、持久化、失败回滚和主/render线程边界。
M3显式Discard授权和普通reload的dirty/edit-pin保护要保留；default64MiB history超限明确拒绝，不默默丢Undo。
MCP/Recipe/query/capture/validate、权限、preview/commit和跨会话持久化等具体合同按M4文件与源码落实，不凭模板自造方法名或状态。

可以按不重叠ownership使用子代理，先冻结共享接口。尽量合并关联修改后集中编译，只用 cmake --build --preset build-debug。
先最小充分CPU/业务检查，再Debug；阶段要求的真实原生UI/图像验证使用ailu-render-frame-validation skill，所有产物写新M4 F目录。
保持真实MT/jobs/async PSO策略，不靠关闭它们签收。M1–M3未受影响检查不无故重跑，有新变化、失败或未决风险时做必要回归，并保留各receipt原始二进制身份。
默认禁止图片生成；视觉证据只用真实Editor/Player capture，不用占位图、静态覆盖层或假业务状态。

完成M4完整实现、全部本阶段验收、相关architecture/progress/HANDOFF更新、diff检查与本地检查点，然后STOP M4，不进入M5，不推送。
硬性验收未过则明确记录原因并继续在M4内解决，不把失败改成PASS或后续TODO。
```
