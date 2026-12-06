# Asset System 交接提示词 — M5 已验收

供用户复制到新会话。**生成/阅读本文件不授权执行 M6**；当前仍 M5 PASS / STOPPED AT M5，不推送。
代码 checkpoint1b8c3c80；身份文档提交4cf05b64，允许后续纯文档提交。当前入口为 handoff-m5-accepted-2026-12-05.md。
M4 handoff 仅是历史；原 M4→M5提示词保留在 Git历史4cf05b64版本，不再作为当前恢复提示。
本次交接未读 M6+阶段文件；下一阶段范围/AC须在用户真正授权后按实际文件和 owning source 确认。

## 提示词一：仅恢复 M5 上下文

```text
先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m5-accepted-2026-12-05.md

仅恢复上下文并核对状态，不修改代码、不编译、不启动native，不读取或开始M6+，不推送。
工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M5已验收代码checkpoint：1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8
M5验收身份文档提交：4cf05b645844d05bc9f76b8eb52d226cbb92a8b2（允许后续纯文档提交）。
M4已验收代码：7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017。

先读该工作树AGENTS.md、ExecPlan README.md、progress.md、m5-validation.md、m5-scene-asset.md；
核对git status/log、checkpoint祖先关系、后续源码漂移和证据身份。必要时读architecture/index.md指向的相关架构及实际owning source，
不把README最终目标、旧M2/M3/M4实现或暂停WIP当当前事实。新源码/dirty差异明确说明并保留，不reset/checkout覆盖。
本地CMakePresets/CMakeUserPresets和junction仅为隔离环境，不提交为生产改动。

M5证据根：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/
入口final-native-acceptance.json、delivery-checkpoint.json/code-checkpoint.json；封存validation-08/sealed-inputs.json、driver-inputs-09.json。
Engine SHA256：cd85dea6a2610cdd927c02f01dd29f2d9af6940352c6c438550f5f2c2b268c75
官方suite ID：0ec9a4f83b49867ced4648899b4f922b215ff93a27963c1e559c5135df5a9905
聚合SHA256：a7e7715f263b448461d15538c433ca4ee6807f895bd0b4d2e6465ebc6546c283
只读检查身份即可，不原地重跑finalizer改写封存证据；任何新核对产物放新的F盘任务目录。

当前已实现纯SceneAssetDocument、SceneMgr独立Ref<Scene>实例、统一初始恢复/捕获、显式编辑实例保存、
Play具体版本/procedural clone与退役、Prefab实际实体prepared需求所有权。M5不是entity streaming scheduler，也不是M6验收。
简要报告实际M5状态、源码/二进制身份和失败/限制，然后保持STOP AT M5，等待新指令。
```

## 提示词二：未来明确授权 M6，验收后停止

只有决定推进时才由用户在新会话发送下方整段；生成该模板不解除当前 M5 停止边界，也不预先确认 M6 具体实施范围。

