# Asset System Streaming — M5 accepted handoff (2026-12-05)

## Purpose / Scope / Non-goals

交接已独立验收的 M5 Scene 文档/运行时实例分离、当前证据身份和恢复边界。**M5 PASS / STOPPED AT M5，未推送。**
本次只是交接整理，不构建、不启动 native、不读取/实施 M6+。生成下一阶段提示词不代表授权，不另建大计划。

## Baseline / Identity

工作树：`C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine`；分支：`codex/asset-system-streaming`。

| 身份 | 值 |
| --- | --- |
| M5 已验收代码 checkpoint | `1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8` |
| M5 验收身份文档提交 | `4cf05b645844d05bc9f76b8eb52d226cbb92a8b2` |
| M4 已验收代码 | `7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017` |
| M3 已验收代码 | `31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e` |
| M2 已验收代码 | `b57273c21b6fe361ce78349e53e7e428d798e345` |
| M5 Engine SHA256 | `cd85dea6a2610cdd927c02f01dd29f2d9af6940352c6c438550f5f2c2b268c75` |
| M5 官方 suite ID | `0ec9a4f83b49867ced4648899b4f922b215ff93a27963c1e559c5135df5a9905` |
| 最终聚合 SHA256 | `a7e7715f263b448461d15538c433ca4ee6807f895bd0b4d2e6465ebc6546c283` |

允许身份文档提交之后有纯文档提交；恢复时重新检查实际 HEAD/status、祖先关系和源码漂移。二进制由提交前已冻结的实际源码构建，
通过 source-byte seal、DLL/suite hash 和 checkpoint 源码一致性建立身份，不声称是该提交 SHA 的 clean rebuild。
本次只读复核：2147 source、42 binary、29 driver/input hash 匹配，3332 项既有聚合核验全部 PASS；没有重跑验收器改写原证据。
聚合观察 HEAD 为4cf05b64；本次交接之后的 Markdown 提交不改变已验收代码/二进制身份。

只有原有 `CMakePresets.json` dirty 和 `CMakeUserPresets.json` untracked，为隔离环境，保留且不提交。junction 同属环境。
后续新 dirty/source 差异必须明确说明并保留，不 reset/checkout 覆盖，不触碰无关工作树。

## Architecture Constraints

- Catalog owner-only 元数据权威；Registry current 是唯一系统级 current 强缓存。保留 M2/M3/M4 身份/提交/Required/驻留/版本安全契约。
- Handle 只表示身份；AssetRef 表示有效注册身份加驻留需求；Ref 持具体版本；SoftAssetRef 仅 GUID。Resolve 不隐式 IO。
- 不引入 Asset 包装、并行 owning pool、URI 镜像缓存、新全局服务、第二条加载/上传路径或场景资源 pin count；不能用 use_count 推断需求。
- 保留 dirty/edit 拒绝隐式覆盖、具体版本依赖和 retired snapshot 实际绑定环检查；不能用弱引用代替应存活消费者。
- owner/main、JobSystem worker、ThreadPool IO worker、render submission、GPU queue/fence 分开；CPU join、创建、提交和 GPU 完成不可混同。
  Scene 退休复用既有 recording join，native allocation 继续复用 RHI fence retirement；不加每资源 GPU idle。
- 不以关闭 MT、graphics jobs、异步 PSO、热重载、正常业务路径、module guard 或弱化断言通过验收。

## Target Outcome / Relevant Files / Resume Protocol

默认只恢复并报告，继续 STOP。先读工作树 AGENTS.md、ExecPlan README.md、progress.md、本文件、m5-validation.md、m5-scene-asset.md。
需要具体上阶段契约才读取对应 M4/M3 文档；不要默认加载全部历史、旧暂停 WIP 或 M6+。
涉及源码事实再按 architecture/index.md 定位 asset-system、scene-ecs、threading、runtime-lifecycle、rendering 及实际 owning source。

主要 owning source：
- `Engine/Src/Assets/{AssetHandlers,AssetLoader,AssetEditor,AssetDatabase}.cpp` 和对应 headers：纯 Scene 文档、类型映射、加载/显式保存。
- `Engine/Inc/Scene/Scene.h`、`Engine/Src/Scene/Scene.cpp`：SceneMgr 在这里实现；独立实例、eager prepare、显式 save、Play/temporary/retirement。
- `Engine/Inc/Scene/EntitySerializer.h`、`Engine/Src/Scene/{EntitySerializer,PrefabSystem}.cpp`：统一初始恢复、捕获、subset、回滚及 Prefab 需求所有权。
- `Engine/Inc/Scene/ComponentManager.h`、`Engine/Src/Scene/Entity.cpp`、`Engine/Src/Animation/AnimationSystem.cpp`：必要异常安全/disabled copy/reset 修正。
- `Editor/Src/{EditorApp.cpp,Widgets/EditorLayer.cpp,Widgets/AssetBrowserOperations.cpp,Automation/AutomationDestructiveCommands.cpp}`：实际消费者/保存边界。
- `Test/SceneAssetSeparationSmoke.cpp`、`Physics3DSerializationSmoke.cpp`、`Physics3DRetirementSmoke.cpp` 和已迁移原测试。

