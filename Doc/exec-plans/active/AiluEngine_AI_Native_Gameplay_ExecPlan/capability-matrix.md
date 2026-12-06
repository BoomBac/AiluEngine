# Combat Sandbox 最终能力矩阵

**S4-M2 PASS_TASK_PRIVATE_PROVIDER**。全部必需回归已完成；此处验收已获授权的任务私有 SDK 配置，不采纳或认证默认/upstream provider。
原独立审计 v01/v02 保持原件；本矩阵补充之后完成的 legacy UI 和最终门禁，未把历史 pending 改写为当时已通过。

## 当前精确证据

- compiled `7277c5e5c07b2647cb3bb5433176ce42156e9493`；script SHA256 `1e3c33bb412dbb7cb44922f31ff98595a6317006c044127937cfa3cdbb7bbc37`；native hash `175f60fe0944df60`。
- paired suite `aeaf36b3d3679eeaebc13c4d72da46a192fb38de1667ee992f76f38aa1de9d69`；private SDK `dfcf8237225cd337d3a685dca20da1ec8c93ca27`。
- Editor fresh04/cold02 各1065 checks/245 calls；reload02为121/42且仅 initial100；各进程正常exit0。
- Cook06：3roots、20required/0missing、28packaged、5typed AnimationPayload、closed script refs、suite exact；原32inputs及隔离clone unchanged。static Verify原`runtime:not_run`保留，另有Player03实际运行证明。
- Player03 A17/B36 checks，新PID46616/53184，natural exit0、各两轮live modulechecks；2源Assets roots隔离至cleanup并按原29文件inventory成功恢复。
- Player Pause131→Resume238，实际107步，最大位移3.337912072766657e-7m；nativePNG血条1/.75/.5/.25/0是已有图像支持测量，非人工视觉认证。

[final运行独立审查](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json) · [Player03独立审查](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/independent-review.json) · [Cook06](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/game-delivery-06/report.json) · [增量审计receipt](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-evidence-review-02/receipt.json)

## 能力矩阵

PASS只限链接的实际范围；partial表示证据/范围不足；unsupported为公开合同限制；not_verified不表示失败。

