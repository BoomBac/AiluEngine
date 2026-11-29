# M5 · 独立启动 smoke、正式 Player 端到端回归与交接（P1）

**前置** M4 通过。**目标** 从空项目复演 M0–M4 的公开路径，分别验收正式包的正常启动/首帧和普通输入游戏循环。实际运行测试不属于默认 Verify。

## Purpose / Scope / Non-goals

本阶段覆盖公开新建/创作、Editor Play/动作层先验、官方套件 Cook/Stage/静态 Verify、独立 Player 初始化/首帧/正常退出及普通窗口输入两局。
不重做游戏或修改平衡，不新增宿主或第二套包工具，不改变默认 build/verify 的静态边界，不用固定步注入替代 Player 普通输入，也不以旧图/旧 ready 代替当前证据。

## Architecture Constraints

- PlayerMain 独占显式 `PlayerRunProbe`；PlayerApp 仅保留非 owning 指针，在工程服务初始化后、进入 Play 前订阅现有 ScriptSystem 事件，结束前解绑。
- `--run-probe <run_id> <fresh-absolute-output-dir>` 才启用；默认无 probe 行为保留。正例不改 player.json、EngineConfig、多线程/jobs/场景配置。
- 首帧使用既有 RenderPipeline::RequestWindowCapture 和 ImageCaptureService 的生产 MainWindowUI backbuffer 路径，等待真实 GPU readback/编码/manifest 完成及 Present 帧推进。
- started/initialized/first-frame/loop-exited/finalized 与包、PID、实际模块、场景、run_id 关联；显式包外 cwd/cache/userdata。旧目录拒绝复用，控制文件必须同时匹配 run_id/PID。
- 只读 gameplay event sink/实体快照用于独立交互观测，不参与通用首帧判定，不修改游戏状态。默认 Verify 不安装或运行 probe。
- 新目录经 CreateProjectFromTemplate 与 Editor RPC 创作；仅六个 PNG 是初始复制输入，Widget/Texture/Sprite/Input/Script/Scene 全部经公开入口。
- 原交付包前后完整路径/字节清单一致，复制包启动前逐文件复核；仅隐藏本任务私有源项目 Assets/Library/Config 并 finally 原样恢复，不移动主 checkout 或冻结输入。
- GPU/Desktop 使用统一 wrapper 锁；普通 SendInput 每次核对目标前台窗口，用户接管/停止则中止，不改用 gameplay RPC 或窗口消息注入游戏操作；只清理自有 Popen 进程。

## Baseline / Target Outcome

源码基线为 `5b8a5331`，沿用 progress 的独立 worktree/suite/task；本地隔离 presets 与 StandardPBR 的无内容差异状态保留，不提交。
冻结内容来自 `F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/project`，28 份源资产/recipe SHA 已逐份核对。
最终 Lua 原始 CRLF SHA256 为 `0a2fb2aac8060dbe3d9d9df151422a5a9f85d815146b18a8f1b55fdb2dffa05a`；recipe 内嵌内容规范化换行后相同，普通旧 Build/Data 副本不作为本轮源。
增加六个 typed 资源属性并替换六个 loader 参数；用户 UI 反馈后另适配公开 `scale_with_screen_size` 和1280×720 reference。
新 normal Lua SHA 为 `9136a34612b712034c6074efe80a62dd9d22af862254e972ba9bc0d72e556a6c`，逆变换逐字恢复冻结源。旧 typed-only 的4b358...保留历史报告。
seed7019、dt上限0.05、90秒目标及原速度/伤害/攻击间隔/再生/冲刺冷却不变；结果不借用历史 benchmark 评分。

## Relevant Files

