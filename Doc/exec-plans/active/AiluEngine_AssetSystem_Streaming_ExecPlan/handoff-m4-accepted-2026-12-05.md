# Asset System Streaming — M4 accepted handoff (2026-12-05)

## Purpose / Scope / Non-goals

交接已通过独立验收的 M4 驻留与驱逐实现、证据身份和恢复边界。本文件为文档交接，不授权执行后续阶段。
当前 **M4 PASS / STOPPED AT M4**；未推送，未读取或实施 M5+。不重复实现已验收 M2/M3/M4，不生成新的大计划。

## Architecture Constraints

- Catalog 为 owner-only 元数据权威；Registry current 为已注册资产唯一系统级 current 强缓存。
- 保留 M2 ownership/metadata/commit/serialization/GUID/alias 与 M3 request/generation/mount/Required/发布契约。
- 不重新引入 Asset 包装、并行 owning pool、URI 镜像缓存、新全局服务或另一条加载/上传路径。
- Handle 只有身份；AssetRef 为有效注册身份加 RAII owner-group pin；Ref 为具体版本强快照；SoftAssetRef 为 GUID。
  Resolve 不隐式 IO；复制/释放 pin 只访问独立原子 control。新 pin/加载/元数据变更只在 owner；不能用 use_count 推断业务需求。
- Required pins/精确 snapshots 跟随具体 Object 版本，包含 retired V1。Material 按实际 Shader/Texture 字段特化；动态绑定检查实际 retired snapshot 环。
- 区分 owner/main、JobSystem worker、ThreadPool IO worker、render submission 与 GPU queue/fence。
  CPU join、创建、上传提交、GPU 完成、RHI retirement 是不同事件；保留既有 CPU drain 与 RHI fence retirement。
- 不通过关闭多线程、graphics jobs、异步 PSO、热重载、正常业务路径、module guard 或弱化断言通过验收。

## Baseline

工作树：`C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine`；分支：`codex/asset-system-streaming`。

| 身份 | 值 |
| --- | --- |
| M4 已验收代码 checkpoint | `7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017` |
| M4 验收身份文档提交 | `b4e0351d8103871e2a853cfd28ec63e70f4108b7` |
| M3 已验收代码 | `31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e` |
| M3 身份文档提交 | `e67b4185fb9fd3aff812eb38e2836144402bac23` |
| M2 已验收代码 | `b57273c21b6fe361ce78349e53e7e428d798e345` |
| M4 Engine SHA256 | `e8f4ef43fecf1949f25f57e346df4256e7be91c7928170ad4b62649c7e4471bd` |
| M4 官方 suite ID | `6676adde6ef4eca8f073c945ad4a515da422d15a15eca792d59200352d5db71d` |

允许身份文档提交之后有纯文档提交；实际 HEAD/status 必须重新检查。M4 二进制在代码提交前构建，用 source-byte seal + DLL/suite hash
建立身份，不声称由提交 SHA clean rebuild。本次交接整理不重新编译、运行 native 或改变原验收结果。

上次核对只剩初始本地 `CMakePresets.json` dirty 与 `CMakeUserPresets.json` untracked；均为隔离环境，不提交。
保留所有后续新 dirty changes 与 junction，不 reset/checkout 覆盖。若发现新源码漂移，按当前 owning source 明确说明。

## Target Outcome / Relevant Files

恢复者应能区分已验收能力、未来设计、可复验工作输出和不可覆盖证据；在没有新授权时只恢复并 STOP。

先读工作树 AGENTS.md、ExecPlan README.md、progress.md、本文件、m4-validation.md、m4-residency-eviction.md。
需要核对上阶段具体契约时再读 m3-interface-contract.md / m3-validation.md；不要默认加载全目录和旧暂停 WIP。
architecture/index.md 指向的 asset-system/threading/runtime-lifecycle/rendering 与实际 owning source 是当前事实入口。

关键源码：Assets/AssetResidency/AssetRef/AssetRegistry、Framework/Common/ResourceMgr、Assets/AssetLoader/AssetEditor、Objects/Object、
Render/Material/FrameResource/RenderDefaults、Scene/Component、UI/GameUI、Editor 编辑会话和各实际消费者。
新增直接测试：Test/AssetResidencySmoke.cpp、AssetResidencyGpu.inl；既有 M2/M3 regression 保留。

## Milestones / Current Milestone / Progress

M0–M4 已验收；唯一当前交付为 **M4 PASS / STOP**。后续阶段尚未授权。以下为实际 M4 能力，不能当作未来 Scene/Entity Streaming 已完成：

- ResourceMgr-owned AssetLoader unified/single-flight、Required 调度、Mesh/Texture worker prepare、owner integrate/commit、GPU usable 后发布继续有效。
- Load 返回 AssetRef；Acquire 非阻塞并合并原加载路径；LoadSnapshot 明确返回 exact Ref。AssetRef 无 weak fallback/get/operator->。
- owner-group reasoned pins、10s 默认 grace、预算/手动 trim、保留 GUID/Handle/alias/child locator 的分组 eviction 已实现。
- dirty/edit/keep/in-flight 保护、取消/迟到完成、保存释放 dirty、普通 Unregister 拒绝业务需求、显式 delete/unmount 失效控制已实现。
- 具体版本 Required ownership、旧 Material V1 安全使用、current/retired binding cycle 拒绝、FrameResource retain 与原 RHI retirement 已验证。
- 部分 ECS Mesh/Material/animation/skeleton 为明确固定的实例版本；SpriteRenderer 跟随注册身份，Play 仍创建独立 runtime Material。
  不能由此推断 Scene 文档/实例分离或 entity streaming 已实现。

