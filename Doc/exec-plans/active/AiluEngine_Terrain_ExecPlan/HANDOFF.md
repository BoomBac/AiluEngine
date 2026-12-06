# Terrain M4 handoff — PASS / STOP

## Purpose / Scope / Non-goals

2026-12-06 M4 AI Terrain Authoring完成全部A1–A8。STOP M4；M1/M2/M3保持PASS，M5/M6 NOT_STARTED。
未同步asset-system-streaming任何新commit/dirty，未reset，未push。整体Terrain计划仍active。

## Baseline / Current Milestone

- 工作树 C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine，分支codex/terrain-m1。
- 从实际0435c1699065df41b92de448628145d72166f690继续；M3源码bd068a1c715a356d251d71c8493dbb49b70a3a21及之后交接提交仍保留。
- **M4接受源码检查点：`e728cf9f742e34593f0ea9522b6e9e437796c852`**，与F根 `m4-final-acceptance.json` 的 `accepted_commit` 一致。
- 后续交接文档提交不改变该验收身份；恢复时以实际HEAD继续，不能reset丢文档。两个本地preset是预期dirty，不属于检查点。
- 原M3 HANDOFF/RESUME_PROMPT已另存本轮baseline，历史Git提交保留。

## 交接入口与证据身份

| 用途 | 入口 / 身份 |
|---|---|
| 当前状态和历史过程 | [README.md](README.md)、[progress.md](progress.md)；当前状态优先于历史阶段日志 |
| 逐项验收与限制 | [m4-validation.md](m4-validation.md)；完整合同 [m4-ai-authoring.md](m4-ai-authoring.md) |
| 可复制提示词 | [RESUME_PROMPT.md](RESUME_PROMPT.md)：只读核对；另行授权后执行M5 |
| 接受源码 | `e728cf9f742e34593f0ea9522b6e9e437796c852`；后续docs-only HEAD不是新的native身份 |
| 实际运行native | `native-bin-08/identity.json`；独立Agent09、final10/11按原收据身份 |
| 最后编译和CPU | `final-status-only-built-identities.json`：Debug13 / CPU96；Editor13未native运行 |
| 分类差异证明 | `final-status-classification-provenance.json`；不能把旧native收据重标成Editor13 |

下列证据路径均相对 `F:/AiluEngine/TestArtifacts/Terrain/M4/20261206-01/`：

- 总收据：`m4-final-acceptance.json`；源码封存：`sealed-final-source-inputs.json`，1616生产文件无漂移。
- CPU：`cpu-registry-06/result.json`；Debug：`build-status-classification-13.log`；实际MCP schema：`final-schema-contract-validation.json`。
- 最终真实后台：`native-author-final-10/`、`native-final-probe-11/`，各自含 `background-window-guard.json`。
- 独立Agent：`independent-agent-prompt.txt`、`independent-agent-09/task/final-report.json`、
  `independent-agent-09/task/attempt-05/scene-hidden-final.png`；首轮07失败保留。
- PNG独立数值oracle：`map-pixel-oracle-root.json`；源文件guard：`independent-agent-retry-source-guard-after.json`。
- 插件临时布局：`baseline/plugin-runtime-layout.json`；最终恢复：`baseline/plugin-runtime-layout-restored-final.json`。
- 原M3交接备份：`baseline/M3-HANDOFF.md`、`baseline/M3-RESUME_PROMPT.md`；原M1–M3二进制与收据不重标。

## Architecture Constraints / Target Outcome

CPU immutable TerrainAsset为runtime权威；M3纯CPU evaluator、Recipe、private TerrainEditSession、既有command/Undo/AssetEditor复用。
Registry snapshot revision是十进制u64字符串；editing_revision仍用于既有asset.save整数token。持久GUID/hash跨会话稳定。
Preview无编辑发布/Undo/dirty/派生重建；apply单命令且commit二次检查，旧relative请求冲突；same fixed-base Recipe no_change。
64MiB history超限明确拒绝；普通reload dirty/edit-pin保护和显式Discard保留。CPU publish、save、render与physics owner状态分别报告。
save:true额外要求既有destructive_write，拒绝在commit前发生；失败保dirty/Undo，成功刷新原lineage。

## Relevant Files

- AutomationTerrainService/Creation/Analysis，ContentService的terrain creation/Recipe、ReadModel的Terrain descriptor与公开绑定。
- Registry/Types/Service与通用MCP schema/structuredContent/error details；Command/WriteService安全转发创建GUID，无平行命令管理。
- Render/Physics只读状态含实际配置，避免旧epoch/config伪ready；共用PNG encoder导出，无新增渲染/碰撞算法。
- TerrainAutomationSmoke、RunTerrainAuthoringMcpSmoke.ps1/TerrainM4McpValidation.py及必要VFX fixture显式授权参数修正。
- 长期事实architecture/terrain.md与content-authoring.md；逐项验收m4-validation.md。

## Milestones / Progress / Validation

