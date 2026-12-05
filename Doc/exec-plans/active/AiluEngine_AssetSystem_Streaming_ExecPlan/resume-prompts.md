# Asset System 交接提示词 — M4 已验收

供用户复制到新会话。**生成/阅读本文件不授权执行 M5**；本次整理仍 STOP AT M4。
当前 M4代码 checkpoint7d07a01c、身份文档提交b4e0351d，允许后续纯文档提交。
旧 M3 handoff 为历史；当前入口为 handoff-m4-accepted-2026-12-05.md。本次未读取 M5 内容；未来实现范围由该阶段文件和实际源码确认。

## 提示词一：仅恢复 M4 上下文

```text
先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m4-accepted-2026-12-05.md

仅恢复上下文并核对状态，不修改代码、不编译、不启动native，不读取或开始M5。
工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M4已验收代码checkpoint：7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017
验收身份文档提交：b4e0351d8103871e2a853cfd28ec63e70f4108b7（允许后续纯文档提交）。

先读该工作树AGENTS.md、ExecPlan README.md、progress.md、m4-validation.md、m4-residency-eviction.md；
核对git status/log、上述checkpoint祖先关系、后续源码漂移和当前二进制/证据身份。
必要时读architecture/index.md指向的相关架构及实际owning source，不把README最终目标、旧M2/M3实现或暂停WIP当当前事实。
若有新源码/dirty changes，明确说明并保留，不reset/checkout覆盖。本地presets/junction是隔离环境，禁止提交为生产改动。

当前已实现RAII owner-group pin、version-bound Required ownership、dirty/edit保护、自动grace/budget及手动eviction；
Handle身份、AssetRef驻留、Ref具体版本、SoftAssetRef GUID语义不同。未实现后续Scene/Entity Streaming能力。
简要报告M4状态、实际源码/二进制身份、失败/限制，然后保持STOP AT M4，等待新指令。
```

## 提示词二：在新会话明确授权 M5，验收后停止

只有决定推进时才发送下方整段；授权在用户实际发送后生效。当前整理不解除 M4 停止边界。