## Milestones / Current Milestone / Progress / Outcomes

M0–M5 已验收；唯一当前交付为 **M5 PASS / STOP**。不重复实现 M2/M3/M4/M5；M6+ 未授权。

- 注册 Scene 资产是纯 SceneAssetDocument。旧 `.almap` 仍可读，GUID/URI和兼容的短 `Scene` 或 full type spelling 保留；显式保存按既有流程升级旧格式至4。
  CPU-only 文档加载不创建 ECS/script/physics/GPU，不请求实体 Mesh/Material；Build closure 仍完整。
- SceneMgr 拥有独立 Ref<Scene> 编辑/Play/temporary 实例、文档 pin/具体快照；准备完整 replacement 后才激活。
  eager prepare 批量走既有 AssetLoader/WaitLoad，逐引用校验类型并复核整批 canonical identity/version；失败保留原 active/mode。
- EntitySerializer 复用 preflight→shell→component→hierarchy→commit/rollback；借用 prepared set，不 IO/Catalog 查询/新 acquire。
  Scene/Prefab 初始恢复共用，Prefab remap/override/refresh 仍归 PrefabSystem；subset 只是测试/最小接口，不是调度器。
- 显式保存从指定 manager-owned 编辑实例捕获；AssetEditor::SaveSceneDocument 校验 edit/snapshot revisions，使用既有原子写盘/发布。
  generic dirty Scene Save 拒绝陈旧文档；通知中新编辑保持 unsaved；Play/temporary 不覆盖源场景；reload 不自动替换 live ECS。
- Play 保留 unsaved/exact retired/procedural ECS clone 语义，复用 runtime reset，独立 GPU cache，保留 disabled 状态并清理 borrowed editor commands。
- Prefab prepared bundle 在既有 Scene collection 中关联实际 full-generation 实体；组内共享 Ref/binding controls，无第二计数。
  Refresh 先安装 actual+incoming 集合，探针只借用，成功后替换 effective closure；实际销毁才释放，Unpack/detach 存活消费者继续持有。
  部分 Refresh 失败可保守保留最新 union，下一次 refresh/delete 收敛；不积累历史 bundle。
- **没有 entity distance/group scheduler、产品 entity streaming 或 M6 交付验收。**

## Validation

证据根：`F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/`。
入口：`final-native-acceptance.json`、`final-verification-checks.json`、`code-checkpoint.json`、`delivery-checkpoint.json`。
封存：`validation-08/sealed-inputs.json`、`driver-inputs-08.json`（26项）及补充 `driver-inputs-09.json`（原26+3项观测/config）。
验收器与配置：`FinalizeM5Evidence08.py` + `final-config-09.json`；只整理交接时不要原地重跑改写已封存聚合。
完整报告见 m5-validation.md；下面是最终匹配身份的实际结果：

| 检查 | 结果 / 证据 |
| --- | --- |
| 完整 Debug08 | PASS；build-m5-08-receipt.json；只用 build-debug，相关修正集中后构建 |
| 封存 CPU/回归 |29/29，2147source/42binary/403inputs/2schemas；无 source/binary drift |
| Scene 分离 |156项；Animator 真 Clip 非默认字段/disabled 的捕获→Save→reload；18次 Refresh 真实需求/override/source-switch/delete/Unpack+detach |
| 原资产契约回归 |Registry259、Residency183、Registration52、Persistence111、Pipeline1224；1000 owner请求=1prepare/1integrate/1commit |
| 原生退役 / CPU lifecycle |retirement08：4runtime+4temporary、真实 reader borrow、16GBVframes/errors0/warnings240；CPU lifecycle08 PASS |
| 正常 Editor09 |冷/热均正常退出0，Main180/Streaming2008、Physics/PlayStop/scripts1/1；各599GBVframes/errors0/warnings270/271 |
| 场景 FinalBlit |冷77/78/79、热70/71/72，各3帧576x256；transport/连续/非均匀像素/实际代表图查看 |
| HUD09 |原17 root controls/启用 Controller 保留，实际 GameView800x450 Text；正常退出，239GBVframes/errors0/warnings270，真实 Lua1/1 |
| 严格包 / 真实 Player08 |CPU strict133资产/513文件/6children/81shader closure；静态runtime=not_run；另有真实 Player首帧/scripts1/1/正常退出0 |
| 聚合身份 |PASS3332，包括源码/二进制/输入/driver/checkpoint/审查 diff 和跨副本 Engine 身份 |

