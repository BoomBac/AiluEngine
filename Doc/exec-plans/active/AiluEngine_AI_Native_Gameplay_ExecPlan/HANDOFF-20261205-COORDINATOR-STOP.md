# Integration 协调者交接 · 2026-12-05 HKT


> 最新只读刷新：2026-12-05 HKT。只停止旧Integration会话；三个领域继续获授权。
> 正式UI M2身份局部PASS在commit12e4f006，不要被领域旧progress中的pending/held历史句误导。
> 当前接任提示词：[COORDINATOR-RESUME-PROMPT.md](COORDINATOR-RESUME-PROMPT.md)。
> 新鲜状态快照：`R/handoff-20261205-03/state.json`；旧02快照与源补丁保留。

## Purpose / Scope / Non-goals

接任公共接口协调、共享修复/审批、代码审查、分支集成及最终E2E。**用户最新纠正：只停止本协调会话，另外三个领域会话可以继续。**
已向三会话发送撤销“全员停止”的更正；不要继承此前排队停止消息。领域门禁及共享owner边界继续有效。
本文件取代旧 HANDOFF-20261205.md 的停止范围/当前状态；旧文件和所有FAIL证据保留为历史，不回退源码。
本会话不再启动实现、编译、测试；仅完成当时已审完的UI局部门禁记录和本交接。最终任务尚未完成，不是S4交付。

## Baseline / Relevant files

- `I = F:/AiluEngine/Worktrees/ai-native-gameplay-integration`，分支`codex/ai-native-gameplay-integration`。
- `W = F:/AiluEngine/Parallel/ai-native-gameplay-20261204/worktrees`。
- `T = F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204`。
- `R = F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration`。
- suite/tasks位于`F:/AiluEngine/Parallel/ai-native-gameplay-20261204/{suite.json,tasks/*.json}`，不是suite/tasks子目录。
- 停止只读快照：`R/handoff-20261205-02/state.json`；锁探测`resources.json`；root候选备份`root-shared-candidate.patch`及新测试cpp副本。
  原始worktree/index和源码仍是最终依据，备份不是给领域应用的获批patch。

| 树 | 快照HEAD | 必须保留 |
| --- | --- | --- |
| I | 本次刷新前12e4f00656663b7ec501e614768bc45dd57e5d52；随后仅有docs刷新 | 7个共享生产/构建文件dirty、Test/GameplayPhysicsObservationSmoke.cpp新文件；不代表已发布源码 |
| W/integration-shared | dfbd395c25353c415a873bb39da454cdf851f10f | 仅managed CMakePresets/UserPresets及旧BuildAssetGraph.cpp/BuildAssetGraphSmoke.cpp批准UI hunks dirty |
| W/native-physics | b6f341139e7a5b5865c89ebedddbfd0431c8fc97 | owner文档/可能后续源码与managed presets；仍可继续 |
| W/native-animation | 0c9faa0f82c20deeddca8dac8aa1570d0e46c629 | 最新4处编译修复已提交但private未取；owner文档/presets；仍可继续 |
| W/native-ui | 14eecf43a50efa972b826edfb49bac033942e4aa | M3 dirty源码/测试/正常generated、21shared glue、presets/proposals全部保留；仍可继续 |

快照时五个index均空；四任务managed presets hash匹配manifest。领域仍活动，上表不是要求它们冻结到这些SHA。
Root共享候选与private已提交组合有明确来源，但root不含全部领域M2文件；**只在既有integration-shared验证，不直接构建root树。**

## Current Milestone / Milestones / Target Outcome

| Gate | 最终交接状态 |
| --- | --- |
| S0 | PASS，复用固定环境，不重新setup |
| S1 Physics M1 | PASS approved_shared_commit89d24c21，审批3dc98918 |
| S2 Animation M1 | PASS，owner03f6c2d6+docs79a7774b，审批451f71ca |
| S1/S2 M2 | IMPLEMENTING / NOT_PASS；领域源码复审关闭过本轮finding，但尚无成功M2构建/运行 |
| UI M1 | PASS approved_glue270b7c5a |
| UI M2 | PASS approved_glue；原0db+290证据及新14eecf43身份局部闭合均限定准确context，见S3-IR-008最后节 |
| UI M3 | 用户已授权继续；M3源码/部分编译存在，运行/Cook/Player仍未PASS |
| S1/S2 M3 | HELD，M2未PASS不得加载/实施 |
| S4 | NOT_STARTED；private组合不等于正式分支集成/联合Cook/Player/E2E |

## Progress / Latest build checkpoint

`T/integration-shared/m2-shared-20261205-01/`包含run-build.py/ps1、check/configure/build的json/stdout/stderr。
本次仅wrapper Check→Configure→必要build-debug六target：Editor、PhysicsObservationAutomationSmoke、GameplayPhysicsObservationSmoke、
AnimationRuntimeSmoke、AnimationRuntimeAutomationSmoke、Physics3DScriptSmoke。