M4 A1–A8 PASS；详细层级/原始失败保留见m4-validation.md与progress。
CPU96，原M3Undo91/Authoring8297按原身份，VFX共享回归PASS；Debug Editor PASS；实际MCP所有6工具56次input/output schema校验PASS。
最终后台native10/11 exit0、117/97GBVframes/errors0、ERROR/FATAL0，startup SW_HIDE与PID守卫602/519次检查无可见事件。
独立Agent07发现公开合同缺口后修复，09重新发现并实际完成：7992三角形query覆盖可用35m圆/max坡度0deg，render/collision各ready，saved及真正隐藏场景图；parent看图，1616生产文件guard漂移0。
实际碰撞failed->validate fail->移除冲突->ready/新epoch恢复通过；独立3x3 PNG逐像素9/9符合数值oracle，含全部4类数据图。

## Decision Log / Surprises & Discoveries

独立Agent驱动补齐公开instance_binding及创建结果GUID；不是把隐藏接口告诉Agent。CPU test的temporary Scene/owner删除oracle已修。
用户指出console隐藏不等于原生窗口后台；已实际SW_HIDE并重抓最终图，之后测试使用STARTUPINFO+自有PID守卫，不最小化/激活/鼠标。
早期失败、native02裸空Scene一帧超时/forced exit和原先身份完整保留，不冒充通过；接受范围为有效预光照scene中的M4工具任务。

## Known Follow-ups

height_query_vs_collision明确unsupported，不当PASS；粗flat候选非建筑footprint保证。默认材质，无外部岩纹理质量承诺。
裸空Scene首帧停滞根因未建立，不泛化空Scene、内存、GI/RT、性能或Player结论。无未解决M4硬门。
最终有一行纯空白折行及not_required检查分类纠正；Debug13/CPU96验证新分类分支，原native08的ready/failed等路径不变，精确delta证明在F根。最终Editor13未native运行，不把旧receipt重标其身份。

## Outcomes / Isolation / Restoration

本阶段唯一产物根 F:/AiluEngine/TestArtifacts/Terrain/M4/20261206-01/。M1–M3所有封存文件保持原位。
CMakePresets.json modified与CMakeUserPresets.json untracked为本地隔离配置，保留、不提交。build/binaries/player/install与TEMP/TMP转入本轮F根。
AHT/plugin bin junction保留M4目标；两个真实plugin源root已恢复，20个tracked源hash匹配，临时备份目录移除。
manifest/library运行时必须在同一canonical完整root；恢复后的源root+跨root bin不是合规native运行布局，未来不能直接运行。
M4收尾时所有owned Editor/Player/driver/visibility guard已结束；最后case11后不再启动native，之后只做静态/文档/checkpoint。
这是收尾记录，不是未来GPU/Desktop独占凭证；新阶段必须重新核对进程与串行资源窗口。
最终pair native-bin-08 Editor db454d85…a0b48 / Engine ab50b2c4…6c6fc。旧receipt不改身份。

## 后续阶段的隔离与后台启动要求

新阶段获授权后，首次configure/build/run前必须迁移到新的 `F:/AiluEngine/TestArtifacts/Terrain/M5/<fresh-run>/`：
`build`、`binaries`、`binaries/player`、`install`、`temp`（进程TEMP/TMP），以及 `source-outputs/AiluHeadTool/bin`、
`source-outputs/Plugins/AiluAgentPlugin/bin`、`source-outputs/Plugins/BlenderLiveLink/bin`。只迁移必要本地配置/junction，不覆写M4产物。
保留两个真实plugin源目录；先记录tracked hashes与临时完整运行root，manifest与library必须处于同一canonical root，结束后恢复并复核。
冻结exe仍可能加载source-side plugin；构建前确认无owned Editor占用，禁止与native并行重链接这些输出。

默认原生验收使用真正后台启动：`STARTUPINFO + STARTF_USESHOWWINDOW/SW_HIDE`，配合仅监视本次owned PID的隐藏可见性守卫和收据；
`CREATE_NO_WINDOW`只隐藏console，不能单独证明Editor/Player后台。不得抢前台、最小化代替隐藏、干预别的任务窗口或关闭MT/jobs/async PSO。
M4封存的 `native-launch.py`、`agent-launch.py`、`hide-owned-windows.py` 可只读参考；新阶段脚本和日志写入新根。
若授权阶段的硬门需要原生输入，单独记录该层级，不能把后台MCP/capture当作已通过输入验收。

## Resume Protocol

1. 先只读AGENTS、README/progress/HANDOFF/m4-validation与实际HEAD/status/祖先关系；不启动构建/native。
2. STOP M4；M5/M6没有授权，不自动实现，也不自动同步streaming。
3. 未来获新阶段授权后，先新F阶段根迁移所有隔离输出/TEMP，核对owned进程与canonical plugin布局及恢复hash；保全M1–M4。
4. 只读取获授权阶段文件，不根据旧聊天猜API；仍以实际源码和Registry schema为准。