## Decision Log / Surprises & Discoveries

M4 精细决策、失败历史和修复原因见 m4-validation.md；不要根据旧 M2/M3 文档的“尚未实现 pin/eviction”回退当前实现。
普通 Unregister 拒绝 edit/dirty pin 是新安全契约，测试清理需释放 session 或显式失效，不能为旧清理调用去掉保护。
GUID 图不足以识别 retired exact snapshot 环；实际绑定图检查不可删。候选所有权只在成功 commit 后安装。
正常退出会持久化 Engine/Editor/dock 配置；启动输入 hash 与退出输出分别记录，不应把正常保存误当成启动漂移或无条件豁免差异。

## Validation

证据根：`F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M4_20261205_01/`。
入口：final-native-acceptance.json (PASS)、delivery-checkpoint.json、code-checkpoint.json、validation-06/sealed-inputs.json、driver-inputs-06.json。
最终聚合 SHA256：`99542f97b73b15e0105ebd691f847a0a48f23ca4182fd4d12f3171578eb2366f`。
详细报告 m4-validation.md；最终聚合观察 HEAD 为 b4e0351d，其后交接提交只有文档，不重新声称 native 复验。

- Debug06、25/25 封存检查通过；2146 source /38 binary /403 inputs /2 schemas；最终聚合2770项核验通过，无源码/二进制漂移。
- Residency stdout183（JSON182 在最后成功写报告断言前输出，未篡改原 JSON）、Registry259、Registration52、Persistence111、Pipeline1224。
  1000 owner-queued waiters=1 prepare/1 integrate/1 commit。
- 实际 GPU20cycles/110frames、shared B、retired V1、动态/retired 环、真实持久子资产 alias、CPU payload/native retirement PASS。
- 实际 Mesh/Texture decode2/hydrate2、first-load native/draw usable、CPU-only JobSystem lifecycle PASS。
- Editor 冷/热正常退出，Main180/Streaming2008、Play/Stop/Physics3D/scripts1/1；各3帧 FinalBlit 69/70/71、576x256，transport/pixels/代表帧检查通过。
- strict133资产/513文件静态包 PASS（runtime=not_run）；实际当前 Player 独立运行正常退出/首帧/scripts1/1 PASS。
  M3/M4 持久133资产/6子资产/81 Shader source+variant layouts/startup 相同；旧 M3 metadata 仅用于比较。

旧 build/binaries 在 `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/`，属于可覆盖工作输出。
任何后续覆盖前，将要复用的 M4 binaries/configuration/suite 冻结到新的任务 baseline 并核对上述身份；当前 M4 baseline/ 是更早冻结的 M3，不能误称 M4 freeze。
不能用 M4 二进制证明下一阶段通过。原 M3 根目录及 M4 失败证据不覆盖；新 fixtures/TEMP/TMP/cache/截图/log 写新的 F:/AiluEngine/TestArtifacts/ 任务目录。

## Known Follow-ups / Limits

- GBV errors0 != warnings0：M4 GPU313、load35、Editor270/271。未消除22个 reflection Type base 分配；M2 CRT同大小排除不是穷尽 OOM。
- Shader/Scene/Widget 和部分 animation/skeleton/external embedded Texture 仍在 owner，可超 soft budget；无性能结论。
- editor06 启动 RPC timeout 原因未查明；诊断未复现，不能声称已修复。诊断轮正常退出但插件端口 ERROR，仍 FAIL；final editor07 冷/热才 PASS。
  当时其他工作树占用17777，未触碰其进程；使用现成 AILU_BLENDER_LIVE_LINK_PORT=9249 进程级覆盖、插件保持启用；后续先检查端口。
- Editor manifest 必须精确恢复，不并发操作 wrapper；不在持有任务 DLL 的 native 进程运行时部署构建。全部本任务 native/debugger 已退出。
- 保留 compile/fixture/alias/cleanup/启动/端口/分析器 calibration/配置校验器失败，不把旧失败改写 PASS。
- 3帧/代表帧不是完整 B1 双主题/输入/长时序；cold 不是 OS/driver 全冷；控制交错不是穷尽 UAF；1000 requests 不是1000线程。
- Player author-source isolation 未确认；8个精确 MacType/Sogou DLL pins 非普遍隔离，guard 不可关闭。
  strict optional非Catalog PSO recipe skip仍保留。不作进程内存、GPU物理驻留或全进程无泄漏结论。

## Outcomes / Resume Protocol

M4 实现、验收、diff/架构审查、本地 checkpoint 已完成；STOP AT M4 / NO PUSH。
本次只生成交接，不授权下一阶段；恢复提示词与供用户另行发送的下一阶段授权模板见 resume-prompts.md。
默认只恢复上下文，核对 status/log、checkpoint祖先/后续源码漂移、证据与当前二进制身份后停止。
若用户在新会话明确授权下一阶段，才读取该阶段文件、依据其实际内容更新既有拆分式 ExecPlan，独立验收后停在用户新边界。