- Player/Inc|Src/PlayerRunProbe.*、PlayerMain、PlayerApp：显式运行证据、所有权、普通生产窗口捕获与退出。
- Test/PlayerDeliveryFixture.cpp：仅调用公共模板创建入口，不是 runtime/custom host。
- Test/PlayerDeliveryAuthoring.py：公开创作、冻结核验、普通 Editor Play 和独立固定动作先验、三个受控 callback 变体。
- Test/PlayerDeliverySmoke.py：隔离复制、独立静态 Verify、阶段 deadline、模块/PID/场景/捕获校验、受控退出及仅己进程清理。
- Test/PlayerDeliveryE2E.py：实际窗口 SendInput、只读状态/事件、暂停/升级冻结、失败/90秒胜利及同进程重开。
- Test/PlayerDeliveryLayout.py：独立三尺寸原生像素几何、严格初始布局与缩放后鼠标命中。
- Editor/Src/Automation/AutomationContentService.cpp：重开ScriptAsset的安全加载/身份检查，继续共用保存路径。
- Scripts/Parallel/Peripheral.Common.ps1：PID复用与受保护进程启动时间的只读CIM回退。
- Engine/Res/ProjTemplate/empty/Config/BuildProfiles.json：公开新项目默认 windows_development，Main 场景、strict 引用和空补充根。

## Milestones / Current Milestone

当前 M5 **Accepted**（2026-11-29，含用户UI反馈复验）。已依次完成 CPU/构建→公开创作与 Editor 先验→四个静态合法包→正常启动/首帧/退出→三个受控超时反例→正式 Player 普通输入→复核/归档/提交。
未通过本阶段不得完成计划；静态成功不升级成 runtime 或可玩性成功。

## 实施步骤

1. 冻结实验资产仅作参考，在独立目录建立最小项目。经公开入口创建五个 Widget，通过场景/脚本普通引用声明依赖；常规页面/Input 不列 additionalAssets，动态补充另设样例。记录 Editor→Play→Cook→Player 的产品版本、组件身份、套件摘要、项目来源与环境，检查 AiluBuild、运行库、Jolt 固定身份完整。
2. **独立启动 smoke**：由明确测试动作/脚本/显式选项触发，优先复用现有 Player 生命周期、日志和原生捕获，不新增第二套包工具。运行字节身份复核的隔离包副本，正常 player.json、线程/graphics jobs 配置和真实启动场景不改变，不回落源项目/Editor 资产或开发 DLL。需要最小通用探针时只增加本次 run 身份、初始化/首帧/退出握手；禁止用 Neon 专用 ready 标记作为通用条件。
3. 将包摘要、产品/组件身份、实际进程与目录、run_id、期望/实际场景、初始化、首个有效帧和退出关联。首帧有本进程渲染完成证据，并以已知场景图像检查排除任意黑帧；脚本样例另核对脚本就绪。超时区分装载、场景、首帧和退出，仅清理本次进程；日志/缓存/捕获在包外或隔离副本，原交付包字节不变。
4. **普通输入 E2E**：Editor 动作层先验后，从同一冻结版本最终包的普通配置进行开始、移动、冲刺、暂停/恢复、升级、胜败与重开。使用测试实例允许的原生窗口输入；用户接管/停止立即停止，不能用替代注入绕过。固定步日志仅补充。截图关联 capture_id/进程/步号，排除旧 PNG、GDI 后台帧或 Editor 图替代 Player。
5. 发布/验收任务如需要启动 smoke/E2E，显式编排并独立汇总静态、启动和交互结果；不改变默认 build/verify 的静态成功条件。运行失败保留失败包和报告，不宣称通过运行发布门槛。提供最短复演/版本查询/排障说明。

## Acceptance Criteria

- **公开链路**：新目录公开创作/依赖操作后，常规内容在 additionalAssets 为空时完整打包；没有手改 Library 或 BuildProfiles.json、自定义宿主。静态 Verify 与启动 smoke 是独立调用和独立结果。
- **启动正例**：隔离包在正常配置加载正确场景和脚本、产出有效首帧并受控正常退出；证据能关联同一包/进程，不以改变线程配置的诊断抓帧代替。
- **启动反例**：M1/M2 的混配/缺件静态反例仍被拒；另设静态合法但场景初始化失败、无法达首帧或退出超时的受控样例，仅启动 smoke 失败，证明静态成功未冒充运行成功。预放旧 ready/PNG 不能放行，超时无遗留测试进程。
- **正式交互**：普通窗口输入完成菜单、移动、冲刺、暂停/升级停止与恢复，保留失败→同进程重开、90 秒胜利→重开证据，可分两局。记录人工或外部正常窗口事件、受测分辨率；无这一层证据则 Unverified。
- **UI 布局复验**：16:9的1280×720、1600×900、1920×1080检查 HUD 边界、菜单居中与底部提示，恢复正常尺寸后以鼠标点击缩放后的开始按钮；旧固定像素图必须被覆盖断言拒绝，不能只检查PNG尺寸。
- **记录与收尾**：静态、构建、Editor Play、独立启动/首帧、图像分析、Player 交互分列。版本身份、seed/步长、capture_id 等可定位同版记录。历史时长/评分不设通关线；更新实际改变的 architecture、公开用法与兼容排障，检查 diff，在 progress 记录 Outcomes 后归档。