```text
我现在明确授权继续Asset System Streaming的M6，M6验收通过后停止，不进入M7。

先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m5-accepted-2026-12-05.md

工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M5已验收代码checkpoint：1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8
M5验收身份文档提交：4cf05b645844d05bc9f76b8eb52d226cbb92a8b2（允许后续纯文档提交）。
M4已验收代码checkpoint：7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017
M3已验收代码checkpoint：31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e
M2已验收代码checkpoint：b57273c21b6fe361ce78349e53e7e428d798e345

按交接恢复：先读工作树AGENTS.md、ExecPlan README.md、progress.md、m5-validation.md、m5-scene-asset.md，
核对git status/log、M5 checkpoint祖先关系、后续源码漂移。只在明确需要核对上阶段具体契约时读对应M4/M3文件。
再读当前m6-asset-delivery.md、architecture/index.md指向的相关架构及实际owning source；不要读取M7+。
不要把README最终目标、旧阶段实现、同日暂停WIP或旧证据当当前事实；新源码/dirty差异明确说明并保留，不reset/checkout覆盖。

本提示词只解除原“停在M5”的下一阶段限制，授权M6实际范围必要的实现、旧路径迁移、文档同步和验证。
先据M6实际文件确认范围、实施顺序、独立验收条件并更新现有拆分式ExecPlan，不另建大计划。
不重复实现已验收M2/M3/M4/M5；M6未通过不得进下一阶段；不从M5 PASS推断M6交付或entity streaming已完成。

保留Catalog owner-only权威、Registry唯一系统级current强缓存、统一AssetLoader/single-flight/Required调度、
Mesh/Texture worker prepare、owner integrate/commit、GPU usable后发布、M4驻留/dirty/edit/version与RHI retirement契约。
不引入Asset包装、并行owning pool、URI镜像缓存、新全局服务、另一条加载/上传路径或场景资源pin count。
Handle只表示身份，AssetRef表示注册身份加驻留需求，Ref持具体版本，SoftAssetRef仅GUID；Resolve不隐式IO。
不得用use_count推断需求，不用弱引用替换应存活消费者；保留dirty/edit拒绝隐式覆盖、具体版本依赖和retired snapshot绑定环检查。

保留M5纯Scene文档与独立运行时实例边界；EntitySerializer借用prepared集合、无IO/新acquire，Scene/Prefab初始恢复共用；
显式Save捕获指定编辑实例，校验edit/snapshot revisions，Play/temporary不覆盖源文档，reload不隐式替换live ECS。
保留Play exact/procedural clone、disabled状态、独立GPU cache与既有render recording join；
Prefab bundle归实际存活实体，Refresh探针只借用、成功替换effective closure、失败最新union保守持有，Unpack/detach消费者不得丢失需求。

owner/main、JobSystem worker、ThreadPool IO worker、render submission和GPU queue/fence明确区分，CPU join/资源创建/上传提交/GPU完成不可混同。
不以关闭多线程、graphics jobs、异步PSO、热重载、正常业务路径、module guard或弱化断言通过验收。
可按明确文件ownership使用子代理，先约定接口避免同文件覆盖；不并行相互依赖的milestone。
减少中间编译，相关代码尽量批量修改后集中构建；完整构建只用cmake --build --preset build-debug，不用build-develop。
本地CMakePresets/CMakeUserPresets和junction仅为隔离环境，禁止提交为生产改动，保留全部dirty changes。

M5证据根：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/
汇总final-native-acceptance.json；身份delivery-checkpoint.json/code-checkpoint.json；封存validation-08/sealed-inputs.json、driver-inputs-09.json。
M5 Engine SHA256：cd85dea6a2610cdd927c02f01dd29f2d9af6940352c6c438550f5f2c2b268c75
M5官方suite ID：0ec9a4f83b49867ced4648899b4f922b215ff93a27963c1e559c5135df5a9905
M5聚合SHA256：a7e7715f263b448461d15538c433ca4ee6807f895bd0b4d2e6465ebc6546c283
旧build/binaries位于F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/，属可覆盖工作输出。
覆盖前把要复用的实际M5 binaries/config/suite冻结到新M6 baseline并核对身份；M5证据目录baseline/存M4，不能冒充M5。
所有新fixtures、TEMP/TMP、缓存、日志、截图和其他测试产物写F:/AiluEngine/TestArtifacts/新的M6任务目录，不覆盖旧证据。
不能用旧M5二进制证明新M6通过；引用旧证据须说明未变范围、实际源码/二进制身份及无法再复验处。

M5已通过：Debug08、29/29封存、Scene156（含Animator保存重载、18次Prefab Refresh实际需求/删除/Unpack+detach）、
原生退役4runtime+4temporary/16GBVframes、CPU lifecycle、Editor09冷/热/Physics/PlayStop/scripts1/1与三帧FinalBlit、
独立HUD09真实GameView/Text/Lua、strict133资产/513文件与真实Player08正常退出、聚合3332核验。
这些仅为M5基线。M6按实际变更做最小充分新增/回归、Debug和必要原生验收，不无条件重复未变通过项。
区分源码/构建/自动化/capture transport/数值图像/实际视觉；渲染输出使用仓库ailu-render-frame-validation skill。
F盘runner/finalizer有阶段路径、身份、参数假设，先检查适配；不能直接把M5 PASS当M6 PASS。
不要在持有任务DLL的native进程运行时部署构建；Editor wrapper临时manifest必须精确恢复且不并发操作。
AILU_BLENDER_LIVE_LINK_PORT进程级覆盖可隔离端口，先检查占用，保持插件启用，不触碰无关工作树进程。
启动config和正常退出持久化output分别核对，不把正常保存误判drift或无条件忽略差异。

保留全部失败/限制，见m5-validation.md：GBV errors0!=warnings0（retirement240、Editor270/271、HUD270）；
M5 Editor07启动RPC timeout再现但根因未明，成功重试不是修复；编译/fixture/retirement/HUD/聚合校验失败原件保留。
最终Player实际观测3个精确MacType DLL，8个精确DLL获许可但Sogou5个未加载；许可不等于实际加载，不是普遍隔离，module guard不可关闭。
Shader/Widget/部分animation/skeleton/external embedded Texture仍owner-side、可超soft budget；Scene实例准备不等于全部worker化。
22个reflection Type base分配未消除，M2同大小CRT排除与本次单Create fault3/postconstruction1都非穷尽OOM/UAF。
3帧/代表图/单HUD非完整B1双主题/输入/长时序/完整Animation视觉；cold非OS/driver全冷；1000owner请求非1000线程或性能结论。
Player author-source isolation未确认；optional非Catalog PSO skip保留；不作无证据性能/进程内存/GPU物理驻留/全进程无泄漏结论。

完成M6实际实现→必要验收→diff/架构审查→更新progress和验收报告→保存本地checkpoint，
然后明确停在M6，不推送，不进入M7。
```