- Check PASS、Configure PASS；**Engine Debug编译/链接成功**。
- Build整体FAIL/exit1，137.207秒；Editor的AutomationAnimationService.cpp:669/1175/1200/1291 C2664：map不能隐式转AutomationValue。
- S2最小修复`0c9faa0f82c20deeddca8dac8aa1570d0e46c629`（parent33a63313）四处Ok(Value(std::move(map)))，**尚未导入或重编**。
- 余下新fixture targets未证明编译/链接完成，M2 native/adapter/Session运行均NOT_RUN。不要启动旧Editor/旧测试binary计为M2。
- 不重跑已过Check/Configure或旧M1大套件；核owner后续源码，再对这次受影响/未完成targets增量。
- 停止时root无构建/native进程；integration-shared task锁及machineGPU/Desktop锁只读探测FREE。
  这是瞬时事实；其他三会话可继续，资源以后必须重新协调/检查，禁止终止他人进程。

## Shared implementation / Decision log

所有下列M2源码都是内部候选，**没有给S1/S2发布M2 approved shared commit**。

1. UI-free common Session core：RuntimeScene原weak Scene/ObjectId/GUID校验，RunLifetime、统一earliest128/drop-new、attempt sequence。
2. Physics：existing all-contact observer，canonical fullEntity pair/normal3；epoch/token/native2D loss完整性；256项fullEntity→GUID缓存。
   同GUID换代拒绝，内部fullEntity只用于校验不外泄；历史End可以保留，但不能借旧GUID历史给新代对象。Snapshot/Query不隐式同步。
3. Animation：completed CPU batch（含空batch）、weak run/Scene/System、实际nativeevent value copy；同一队列，未知provenance/丢批/truncated不可absence PASS。
   event_id为canonical decimal-u32 string，name按现有hash匹配，不反推名字；时间units s/unitless，Physics m/m/s。
4. 新共同修复：status.run_instance每Start生成独立opaqueGuid，caller run_id保持旧值。新domain断言和physics.query在原身份字段外必须匹配它。
   IsStepInProgress防半步观测；Tick拒绝递归，Start/HandleStart最早拒绝旧step栈内重开。内部RuntimeScene仍服务事件复制。
   ViewCapture options/job/status传播run_instance；旧normal2/payload string/hash和legacy无domains行为保持。
5. Common GameplayService用简单双bool domains分派Physics/Animation；ui在此private组合unsupported，不搬UI依赖进S1/S2。

内部artifact（均保留独立base/postSHA、receipt，不是owner批准）：
- `R/m2-session-core-20261205-01/` commoncore，patch a5781747…900。
- `R/m2-physics-session-20261205-01/` Physics6d7fcd6d…e3df、identity-delta ba0a3714…d52a；tests2293703f…c111。
- `R/m2-physics-adapter-20261205-01/`121642e9…6f8a（取代0eb951旧候选）。
- `R/m2-animation-shared-20261205-01/`独立S2四文件1a64b83a…f9c、schema.json。
- `R/m2-combined-shared-20261205-01/`组合f2b3c4e0…885f，已应用root/private，S1独立版本可从其baseline提取。
- `T/integration-shared/m2-source-context-20261205-01/`完整组合补丁/逐blob来源，`pre-build-composition.json`。

后续给S1/S2交付需分别基于各自最新HEAD制作自洽shared-only commit/CMake闭包；不能直接cherry-pick private组合或把S1测试依赖带入S2。
S2独立artifact还应同步最后共同ViewCapture options/job/status+caller run_instance，不能因抽取变体漏掉root新增关联。
新GameplayPhysicsObservationSmoke需要真实hidden Application/InputSystem，**Gpu锁**，不是CPU-only；无render frame/capture/MCP声明。
调用`<fresh-output> --expected-tests <当前manifest.tests>`。另两个动画fixture同样支持explicit expected-tests；Physics域CPUfixture仅fresh-output。

## Domain review / Blockers / Known follow-ups

S1 source review：`R/s1-m2-source-review-20261205-01/{review,followup}.md`。
- 两finding已在b6558086+adcc4203源码关闭：Near不能拿unsupported旧applied PASS；observer普通异常隔离继续后续监听，bad_alloc保持Stop。
- 本轮private已组合到adcc；99518cca新增motion/sleep/wake/kinematic/trigger测试已纳入，未跑。
- owner又确认enabled2D body叠加disabled3D组件误判dimension_conflict；更正继续授权后已提交source-only b6f341139e7a5b5865c89ebedddbfd0431c8fc97(parentadcc)。**尚未由Integration复核/导入/关闭**；后续先核最新owner。

S2 source review：`R/s2-m2-source-review-20261205-01/{review,followup-33a63313}.md`。
- R1当前Sprite/Skeleton consumer校验、R2诊断128丢失标记、R3实际BlendSpace retained版本stale，33a63313源码关闭，未运行。
- 之前6f6主实现、412 fixture符号、1bfd旧接口overload兼容、504 sameEntity remove/readd retirement均组合；0c9编译修复还没有。
- 原M1所有通过/失败保持原source/binary context，不重复170/315/54/55/28/183/fullDebug。

## UI exact glue / Completed review checkpoint