**环境限制** 无图形/输入环境时记录原因，M5 保持未通过；不追溯否定 M2 静态结果，也不跳过本阶段完成计划。

## Progress / Decision Log

- 新 Probe、外部 smoke、公开创作/动作层和普通输入 driver 已实现并完成分层验收，最终证据见下表。
- Empty 模板缺 Build Profile 导致公开新建后无法直接构建；在产品模板新增默认 profile，通过模板复制，不手改项目文件。
- 使用现有生产窗口 capture，旧 --e2e-capture 强制串行与 graphics jobs=false，只保留其原用途，不作为本阶段正例。
- 三反例均先完成同样公开创作，再通过 asset.write_script 追加 on_create、on_update(dt>0)、on_destroy 阻塞覆盖，分别验证初始化/首帧/退出超时；不作为正常游戏源码。
- 动态补充另由独立 ScriptResourceDeliverySmoke warn/strict 回归验证，不混作正常公开链路；普通新项目 profile 保持空 additionalAssets。

## Surprises & Discoveries

- 初次仅比较源码字节 hash/长度把 recipe 与 Lua 的换行差异误判为版本差异；逐字复核已纠正，原始输入与适配字节均冻结。
- 普通 Player 原先未安装 gameplay event sink；显式 probe 复用既有 sink 收集只读事件，首帧成功不依赖 Neon ready。
- PlayerBootstrapSmoke 的旧 const Project 引用不能调用当前非 const Save；仅修引用，保留真实 runtime read-only 保存拒绝断言。
- 默认 Empty 场景可能纯黑，退出超时反例也必须先有有效首帧；三个故障项目均复用完整正常公开视觉内容，再覆盖 callback。

## Validation（分层历史与最终UI复验）