## 使用边界

只核对状态用提示词一；准备推进才由用户另行发送提示词二。当前文档整理不读取/实施 M6+、不启动新阶段或 native，不推送。


## 2026-12-06：已合入本地主干后的交接核对

以下为当前 main 交接提示词；前面的提示词保留为原 M5 独立分支历史，不覆盖本次 main 合并身份。

```text
Asset System Streaming M0–M5 已合入本地 master，明确停止在 M5，不推送、不读取或进入 M6。
当前只做交接/状态核对，不重新实现已验收阶段，也不自动编译或启动原生进程。

主工作树：C:/Users/BoomBac/OneDrive/AiluEngine，分支 master。
已验收合并代码 checkpoint：9d4600ba3660902c10ecd32c8a23bab592aab9c6；后续本次交付只允许 Markdown 身份记录。
独立验收树：C:/Users/BoomBac/.codex/worktrees/asset-system-main-merge/AiluEngine，codex/asset-system-main-merge。
原 M5 分支 codex/asset-system-streaming 保持 db2dff419fb429a971a9326db968c4453ea70b2f，其本地 presets 保留。
先读主树 AGENTS.md、现有 ExecPlan README.md/progress.md/main-merge-20261206.md；不要加载 M6+。
核对 git status/log、代码 checkpoint 祖先关系、后续是否仅 Markdown；源码为当前实现事实，不把 README 最终目标当完成状态。

证据根：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/。
读取 final-native-acceptance.json、code-checkpoint.json、delivery-checkpoint.json、reuse-evidence-13.json。
当前 Engine SHA256：2099e84123209139414007f7ca867ffda6e37a63d9718475dcd332a41d83fc6e。
当前官方 Debug suite：329a481a83853a7fb086f185eeb171e6a7de22ecfebd7ca98c4d58da073d0277。
Build13、资产29/29、Gameplay12/13（唯一 Character 既有 public-SDK baseline FAIL 保留）、Animation4/4与真实GPU冷重开、
Editor生命周期/UI/Skinning/retirement、正常Editor冷/热捕获、strict133资产513文件及实际Player正常退出都有独立证据。
GBV errors0不等于warnings0；batch生命周期未加载插件的既有策略与正常Editor实际加载/监听证据分开。
代表帧并非完整B1双主题/输入/长时序；色板蓝红差异保留；Player author-source isolation未确认，不作性能/全进程无泄漏结论。

主树原40 tracked+33 untracked的73份原字节已归档；当前39 tracked dirty+22 untracked，13项重叠WIP按已审查结果恢复，
11个旧重名计划只保留在F盘original/和FF尝试evacuated/，不要覆盖新tracked计划。AGENTS原字节已与incoming一致所以变clean。
这些保留的main WIP没有被独立合并树的构建/运行重新验收，不reset/checkout/clean/stash覆盖，也不提交为本次生产改动。
合并应用的pre-FF状态门禁、只读脚本参数错误和post-checkout OSError22均保留；恢复后逐字节验证通过，瞬时文件访问根因未确认。
如后续另有授权任务，继续使用现有拆分式ExecPlan，先读相关architecture及owning source，批量修改后集中build-debug；M6需要新的明确授权。
```