```text
我现在明确授权继续Asset System Streaming的M5，M5验收通过后停止，不进入M6。

先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m4-accepted-2026-12-05.md

工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M4已验收代码checkpoint：7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017
M4验收身份文档提交：b4e0351d8103871e2a853cfd28ec63e70f4108b7（允许后续纯文档提交）。
M3已验收代码checkpoint：31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e
M2已验收代码checkpoint：b57273c21b6fe361ce78349e53e7e428d798e345

按交接恢复：先读工作树AGENTS.md、ExecPlan README.md、progress.md、m4-validation.md、m4-residency-eviction.md，
核对git status/log、M4 checkpoint祖先关系、后续源码漂移。仅在明确需要核对M3契约时读m3-interface-contract.md/m3-validation.md。
再读当前m5-scene-asset.md、architecture/index.md指向的相关架构和实际owning source；不要读取M6+。
不要把README最终目标、旧M2/M3实现或同日暂停WIP当当前事实。新源码/dirty差异要说明并保留，不reset/checkout覆盖。

本提示词仅解除原“停在M4”的下一阶段限制，只授权M5必要的实现、旧路径迁移、文档同步和验证。
先按M5实际文件确认范围、实现顺序、独立验收条件，更新现有拆分式ExecPlan；不要另建大计划。
不重复实现已验收M2/M3/M4；不在M5未通过时进入下一阶段。不从M4 PASS推断Scene文档/实例分离或entity streaming已完成。

当前已有统一AssetLoader/single-flight、Required调度、Mesh/Texture worker prepare、owner integrate/commit、GPU usable后发布；
已有AssetRef RAII owner-group pin、具体版本Required ownership、dirty/edit/keep/in-flight保护、grace/budget/manual eviction和RHI retirement。
保持Catalog owner-only元数据权威、Registry current唯一系统级current强缓存和M2/M3/M4契约；
不重新引入Asset包装、并行owning pool、URI镜像缓存、新全局服务或另一条加载/上传路径。
Handle只表示身份，AssetRef表示注册身份加驻留需求，Ref持具体版本，SoftAssetRef仅GUID；
不得用use_count推断业务需求，不得以弱引用替换应存活消费者，不在场景层重复维护另一套资源pin count。
保留dirty/edit拒绝隐式覆盖、具体版本依赖和retired snapshot绑定环检查，Resolve不隐式IO。

明确区分owner/main、JobSystem worker、ThreadPool IO worker、render submission、GPU queue/fence；
CPU join、资源创建、上传提交、GPU完成不可混同，继续复用RHI fence retirement。
不以关闭多线程、graphics jobs、异步PSO、热重载、正常业务路径、module guard或弱化断言通过验收。
可以按明确文件ownership启用子代理并行，先约定接口、避免同文件覆盖；不并行执行相互依赖的milestone。
尽量批量改完相关代码再集中编译；默认完整构建只用cmake --build --preset build-debug，不用build-develop。
本地CMakePresets/CMakeUserPresets和junction只属隔离环境，不提交为生产改动，保留全部dirty changes。

M4证据根：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M4_20261205_01/
汇总：final-native-acceptance.json；身份：delivery-checkpoint.json/code-checkpoint.json；封存：validation-06/sealed-inputs.json和driver-inputs-06.json。
M4 Engine SHA256：e8f4ef43fecf1949f25f57e346df4256e7be91c7928170ad4b62649c7e4471bd
M4官方suite ID：6676adde6ef4eca8f073c945ad4a515da422d15a15eca792d59200352d5db71d
旧build/binaries在F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/，属于可覆盖工作输出。
任何覆盖前，把要复用的M4 binaries/config/suite冻结到新的M5任务baseline并核对身份；M4目录的baseline/存的是M3，不能冒充M4。
所有新fixtures、TEMP/TMP、缓存、日志、截图和其他测试产物写F:/AiluEngine/TestArtifacts/下新的M5目录，不覆盖M4证据。
不能用旧M4二进制证明新M5通过；引用旧证据需说明未变范围、实际源码/二进制身份及无法再复验处。

M4已通过：Debug06、25/25封存检查、真实GPU20cycles/110frames与旧版本/alias/retirement、Mesh/Texture decode2/hydrate2、
CPU-only lifecycle、Editor冷/热各3帧FinalBlit、133资产/513文件strict包和真实Player正常退出。
这些仅是M4基线。为M5运行最小充分新增/回归检查、Debug和必要原生验收；区分源码、构建、自动化、capture transport、数值/图像与实际视觉。
涉及渲染输出使用仓库ailu-render-frame-validation skill。F盘runner/finalizer存在阶段目录、身份与参数假设，先检查再按M5适配，不能把M4 PASS当M5 PASS。
不要在持有任务DLL的native进程运行时部署构建；Editor wrapper临时manifest必须精确恢复且不并发操作。
既有AILU_BLENDER_LIVE_LINK_PORT进程级覆盖可用于端口隔离，先检查占用，保持插件启用，不触碰无关工作树进程。
启动config和正常退出持久化output分别核对；不把正常保存误判为drift，也不无条件忽略差异。

保留全部失败和限制，详细见m4-validation.md：GBV errors0!=warnings0（GPU313、load35、Editor270/271）；
早期Editor启动RPC timeout根因未查明，诊断未复现不是修复；端口错误/编译/fixture/校验器失败保持原记录。
Shader/Scene/Widget及部分animation/skeleton/external embedded Texture仍owner-side、可超soft budget；
22个reflection Type base分配未消除，M2 CRT同大小排除不是穷尽OOM；
3帧/代表帧不是完整B1双主题/输入/长时序；cold非OS/driver全冷；1000owner请求不是1000线程或性能结论；
受控交错不是穷尽UAF；Player author-source isolation未确认；8个精确桌面DLL pins不是普遍隔离；optional非Catalog PSO skip仍保留。
不作无证据性能、进程内存、GPU物理驻留或全进程无泄漏结论。

完成M5实现→必要验收→diff/架构审查→更新progress和验收报告→保存本地checkpoint，
然后明确停在M5，不推送，不进入M6。
```

## 使用边界

只核对状态用提示词一；准备推进时才由用户在新会话发送提示词二。提示词二的生成不是执行授权。
本次未读取M5阶段文件，不声称已确定其实现细节；其范围/AC在新授权后据实际文件和源码确认。