证据根 `F:/AiluEngine/TestArtifacts/player-delivery-authoring/m5/run-20261128-01`（跨日继续保留原目录，不覆盖）。
baseline.json 记录实际 branch/HEAD/起始 dirty；固定 Jolt `e77f175595e64cb44218cc9d9d56fc365ad0e36a` 已实际查询。
frozen-adaptation-check.json：28 文件、六 typed 属性/loader 适配、8 输入动作离线核验 PASS；全部 Python AST、160列和初步 diff check PASS。
build-01：Player probe 与官方套件已编译，停在旧 PlayerBootstrapSmoke const 调用；build-02 全部定向目标 PASS。
PlayerBootstrapSmoke、LauncherProjectTemplateSmoke、RuntimeSuiteSmoke34、ScriptResourceDeliverySmoke47 PASS。一次性模板工具原全局销毁后退出异常；删除额外销毁、按既有模板测试保留进程级反射生命周期后 build-03/四项目创建正常退出。
正常公开项目为 projects/NeonM5_02（首次辅助工具异常现场 projects/NeonM5 保留但不用）；三反例独立项目 InitFailure/FrameFailure/ExitFailure。
tool-dependencies.json/ailubuild-version.json 记录实际 AiluBuild、五项与官方套件同SHA的DLL、产品/组件身份与固定Jolt，不依赖开发PATH运行工具。
authoring-normal-01/authoring-report.json 与 editor-actions-01/editor-actions-report.json PASS；普通Editor Play菜单状态、固定动作移动/冲刺/暂停/升级冻结与恢复均已实际运行，Editor36380正常exit0，配置/布局/材质恢复。
build-normal-01 收集/Cook29项、Stage304文件、静态检查306项通过，但提交目录 Access denied，整体构建失败；保留stage和完整报告，不把其verification.success升级为发布成功。
authoring-create-loop-01、authoring-update-loop-01、authoring-destroy-loop-01 均 PASS，三个 Editor 均正常退出并恢复配置。
build-normal-02 在只读外部观察下仍 COMMIT_FAILED；静态完成后约 1 秒窗口中，stage 及所有文件 DELETE 访问均可打开，未观察到 owned process 的 stage 映射。
静态完成前的临时 sharing violations 已消失，不能作为提交失败的归因；失败进程退出后同级 MoveFileEx 改名（flags 0/2/3/8）均成功并立即恢复。后续活进程句柄观察未定位原因，生产rename预算未扩大。
父级已查看 Editor 新捕获的菜单、暂停、升级图像；可确认场景与 UI 状态，Editor 小尺寸捕获不能替代正式 Player 配置的图像验收。
无干扰 owned-handle/mapping 诊断04仍提交失败，关键窗口无stage/target owned句柄或映射；03额外MANIFEST_VERIFY_FAILED可能由DELETE探测与ifstream共享方式冲突引起，不能归作产品缺陷。
纯属性诊断05实际自行提交成功，按诊断协议恢复.stage；正式无仪器06失败、07正常包成功。create-loop-02、update-loop-01、destroy-loop-03正式发布成功；原因仍未定位，所有失败保留，不手工发布失败stage。
verification-01：M2统一静态82项PASS，原包完整。smoke-normal-01因MacType三桌面字体hook超出默认严格模块边界失败，未修改系统；测试API新增显式路径/启动前SHA例外，不能替代suite组件。
smoke-normal-02实际GPU frame0是黑图，父级已查看，拒绝为有效首帧；03在原60秒期限内请求startup-visible-1取得1600x900正常菜单，场景/脚本/实际模块/正常退出及原包与源目录字节不变PASS。父级已查看完整菜单/HUD/网格，不能将frame0传输成功混作图像成功。
E2E01因活snapshot替换时瞬时不存在而失败，限时只读重试；内部SceneRoot无持久GUID，冻结对比使用同进程entity_id，player/controller仍严格绑定作者GUID。
E2E02通过移动/短窗dash/暂停冻结/升级冻结选择后失去前台，按约停止并清理；用户明确允许重新运行约三分钟。03无失焦但Esc暂停超时，journal无paused事件，尚未达到胜败/重开门槛。
diagnose-input-edges-04 经真实DLL/backend复现同帧按/抬时底层pressed/released=true、末态up，但默认Button丢Performed；该诊断显式基础服务销毁后异常退出，仅作行为证据。
修复在device保留press边缘并由默认Button处理，保持实际up/轴0，遵守consumption/override/processor/Hold/modifier；action和InputSystem事件均带瞬时press值。没有调整Native按键时长、游戏源码或平衡。
build-04集中Debug PASS；cpu-final-02 的真实DLL InputButtonEdgeSmoke25项正常exit0、Bootstrap、Template、Suite34、Delivery47均PASS。
最终新套件520950996a358baf896e2eeedcf790847d299d855d51609e412f0b8f5b2f3ac0，工具在tools-02，版本/依赖摘要独立留证；后续运行将使用新配套包。
中文IME为环境信息，但WinWindow已DisableIME，未据此归因；未记录03原始按键跨帧时序，不将CPU缺口复现冒充其确切时序证明。该失败历史保留；最终普通输入结果见下表，不继承历史包结果。

### 最终验收

| 层级 | 实际结果与证据（均位于本轮证据根） |
|---|---|
| 源码/构建 | build-04 Debug定向目标PASS；独立只读代码复核无必修项 |
| CPU | cpu-final-02：InputButtonEdge25、Bootstrap、Template、RuntimeSuite34、ScriptResourceDelivery47均exit0 |
| 公开创作/Editor | 四authoring-*-01报告PASS；editor-actions-final02在当前SDK普通Play/固定动作先验PASS，Editor30540正常退出并恢复配置 |
| 正式发布/静态 | final-builds/results.json四包PASS，同套件520950...；normal/init/first-frame首轮，exit第二次公开构建成功，第一次旧包完整；verification-02为82项PASS |
| 独立运行 | smoke-normal-05正确场景/脚本/实际SDK模块、true多线程/true graphics jobs、首次有效1600x900生产帧与正常exit0 PASS |
| 受控反例 | runtime-negatives-01：init PID52904、first-frame PID14576、exit PID47764准确超时；static passed/runtime failed，旧ready/PNG不放行，仅己进程强制清理 |
| 普通输入 | e2e-normal-06，PID23276：菜单、移动、短窗dash、暂停/升级冻结恢复，90.00秒won与42.93秒hp0 lost各同进程重开，最后正常exit0 |
| 图像/来源 | visual-review-final：九PNG数值/摘要PASS，父级八E2E图和独立startup已知场景审查PASS；28冻结输入、原包及隐藏源目录字节保持 |

