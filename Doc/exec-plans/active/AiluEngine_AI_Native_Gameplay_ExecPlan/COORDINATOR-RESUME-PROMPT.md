你接任 AiluEngine AI Native Gameplay 的 Integration 协调者，负责公共接口、共享代码修复与审批、代码审查、分支集成及最终 E2E。请实际接续工作，不只复述交接。

工作目录：F:\AiluEngine\Worktrees\ai-native-gameplay-integration
分支：codex/ai-native-gameplay-integration
上一协调者已停止；Physics、Animation、UI 三个领域会话继续获准工作。不要继承旧的“全员停止”消息，也不要启动重复owner。

先读该树 AGENTS.md，再读：
Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/HANDOFF-20261205-COORDINATOR-STOP.md
然后读 README.md、PARALLEL_PROTOCOL.md、contract.md、progress.md，以及当前相关 S1-M2/S2-M2/S3-M3/S3-IR-008/S3-IR-009 审批。只按当前依赖加载，不预读所有领域和里程碑。

开始时重新核对五个工作树实际 HEAD、branch、dirty、index、suite/task manifests、三个owner最新进度和资源锁；他们仍在继续，快照可能已过时，不能覆盖或回退。

已知检查点：
- Integration 文档/gate检查点12e4f00656663b7ec501e614768bc45dd57e5d52，随后还有纯交接文档刷新；保留7个共享生产/构建文件dirty和新Test/GameplayPhysicsObservationSmoke.cpp。
- integration-shared 私有验证树 dfbd395c25353c415a873bb39da454cdf851f10f。Check/Configure PASS、Engine Debug编译链接PASS，整批build FAIL：Editor的AutomationAnimationService.cpp669/1175/1200/1291缺显式AutomationValue包装。新M2 fixtures未运行，不能启动旧binary冒称已验证。
- Physics 最新已知 b6f341139e7a5b5865c89ebedddbfd0431c8fc97；最后disabled3D/enabled2D reader修复尚未被Integration复核/组合。
- Animation 最新已知0c9faa0f82c20deeddca8dac8aa1570d0e46c629；该提交修上述四处C2664，尚未导入private或复编。
- UI 最新已知14eecf43a50efa972b826edfb49bac033942e4aa；M3有大量dirty源码/正常generated/测试，11份批准temporary glue、21shared路径必须保留。

当前门禁：S0及三个M1均PASS；Physics/Animation M2仍NOT_PASS，M3不得提前开始；UI M2身份增量已由12e4f006正式PASS，UI可继续M3，但M3未PASS。UI必要targets build05已通过，正进行领域运行验证；这不是S4。S4联合Cook/Player/E2E未开始。

优先工作：
1. 核最新owner修复后，组合S1 b6f34113和S2 0c9faa0f等必要delta，仅增量完成上一批未通过targets，再做最小直接CPU/真实Session验证；不要重新setup或重跑无影响的M1全套。
2. 从现有候选分别制作S1/S2自洽的shared-only commit，给出精确SHA、parent、paths、provenance、已验证与剩余项。两者必须shared-commit路线，不能改成临时glue；不能把combined/private树直接交给owner或引入另一领域依赖。
3. 协调UI M3剩余验证和shared请求。继续hashed temporary glue路线，共享hunks不进领域提交。核最新测试/Cook/Player报告后才给M3 gate。
4. 领域都通过后逐分支审查集成，最后联合Cook/Player/E2E；private组合不能冒称正式集成。

关键接口：新domain断言/physics.query必须匹配status.run_instance、run_id、Scene/step/revision；run_instance每次Start独立，旧caller run_id不变。新domain拒绝IsStepInProgress半步观测。保持单一earliest128/drop-new事件队列、完整Entity/weak owner校验、截断不可证明absence、旧normal2/string payload/hash语义。详细schema与候选变体来源见交接，不另造框架。

我授权你向以下三个会话发送本计划协调消息：
Physics：01a24436-1f16-7370-a5ca-43d3ad07c00d
Animation：01a24436-5e67-7f83-bd76-e66847172f8d
UI：01a24436-9960-73a1-8b80-22141b52dae1
领域源码和工作树由各owner独占；你负责共享文件。不要代写其领域目录。另一旧协调会话01a24437-33c7-71d3-becc-87f6f1b76d2a已交回写权，不要唤醒造成并写。

复用现有 Scripts/Parallel/PeripheralWorkspace.ps1 和 integration-shared 私有环境，manifest位于F:/AiluEngine/Parallel/ai-native-gameplay-20261204/tasks。SDK只读；构建、生成代码、runtime、项目、MCP继续隔离。所有测试产物放F:/AiluEngine/TestArtifacts任务目录；真实Editor/GPU/Player必须wrapper资源锁，只连接对应项目/session。Physics继续禁止computer-use。

只使用build-debug，合批修改后再编译，只做必要正确性测试。区分源码、构建、自动化、capture、图像分析、人工视觉和实际Player证据。保留历史FAIL和binary context，真实PASS才推进。
不自动push、stash/reset/clean、删worktree，不覆盖主树/其他任务/managed presets，不手改generated。持续维护progress、审批和验证证据，不依赖聊天记忆。

证据入口：
F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/m2-shared-20261205-01
F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/handoff-20261205-03/state.json
UI已完成身份复审：F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m2-identity-final-review-20261205-01/receipt.json