| 功能 | Discover | Author | Inspect | Execute | Validate | Diagnose | 证据与限定 |
|---|---|---|---|---|---|---|---|
| Physics3D body/shape/query/authoring | PASS | PASS | PASS | PASS | PASS | partial | [S1-M1](integration-reviews/S1-M1.md)、[M2](integration-reviews/S1-M2.md)、[正式联合S4-M1](integration-reviews/S4-M1.md)原scoped证据；不声称覆盖任意配置。 |
| Sprite Clip/Controller | PASS | PASS | PASS | PASS | PASS | partial | [S2-M1](integration-reviews/S2-M1.md)、[S4-M1](integration-reviews/S4-M1.md)原2D/runtime上下文复用；final3D游戏不是新2D素材测试。 |
| Clip trim/native preview | PASS | PASS | PASS | PASS | PASS | PASS | [S2-M3](integration-reviews/S2-M3.md)实际裁剪/数值/2D3D PNG/冷加载/Cook；公开关节关键帧合成另行unsupported。 |
| Widget copy/style/list/tween | PASS | PASS | PASS | PASS | PASS | PASS | [S3-M3](integration-reviews/S3-M3.md)实际借用/清理/键盘/图像/Cook/Player；保留领域原binary context。 |
| Character3D/移动/墙/跳跃/低台阶/trigger | PASS | PASS | PASS | PASS | PASS | PASS | [final五case fresh+cold](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；私有SDK实验context，不是默认provider认证。 |
| 骨骼Clip引用/事件/原生动作 | PASS | partial | PASS | PASS | PASS | PASS | [final readycheckpoint运行/图审](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；不包含关节关键帧合成、全部启动时序视觉。 |
| 骨骼关节关键帧合成 | PASS | unsupported | partial | not_verified | not_verified | partial | [公开authoring合同](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/public-guide/animation-authoring.md)：Skeleton patch仅set_events。 |
| Controller状态/条件/transition | PASS | PASS | PASS | PASS | PASS | PASS | [final五状态](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；[历史条件红绿](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/fixed-remaining-and-defects-02/independent-audit.json)保留旧binary范围。 |
| BlendSpace Locomotion | PASS | PASS | PASS | PASS | PASS | partial | [公开create14](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/game-authoring-01/calls.json)；[fresh low_step150](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-fixed-fresh-04/low_step-step150.json)/[cold150](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-fixed-cold-02/low_step-step150.json)实际Speed.5、Idle/Run各.5；无主动blendfault。 |
| UI资产/持久化patch/save | PASS | PASS | PASS | PASS | PASS | PASS | [blind原37oracle](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/blind-agent-01/cold-repair-01/independent-oracle.json)；最终fresh/cold加载修复资产，不冒称旧goodbytes相同。 |
| UI输入/Resume业务callback | PASS | PASS | PASS | PASS | PASS | PASS | [Editor严格click](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；[Player nativeHWND键盘](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/independent-review.json)不冒充pointer clickedreceipt。 |
| UI多分辨率layout诊断修复 | PASS | PASS | PASS | PASS | PASS | PASS | [原三profile红绿](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/controlled-defects45-01/independent-audit.json)为CPUlayout；Player ready图像是另层证据。 |
| 跨域event→query→damage→health/result | PASS | PASS | PASS | PASS | PASS | PASS | [final当前游戏](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；[Player75/50/25/0与Win/Lose](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/independent-review.json)。nativeevent缺Scene字段，按同PID/run快照关联。 |
| 脚本reload/borrowedHUD/owned代际 | PASS | PASS | PASS | PASS | partial | PASS | [reload02实际wire](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/script-reload-initial-02/script-reload-lifecycle.json)；[独立121/42](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)。initial100 only，非100迁移未声明。 |
| 严格闭包/Cook/Stage/staticVerify | PASS | PASS | PASS | PASS | PASS | partial | [Cook06](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/game-delivery-06/report.json)20required/28packaged/5typedclosed；shaderPolicy为compatibility，资源引用strict；另见legacy严格Shader包回归。 |
| final Editor fresh+cold全五case | PASS | PASS | PASS | PASS | PASS | PASS | [两新PID各1065/245](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-runtime-independent-review-02/receipt.json)；16readyPNG由Integration AI审查，不人工认证。 |
| 真实hidden Player/源Assets不可用 | PASS | PASS | PASS | PASS | PASS | partial | [Player03 A17/B36](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/independent-review.json)；mouse02FAIL保留，startup bindpose限制保留。 |
| 旧GameUIM4AcceptanceSmoke兼容回归 | PASS | PASS | PASS | PASS | PASS | partial | [实际335.038s/exit0](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/legacy-cooked-ui-01/independent-review.json)；92assets/strictShaders/原500x3；native harness，另有official Player03。 |
| 任务私有provider限定S4验收 | PASS | PASS | PASS | PASS | PASS | PASS | [最终门禁](integration-reviews/S4-M2.md)；dfcf实验版本。默认/upstream provider正式采纳不在此行范围，未执行。 |

## 增量与历史限定

- [01矩阵原件](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-evidence-review-01/capability-matrix-draft.md)和[01六缺陷/context/计数审计](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/final-evidence-review-01/receipt.json)不改。authoring02旧INCOMPLETE及165/347对163/343差异、ordinary outerexit1、blind3次诊断失败全部保留。
- BlendSpace先前partial来自01限定corpus未读authoring01；新增真实create14和final native .5/.5后，Author/Execute/Validate提升PASS；Diagnose仍partial。
- [mouse02原FAIL](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-02/report.json)为Damage1 timeout90s。成功03用native HWND Tab/Enter、公开HUD focus设置合同和新业务callback证明目标；没有readonly Player focusprobe，不声称逐目标focus回读。
- Player的flow.clicks是通用动作记录，实际每条均为`native_keyboard_submit`，不是semantic pointer receipt；本轮首次审计误假设该数组应空，已按真实字段更正审计，未修改原数据/运行门槛。
- [Player图像范围](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/independent-review.json)明确首次通用startup capture有临时bindpose；通过的是ready gameplay checkpoints，不认证每个startup/temporal帧或最终Death完全settle。
- [nativePNG血条支持测量](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/combat-sandbox/creator/actual-player-03/health-image-measurement.json)与已有nativehealth/UI证据并列，不替代业务oracle或人工视觉认证。
- Cook报告原static runtime:not_run/Player NOT_RUN保持；后续独立Player03证明实际运行，不改写Cook旧报告。
- 独立review02完成时legacy/provider/gate仍pending；之后legacy实际PASS并给出任务私有配置限定gate。默认provider采纳仍未执行，原审计不改。

原review02只创建两个审计文件；本最终矩阵的新增事实来自之后的legacy原生运行与最终集成复核。
