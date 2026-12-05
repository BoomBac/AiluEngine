# Terrain M2 交接 — 2026-12-05

## Purpose

恢复本独立工作树的准确状态，保全 M2 验收证据，并为后续会话提供入口。本次交接不启动下一阶段。
可复制指令见 [RESUME_PROMPT.md](RESUME_PROMPT.md)；详细验收见 [m2-validation.md](m2-validation.md)。

## Scope / Non-goals

已交付 M1 CPU foundation 与 M2 raster/Jolt 集成。当前为 **M2 PASS / STOP**；M3–M6 均未开始。
本交接不授权雕刻、Undo、Terrain Editor UI、MCP 写操作、GPU quadtree、GI/RT geometry 或自动同步 streaming 分支。

## Baseline

| 项目 | 准确状态 |
|---|---|
| 工作树 | `C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine` |
| 分支 | `codex/terrain-m1` |
| M2 源码检查点 | `dbd8130930e87b7ce971f1eee41a56a5da22db0b` |
| M1 检查点 | `b75e6844255aa9ec9e32dc47fcca3fbb9276faa6` |
| 原冻结基线 | `f96e2ce1a45022702351af0ee1adaf3ce07c0f13`：streaming `4f91456a` 加其当时42个未提交源码/文档文件 |
| 当前残留工作区变更 | `CMakePresets.json` modified；`CMakeUserPresets.json` untracked，均为本地隔离配置，不应随任务提交 |
| M2 验收根 | `F:/AiluEngine/TestArtifacts/Terrain/M2/20261205-01/` |

streaming 的该 M5 快照没有被签收为 PASS。不要重新取源分支最新内容覆盖本工作树。
后续可能有本交接的 documentation-only 提交；它不替换 M2 源码验收身份，也不要求回退 HEAD 或重建 M2。

## Architecture Constraints

- CPU float32 height 为权威；published `TerrainAsset` 不可原地修改。新版本通过现有 AssetEditor/Registry 发布。
- 实例采用 translation-only，身份为 Scene ObjectId + full Entity；CPU Query、render 与 collision 共用 h00–h11 对角线。
- Renderer 拥有按版本的 height/weight/layer/LOD 缓存和独立 view packets；Jolt 对象由 Physics 系统持有，不进入 Terrain CPU API。
- publication、GPU upload/ready/recorded 与 collision applied 是不同边界；保持真实 revision、domain-local epoch 和错误状态。
- RenderGraph 声明实际 VS/PS 资源访问，资源通过现有 frame/fence 退役；不恢复旧 GpuTerrain direct-command 路径。
- 遵守仓库命名/160列规则、正常 AHT 生成流程。涉及 Editor UI 时先读 UI design-system/layout 和相应验证规范。

## Target Outcome / Milestones / Current Milestone

本交接的目标是下一位执行者能准确核对并保持 M2 状态。下一阶段仍是 **M3 NOT_STARTED**，仅在用户明确授权后执行。
M3 的范围和验收必须届时读取 `m3-authoring-editor.md`，不从本交接推导新需求；M4–M6 不提前加载或实现。

## Progress / Outcomes

M2 完成 CPU patch selection、四层 PBR GBuffer/depth、独立 shadow views、motion、GPU picking/selection 和 LitWireframe。
碰撞为每实例一个 static compound，内部129² HeightField tiles；支持 unchanged tile reuse、候选替换及失败保留旧有效状态。
只读 `render.terrain_status` 与 Player probe 记录实际派生状态。真实 Editor/Player 和严格包验收已完成。

最后修正了“停用后恢复或同 Entity 删除/重加组件仍复用旧 TAA 历史”：view history 必须签名相同且帧连续，连续平移仍保留非零 motion。
相同新增 GPU test EXE 搭配旧 Engine 的反例实际失败，修复后的完整程序通过。所有失败目录保留原判定。

## Relevant Files

| 职责 | 源码入口 |
|---|---|
| CPU 数据/查询/LOD | `Engine/Inc/Terrain/`、`Engine/Src/Terrain/` |
| 资产发布/依赖/持久化 | `Engine/Src/Assets/TerrainAssetHandler.cpp`、`AssetReferences.cpp`，`Engine/Inc/Assets/TerrainAssetDocument.h` |
| 实例提取/渲染 | `Engine/Src/Render/SceneRenderPreparation.*`、`Engine/{Inc,Src}/Render/Terrain/TerrainRenderer.*`、`Engine/Res/Shaders/hlsl/terrain_native.hlsl` |
| 物理 | `Engine/Src/Physics/3D/{Physics3DSystem,Physics3DWorld,TerrainPhysicsShape}.cpp` |
| 诊断/拾取 | `Editor/Src/Automation/AutomationCaptureService.cpp`、`Editor/Src/Render/PickPass.cpp`、`Player/Src/PlayerRunProbe.cpp` |
| 测试入口 | `Test/Terrain*Smoke.cpp`、`TerrainFixtureTool.cpp`、`RunTerrainM2EditorValidation.py`、`RunTerrainM2PlayerValidation.py` |

长期事实先查 `Doc/architecture/index.md`，按需查 terrain、asset-system、rendering、physics3d、threading 等；源码为当前实现依据。

## Validation

以下路径相对于 M2 验收根；完整矩阵/命令/限制以 `m2-validation.md` 和机器 receipt 为准。