源码、构建、自动化、capture transport、像素/数值和实际视觉是不同层级；报告没有把其中一层当作其余层通过。

## Decision Log / Surprises & Discoveries / Failures

详细失败链见 m5-validation.md，所有失败原件保留，不把后续成功回写成原先 PASS：
- 初期 compile/Prefab/Enum fixture、CPU Ready graphics shortcut、CPU Play GPU capability、VFX protected Unregister 和显式 Scene Save 迁移失败。
- retirement03 competing capture/fixture DB、retirement04 callback 在初始 Shader drain 被提前消耗；修的是测试前提，保留原40ms/order/error断言。
- targeted build05 double-CRLF/C4335、HUD04 替换原控件导致23个 Controller errors；最终是 additive fixture02，原脚本没有关闭。
- 最后源码审查发现 Refresh 探针驻留累计，修复后才 build08/156项及匹配 native08/09，不能用旧07结果替代。
- Editor07 memory.stats RPC timeout 再次发生、owned forced exit1；根因未明。旧07二进制的成功重试及最终08成功均不能证明已修复。
- 首次聚合假定8个许可 DLL 都已加载；实际 Player08只观测到3个 MacType，Sogou5个未用。原 guard/运行结果/26输入没变，
  精确3个实际观测身份另封存，参数校验失败仍在 final-verification-failure.json；8许可不等于8实际加载或普遍隔离。
- 正常退出会保存配置；启动 input hash 与退出 output 要分别核对，不能把正常保存误称 drift 或无条件排除。

## Known Follow-ups / Limits

GBV errors0 != warnings0；22 reflection Type base 分配仍在，M2 CRT同大小排除与本次单 Create fault3/postconstruction1都非穷尽 OOM/UAF。
Shader/Widget/部分 animation/skeleton/external embedded Texture owner-side 工作可超 soft budget；Scene 纯文档不代表实例准备已全部 worker 化。
3帧/代表图/单 HUD不是完整 B1 双主题、输入、长时序或完整 Animation pose/视觉验收；cold 非 OS/driver 全冷。
冷/热代表帧不同，未声称逐像素等价；HUD测试文字在明亮背景上对比度低，只验真实控件与文字存在。optional 非 Catalog PSO skip 保留。
1000请求非1000线程或性能结论；Player author-source isolation 未确认，精确桌面 DLL pins非普遍隔离。
不作性能、进程内存、GPU物理驻留、全进程无泄漏结论；资产 payload 移除 ECS不能当作进程内存节省。

## Working Outputs / Evidence Preservation / Next Step

可覆盖 build/binaries：`F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/`，不是永久冻结的 M5 基线。
下一阶段任何覆盖前，将要复用的真实 M5 binaries/config/suite 冻结进新的任务 baseline 并核对上表身份。
**M5证据根的 baseline/ 存 M4，M4证据根的 baseline/ 存 M3，都不能冒充 M5 binaries freeze。**
M5实际包在 `package-project-08/Build/Windows-x64/windows_development/`，真实运行 private package 在 `player-08/run-1/package/`。
如果后续工作输出/源码漂移导致旧验收器不能再原样复核，明确说明变化范围、旧真实身份与不可再复验项；不可把旧二进制证明新代码。
新 fixtures/TEMP/TMP/cache/log/capture 一律写 F:/AiluEngine/TestArtifacts/ 新任务目录，不覆盖 M5/M4/早期失败证据。

未来验证仍需先检查 F runner/finalizer 的阶段路径、身份/参数假设；只有用户实际发送新授权才可读该阶段并确认范围/AC。
默认减少中间编译，相关修改尽量集中后一次 Debug。任务 DLL 被 native 持有时禁止部署；Editor wrapper manifest 精确恢复且不并发。
Blender插件保持启用，先检查端口，再用既有进程级 AILU_BLENDER_LIVE_LINK_PORT 隔离（本次9249并非永久保留）；不触碰其他工作树进程。

下一步：保持停止。需要恢复时使用 [resume-prompts.md](resume-prompts.md)；用户另行发送明确授权前不读取/实施 M6+、不推送。
