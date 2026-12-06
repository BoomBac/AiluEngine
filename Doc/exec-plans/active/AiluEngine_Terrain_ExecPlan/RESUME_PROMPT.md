# Terrain — M4交接与续接提示词

M1/M2/M3/M4 **PASS / STOP M4**，M5/M6 **NOT_STARTED**。M4接受源码：
`e728cf9f742e34593f0ea9522b6e9e437796c852`；后续文档HEAD以实际Git为准，保留、不reset。
交接事实见 [HANDOFF.md](HANDOFF.md)，验收细节见 [m4-validation.md](m4-validation.md)。
本文件仅整理提示词；编写或阅读以下内容不代表已经授权执行M5。

## 1. 只读核对提示词

用于确认交接状态；复制下方完整内容即可。

```text
只读核对 Terrain M4 交接，不修改源码/配置、不构建、不启动原生程序、不推进M5/M6。
工作树：C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine，分支codex/terrain-m1。

先读AGENTS.md，以及Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/下的
HANDOFF.md、README.md、progress.md、m4-validation.md、RESUME_PROMPT.md。
核对实际HEAD/status、ownership与祖先关系：M3接受源码bd068a1c715a356d251d71c8493dbb49b70a3a21，
M4接受源码e728cf9f742e34593f0ea9522b6e9e437796c852。保留后续文档提交，不reset，不同步streaming。
预期本地dirty只有CMakePresets.json修改和CMakeUserPresets.json未跟踪，保留、不提交；其他变化单独识别。

证据根F:/AiluEngine/TestArtifacts/Terrain/M4/20261206-01/：核对m4-final-acceptance.json、
native-bin-08/identity.json、final-status-only-built-identities.json与baseline/plugin-runtime-layout-restored-final.json。
明确区分源码检查点、Debug/CPU96、实际native08、capture transport、数值与视觉验收；最终Editor13仅构建未native运行。
核对插件源目录恢复及20 tracked hashes，当前presets和AHT/plugin bin junction仍指向M4封存输出；不能直接配置/构建/运行。
恢复后的source plugin根加跨root bin不是合规运行布局；不得放宽manifest/library canonical containment。
进程状态和资源窗口以本次只读核对为准，不把M4收尾记录当作持续独占许可。

报告当前状态、证据身份、发现的差异与未验证项后停止；M4保持STOP，M5/M6未授权。
```

## 2. M5执行提示词（需用户另行明确发送授权）

只有决定开始M5时才发送下方内容。完整范围与硬门来自当时的
[m5-scene-integration.md](m5-scene-integration.md)，此处不预造其接口或完成状态。

```text
继续在独立工作树 C:\Users\BoomBac\.codex\worktrees\terrain-m1\AiluEngine 推进 Terrain M5，
减少中间编译，完成本阶段全部验收后停止。本指令只授权M5，不提前实现M6、不推送。

先读AGENTS.md，以及Doc/exec-plans/active/AiluEngine_Terrain_ExecPlan/下的
HANDOFF.md、README.md、progress.md、m4-validation.md、m5-scene-integration.md。
M1/M2/M3/M4已PASS。M4接受源码检查点e728cf9f742e34593f0ea9522b6e9e437796c852，
M3为bd068a1c715a356d251d71c8493dbb49b70a3a21；保留后续交接文档提交，以实际当前HEAD继续，不reset丢文档。
不自动同步asset-system-streaming的新提交或未提交变化。

先核对工作树/分支、HEAD/祖先关系、ownership与本地dirty；已有CMakePresets.json修改和
CMakeUserPresets.json是隔离配置，保留、不提交。发现其他dirty时先确定归属，不能覆盖。
当前presets与AHT/plugin bin junction仍指向M4封存产物，禁止直接用它们配置、构建或运行。
首次configure/build/run前，先将build/binaries/player/install、TEMP/TMP、AHT及两个plugin输出
全部转到新的F:/AiluEngine/TestArtifacts/Terrain/M5/<fresh-run>/，只迁移必要隔离路径，保全M1–M4全部封存文件。

按HANDOFF及M4 baseline/plugin-runtime-layout.json、plugin-runtime-layout-restored-final.json核对恢复记录。
保留原plugin源目录和tracked hashes，记录临时完整运行root与最终恢复；manifest与library必须在同一canonical root，
不得放宽containment。冻结exe仍可能加载source-side plugin；构建前确认无owned Editor占用，不并行重链接这些输出。
重新核对GPU/Desktop串行窗口，不干预其他任务进程，不把历史收尾记录当作当前窗口授权。

按Doc/architecture/index.md只读相关架构并核对源码；新增或修改Editor UI前读ui-design-system.md、
ui-layout.md和Doc/editor-theme-visual-validation.md。范围及全部硬性验收以当前m5-scene-integration.md为准，
先确认现有Terrain、Automation Registry/schema、权限、command/Undo、资产、Scene/Prefab/Play/Player及capture实际入口，
不从旧聊天或模板猜接口。状态、决定、发现、命令/配置、证据身份与下一步持续写入progress。

保持CPU immutable TerrainAsset snapshot为权威，复用M3/M4 TerrainAuthoring、Recipe、TerrainEditSession、
既有AssetEditor/Registry、命令/Undo与Automation架构；不原地修改published TerrainData，不复制编辑算法或Undo。
明确revision/epoch、持久化、失败回滚和main/render/worker边界，不把CPU publish当作GPU/碰撞ready。
保留显式Discard和普通reload的dirty/edit-pin保护；默认64MiB history超限明确拒绝，不默默丢Undo。
保留preview无副作用、commit末次revision检查、权限及save失败语义；Terrain revision字符串与asset.save editing_revision整数token不能混淆。
M4 validate的unsupported/not_required/pending/failed等状态保持诚实，不能从aggregate标签虚构某检查通过。

可按不重叠ownership使用子代理，先冻结共享接口；尽量合并关联修改后集中编译，只用cmake --build --preset build-debug。
先最小充分CPU/业务检查，再Debug；保持源码、Debug、业务、capture transport、数值/图像、原生输入和视觉验收分层。
阶段要求的真实图像验收使用ailu-render-frame-validation skill，全部新产物写新M5 F目录。
原生自动验收使用真正后台启动：STARTUPINFO STARTF_USESHOWWINDOW/SW_HIDE，加仅针对本次owned PID的隐藏可见性守卫和收据；
CREATE_NO_WINDOW/hidden-compat本身不足以保证后台。不得抢前台、以最小化替代隐藏或干预其他任务窗口。
如硬门需要原生输入，先核对其执行方式与桌面窗口安排，不能用后台工具调用替代输入证据。
保持真实MT/jobs/async PSO，不靠关闭它们签收。M1–M4未受影响检查不无故重跑；有变化、失败或风险时做必要回归，
保留各receipt原始二进制身份。M4实际native08与最终仅构建Editor13身份必须分别保留。
默认禁止图片生成；视觉证据仅用真实Editor/Player capture，不用占位图、静态覆盖层或假业务状态。

完成M5完整实现、全部本阶段验收、相关architecture/progress/HANDOFF/续接提示词更新、diff检查与本地检查点后，
STOP M5，不进入M6，不推送。硬门未过则明确记录原因并继续在M5内解决，不把失败改成PASS或后续TODO。
```