| 验收 | 结果与证据 |
|---|---|
| 总签收 | `m2-final-acceptance.json`，M2-A1至A8 PASS，accepted_commit 为 `dbd81309...` |
| CPU/Jolt | LOD4727、Query237、Physics1534、Foundation105、包负例82；`physics-final-02/`、`cpu-regressions-final-03/` |
| GPU | `gpu-final-02/`：4482 checks，133 GBV frames/errors0；68972内部像素无洞；shadow700/713匹配，其中292视锥外 |
| Editor | `editor-ipc-final-03/`：394 GBV frames/errors0、正常退出；Scene/Game/TAA多位姿、Play/Stop、Variants→Main |
| Player | `terrain-delivery-final-acceptance.json`、`player-final-03/`：严格101资产/484文件、真实render/collision、落体、捕获/正常退出、ERROR0 |
| 无Terrain包 | `nonterrain-final-01/result-04.json`：包内无Terrain/nativeShader，专属源project移走后真实Player通过 |
| 原始身份复用 | Picking86帧及retirement10+10/40帧使用冻结的 `fdbba25d...`；build09只改motion history，不冒充c141实测 |
| 封存 | `sealed-final-01/`：2516项相关source SHA256、45项变更源文件快照和528项二进制/配套文件 |

最终 Engine SHA256：`c14125a6fae63a128018343048bbb5a1125abdb2def4e4289796471176a723bb`。
最终 Debug suite ID：`0ca7ca2fcf2794b101dbb1fae9c9c278eb162a1fa3aa7ec355352493037d367c`。
可执行文件 build identity 为提交前 `b75e6844` + dirty=true；通过源码 seal 对应 M2 检查点，不宣称它在提交后重新构建。

## Decision Log / Surprises & Discoveries

- 保持 MT rendering、graphics jobs、async PSO 启用进行实际验收；不靠关闭线程/异步路径消除失败。
- ShadowCaster layer 使用真实配置位65536，fixture caster Tag mask为65537；`_cast_shadow` 不替代 layer 过滤。
- 旧 retirement 测试会因 EndFrame drain 初始 shader 通知，使故意阻塞的 callback 先超时；只修了测试准备顺序，没改 production lifetime。
- AHT 对新加 inline forward namespace 曾生成额外命名空间；已把前置声明移至 TerrainRuntime 的现有 namespace，正常生成恢复基线。
- Terrain Shader 必须按有效实例准备时加载，不能在 Renderer 构造时给无 Terrain 包添加隐式依赖。
- 并行验证曾只改变源fixture的 `Library/PSO/recipes.bin`，触发严格输入guard；最终采用独立GPU clone并重跑，没有弱化guard。

## Known Follow-ups

- Editor PNG/DDS encoder 不支持该原生深度附件；已用 GPU raw readback 完成数值验收，不能把导出失败描述成渲染失败或导出成功。
- 深度测试的细线 wire overlay 可能局部碎片；几何无洞由独立 depth/edge oracle 证明。高速连续 TAA 拖影未穷尽覆盖。
- Path tracing、GI/ray geometry、voxel debug、pure wireframe 不支持；probe不生成 Camera Motion/DepthCopy，LitWireframe为支持的overlay。
- Terrain Player 验收未在OS层隐藏全部来源；互补无Terrain用例只隐藏其专属源project。Player capsule仅保守radius下界/稳定性，完整姿态穿缝由SDK smoke承担。

## Resume Protocol

1. 先读本文件、README、progress与M2验收结论；核对 `git status`、HEAD和机器 receipt。保持M2 STOP，除非用户明确发送M3执行指令。
2. 当前 `debug/build-debug` **仍指向M2 F目录**；三个 `bin` junction也仍指M2。不要直接构建或改写封存证据。
   M3获授权后先建立新的 `F:/AiluEngine/TestArtifacts/Terrain/M3/<fresh-run>/`，迁移本地 build/binaries/player/install、TEMP/TMP及AHT/plugin输出。
   保留实际 Jolt/FreeType/Ext 路径和已有本地preset修改；这些配置仍不提交。
3. Editor插件的 bin junction跨出 manifest目录会被现有 containment 检查拒绝。M2曾临时把完整插件源root指到同一F root运行，现已恢复原目录、20项tracked文件字节一致。
   参考 `baseline/plugin-runtime-layout.json` 与 `plugin-runtime-layout-restored-final.json`；下次应在新阶段目录准备合规布局，不改安全校验、不删除真实源目录。
4. 只允许 `cmake --build --preset build-debug`，按需加target；集中关联修改后再编译，检查通过后不无故重复。新测试/截图/日志/缓存均落新F目录。
5. Native运行保持独立project/user/cache、实际线程策略与GBV；按真实view能力选择capture。Python可执行路径为
   `C:/Users/BoomBac/AppData/Local/Python/pythoncore-3.14-64/python.exe`，启用`PYTHONDONTWRITEBYTECODE=1`；WindowsApps的python stub不可用。
6. Runtime suite必须与Engine字节配对；不要拼接不同构建。按需复用已有证据时明确身份与理由，旧失败不覆盖。所有M2 owned进程已退出。

本机会话中F盘写入、Python执行和高权限owned进程核对使用了`require_escalated`；普通进程枚举可能看不到这些进程，应按记录的PID核对，不能因此全局终止同名程序。

### 本次交接文档验证

仅增加交接/提示词及导航；核对Git、receipt、输出配置与junction，执行文档链接/差异检查。没有重新编译、运行Editor/Player或改变M2封存数据。