保持用户选定的hashed temporary glue路线，共11patch/21shared，全部排除领域commit。
较早001–006来源见S3-M2-delivery/approved-glue，不能替换或回退。
- IR007 approval f454002a：ScriptSystem owner cleanup/weakepoch+四target，SHA bf94d45c2f5cfc810da65276c201567ffedd5f60974ab005182293fa236c3ab3。
  必需域依赖：list mutating时精确pending destroy与边界清理，不得丢失owner；owner已实现，但M3真实闭环待验收。
- IR008 approval a8f6086d：5文件run_instance/step/capture关联，SHA b347dee454467ada822b2115f5741b5050eac4c5e2e2e2892955a601802d3e56。
- IR009 approval7e302a：仅测试Lua链接closure，SHA6253d0043053fe071951523a648c8acd0b4514daf8819f68fcd9605ee02248b4。
  同readonly onelua.c test-only STATIC/MAKE_LIB，两个consumer；无生产exports/SDK/NoLua修改。

新身份M2局部最终PASS：domain14eecf43，`T/native-ui/m2-runidentity-freeze-20261205-01`。
独立核对30owned/21shared/11patch/5binary/3receipts；仅后续progress文档变更由documentation-addendum说明。
真实native17通过（actual on_fixed_update、step内inspect/assert/interact not_ready、完成步恢复）；真实MCP同callerID旧token拒绝/新token通过；
两个completed capture保留各自token和旧PNG字节。Editor自然exit0、Main Undo/save及runtime/session恢复。
独立最终receipt：`R/s3-m2-identity-final-review-20261205-01/receipt.json`；正式gate在S3-IR-008和S3-M2-delivery最后节。
**限制**：Engine/Editor含冻结M3 dirty源，不是cleanHEAD/M3 PASS；pending capture跨restart仍NOT_VERIFIED，source原weakrun未改且新AND条件收紧；无新视觉验收。
此前自动审批拒绝了最终PASS前催UI编M3的消息；未绕过。现在只落已完成的M2复审结论，M3后续依用户原授权继续。

UI构建历史：01自有UISlot API用法失败→修；02Engine/Editor成功但Lua test符号未链接→IR009；03Observation已链接但Reuse fixture误用private override→owner改用IAssetHandler。
领域继续后的04只Reuse fixture已链接，List漏直接GameUI.h产生级联错误；补头后的05必要targets已编译/链接通过。
只读已核`T/native-ui/m3-build-receipt-20261205-01/receipt.json`：required target aggregate PASS，NoLua仅实际3个TU宏0/PCH关闭，不是whole Engine认证。
最新UI会话已确认收到12e4f006正式M2 PASS，并开始M3运行验证；运行结果会继续变化，接任必须读取最新receipt，不据构建推断M3 PASS。
剩余M3目标/NoLua、真实Lua list/tween/epoch、publicworkflow、域Cook/Player仍未全部通过；无需重复旧235/32/分辨率/B1矩阵。

## Ownership / Active chats / Resource coordination

用户授权向以下新会话发送本计划消息，授权持续；他们可以继续：
- Physics `01a24436-1f16-7370-a5ca-43d3ad07c00d`
- Animation `01a24436-5e67-7f83-bd76-e66847172f8d`
- UI `01a24436-9960-73a1-8b80-22141b52dae1`

本协调会话`01a24117-c99d-7863-9dda-89df4b0fa64b`停止。
另一协调会话`01a24437-33c7-71d3-becc-87f6f1b76d2a`此前已交回写权，不自动唤醒；旧01a240e7领域会话亦不要重复唤醒。
本次三个子代理均已完成，未留后台任务；没有需要等待的root编译/session。

## Next step / Resume protocol / Outcomes

1. AGENTS→本交接→progress→当前S1-M2/S2-M2及S3-M3/IR008/009；只按依赖读架构，不默认加载所有milestone。
2. 实际HEAD/dirty/manifest/latest-owner/resource先核。不要以旧交接覆盖仍在继续的领域修改。
3. 先核S1新b6f34113 reader修复，合入S2编译修复0c9及必要后续owner delta，增量完成未通过targets，再跑最小CPU/native Session；真实Gpu使用wrapper。
4. 分别输出明确自洽shared SHA+parent/paths/provenance/已验证和剩余项，由S1/S2自行应用完成M2；无真实PASS不进M3。
5. UI按最终M2局部PASS继续M3剩余必要验证；shared新请求交新协调者，领域不得自改共享。
6. 所有领域门禁完成后逐分支审查集成，再联合Cook/Player/E2E；本次未执行S4。

只build-debug；复用PeripheralWorkspace私有环境；SDK只读；测试产物F盘任务路径；无computer-use（Physics）、无默认生图。
不push/stash/reset/clean/删worktree，不触主树或领域owner目录，不把编译/自动化/capture/图像/视觉混称PASS。

可复制恢复提示词：[COORDINATOR-RESUME-PROMPT.md](COORDINATOR-RESUME-PROMPT.md)，纯文本副本`R/handoff-20261205-03/RESUME-PROMPT.txt`。本次完成的是可恢复交接，计划目标仍未完成。