E2E04取得90秒胜利但原“失败局”策略攻击强化过多；05取得失败并重开，第二局44.8秒败。两次Top均FAIL，不升级为完整通过。
最终驱动按真实先后收集两结局（最多四局/480秒），每局仍要求新增事件、90秒或hp0和同PID重开；06恰为胜利→重开→失败→重开两局。
第一次startup transport黑帧拒绝与后续有效帧分开；本机8个字体/输入法扩展显式path/SHA例外，actual SDK组件绝不豁免，开始/退出前双核验。
正常与反例运行均先独立静态Verify；源项目Assets/Library/Config实际不可用并按字节恢复，日志/缓存/PNG在包外，原交付包完整清单不变。
总索引为acceptance-final.json，重演说明为Test/PlayerDeliveryAcceptance.md；原始run报告保留其PENDING_PARENT_REVIEW，父级视觉签收放独立sidecar，不重写原始证据。

## UI反馈后的最终验收

- normal Lua从显式constant_pixel_size改为公开scale_with_screen_size + 1280×720 reference，原Widget文档与游戏平衡不变；28冻结文件保持，逆变换逐字恢复原Lua。新normal SHA9136...；GUID/Scene逻辑/27 Assets文件集合保持。
- 最终Editor build08、重开公开更新03、动作viewport01通过；默认Debug build05通过。新m5-ln1正式发布、verification03静态82、smoke06实际SDK/场景/有效帧/正常退出均通过。
- layout-normal-03 PID40720：1280×720/1600×900/1920×1080五项像素几何与缩放后鼠标Start通过；旧固定像素截图五项均拒绝。显式resize过渡保留失败02，不放宽30秒/20次及像素阈值，不认证任意宽高比/每个过渡帧。
- e2e-normal-07 PID49032：13项通过，短窗dash0.253墙钟秒/0.30游戏秒位移4.2752，超过普通速度上界2.8352；暂停38实体/升级24实体与时间冻结；90.00秒194击杀胜利、41.57秒hp0失败各同进程重开，正常exit0且无Lua错误。
- 反例独立保留原公开m5-fi1/ff1/fx2，同SDK5209...，与旧全树inventory完全相等。新旧callback字节一致、仅UI两调用不同；按原AC不要求它们承担新UI覆盖。当前runner fresh02以init120/first-frame60/exit30准确观察三个timeout（PID49728/14264/41380），static passed/runtime failed，原包/源保持。UI调整后正常/反例重发布的15次COMMIT_FAILED是FAIL，未包装成新版发布成功；详细范围决定见progress D36。
- visual-review-ui-final校验15PNG，父级查看13张状态/尺寸图；Source/语法/66相对文件链接/diff、布局driver拒绝合约与并行锁CIM回退通过。临时C++诊断封存F盘，不提交临时target；checkout日志已按原baseline恢复，无本地pycache。

## Known Follow-ups / Outcomes

M0 较宽通用测试退出崩溃、真实磁盘满/多文件全事务和未定位的历史目录占用者不在本阶段修复保证。Release 未构建，不作跨配置或跨构建 C++ ABI 承诺。
M5必需门槛全部通过，随本次提交归档交付当前独立分支，不合并主分支。Windows发布拒绝仍未知归因，D36的不可变反例范围不等于其新UI版本发布成功。

## Resume Protocol

只读 README、progress、本页和对应架构/当前源码；核对当前独立 branch/dirty，再恢复上述 M5 证据根。
本阶段无剩余必需门槛，最终UI复验和原始失败见 progress 的独立标题。复验先核当前源码/套件与上述最终索引，使用新目录，不覆盖旧失败或通过证据。
长期架构、复演说明、progress和Outcomes已同步；计划整体归档到completed，由git log定位本分支提交，不合并/推送主分支。
