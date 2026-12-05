# Asset System 交接提示词 — M3 已验收

以下供用户选择并复制到新会话，不是当前会话的执行指令。仅生成/阅读本文件不授权开始 M4。
当前边界：M3 PASS / STOP；M3代码 checkpoint31b5ffaa，验收身份文档提交e67b4185，允许其后有纯文档提交。
旧 M2 交接保留历史；当前入口是 handoff-m3-accepted-2026-12-05.md。

## 提示词一：仅恢复 M3 上下文

```text
请先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m3-accepted-2026-12-05.md

仅恢复上下文并核对状态，不修改代码、不编译、不启动 native 进程，不读取或开始 M4。
工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M3已验收代码checkpoint：31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e
验收身份文档提交：e67b4185fb9fd3aff812eb38e2836144402bac23（允许后续纯文档提交）。

先读 AGENTS.md、ExecPlan README.md、progress.md、m3-validation.md、m3-interface-contract.md，核对 git status/log；
必要时读当前架构和实际 owning source，不把 README 最终目标或旧暂停WIP当作当前实现事实。
确认 HEAD 包含上述代码checkpoint，并检查后续源码差异；若存在漂移，明确列出，不 reset/checkout 或覆盖 dirty changes。
核对交接中的证据入口、旧二进制是否仍匹配验收SHA、本地CMake预设/junction及保留限制。
当前M3确有worker prepare和统一加载，但AssetRef仍没有RAII residency pin，也未实现自动eviction。
简要报告M3状态、源码/二进制身份与限制，然后保持STOP AT M3，等待新指令。
```

## 提示词二：在新会话明确授权 M4，验收后停止

只有准备推进 M4 时才发送以下整段；授权在用户实际发送后生效。当前生成该提示词不开始 M4。

```text
我现在明确授权继续 Asset System Streaming 的 M4，M4 验收通过后停止，不进入 M5。

先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m3-accepted-2026-12-05.md

工作树：C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M3已验收代码checkpoint：31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e
M3验收身份文档提交：e67b4185fb9fd3aff812eb38e2836144402bac23（允许其后有纯文档提交）。
M2已验收代码checkpoint：b57273c21b6fe361ce78349e53e7e428d798e345。

按交接恢复：先读该工作树 AGENTS.md、ExecPlan README.md、progress.md、m3-validation.md、m3-interface-contract.md，
核对 git status/log、M3 checkpoint祖先关系以及后续源码漂移。需要核对M3 AC时再读m3-load-pipeline.md。
再读取当前 m4-residency-eviction.md，以及 architecture/index.md 指向的相关架构和实际 owning source。
不要读取 M5+，不要把 README 的最终目标、M2旧实现或同日暂停WIP当作当前实现事实。
若发现新源码/dirty changes，说明实际差异并据源码处理，保留它们，不 reset/checkout 覆盖。

本提示词仅解除原“停在M3”的下一阶段限制，只授权M4必要的实现、旧路径迁移、文档同步和验证。
先依据M4实际内容确认范围、实现顺序、独立验收条件，更新现有拆分式ExecPlan；
不要重新生成大计划，不重复实现已验收M2/M3，不在M4未通过时进入下一阶段。
当前已实现：ResourceMgr-owned AssetLoader统一加载/single-flight、Required调度、Mesh/Texture worker prepare、owner integrate/commit、GPU usable后发布。
当前尚未实现：AssetRef RAII residency pin和自动eviction。不要从M3 PASS推断未来能力。

保持M2 ownership/metadata/commit/serialization/GUID/alias及M3 request/generation/mount/依赖/发布契约。
Catalog为owner-only元数据权威，Registry current为已注册资产唯一系统级current强缓存；
不重新引入Asset包装、并行owning pool、URI镜像缓存、新全局服务或另一条加载/上传路径。
区分Handle身份、Ref具体版本快照与M4将要实现的语义；不得以use_count推断业务需求，也不得用弱引用替换应存活的消费者。
明确区分owner/main、JobSystem worker、ThreadPool IO worker、render submission以及GPU queue/fence。
CPU join、资源创建、上传提交和GPU完成不可混为一谈；继续复用既有RHI fence retirement。
不以关闭多线程、graphics jobs、异步PSO、热重载、正常业务路径或弱化既有断言通过验收。

保留全部已有dirty changes；本地CMakePresets/CMakeUserPresets和junction仅是隔离环境，不提交为生产改动。
可以按明确文件ownership使用子代理并行，先约定接口，避免同文件覆盖。
尽量批量完成相关代码再集中编译；默认完整构建只用 cmake --build --preset build-debug，不用build-develop。
所有新fixtures、TEMP/TMP、缓存、截图、日志和测试产物写F:/AiluEngine/TestArtifacts/下新的M4任务目录，不覆盖M3证据。

M3证据根：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/
汇总：final-native-acceptance.json；封存：validation-11/sealed-inputs.json；详细结果/失败历史见m3-validation.md。
M3 Engine DLL SHA256：2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917
M3官方suite ID：be90167cba548261a110d516c9c18fe9893bc080a6068dffb15d6f78653b7042
旧build/binaries仍在F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/，属于可覆盖工作输出。
任何覆盖旧输出的构建前，将要复用的M3二进制/配置/suite冻结到新任务baseline目录并核对上述身份。
不能用旧M3二进制证明新M4通过；引用旧证据时说清未变范围、实际源码/二进制身份和无法再复验之处。

M3已通过：Debug、24/24封存检查、1000waiter=1prepare/1integrate/1commit、真实Mesh/Texture decode2/hydrate2、
CPU-only runtime、Editor冷/热两轮、各3帧FinalBlit、133资产/513文件strict包和真正Player正常退出。
这些只是M3基线，不是M4验收。为M4运行最小充分的新增/回归检查，再完成Debug及该阶段必要的原生验收。
区分源码检查、Debug、自动化、capture transport、图像/数值分析和实际视觉验收；渲染输出使用仓库ailu-render-frame-validation skill。
M3 F盘原生runner有硬编码目录/身份及参数前置；先检查后按M4新任务适配，不把FinalizeM3Evidence.py的M3 PASS当M4 PASS。
不要与持有DLL的任务native进程并发部署构建；Editor wrapper的临时manifest隔离必须精确恢复，不并发操作它。

保留全部失败和限制：GBV errors0不等于warnings0（M3 GPU35、Editor270/271）；
Shader/Scene/Widget及部分animation/skeleton/external embedded Texture工作仍在owner、可超soft budget；
22个reflection base Type分配报告未消除，M2 CRT同大小分配排除未穷尽OOM；
3帧/代表帧不是完整B1双主题/输入/长时序验收；cold不是OS/Engine/driver全冷；
1000owner排队请求不是1000线程或性能结论；控制交错不是穷尽所有UAF时序；
Player author-source isolation未确认，8个精确桌面DLL pins不等于普遍隔离；
strict包optional非Catalog PSO recipe skip仍保留。不要静默关闭module guard或把旧失败改写成PASS。
不作无证据的性能、进程内存、GPU物理驻留或全进程无泄漏结论。

完成M4实现 → 必要验收 → diff/架构审查 → 更新progress和验收报告 → 保存本地checkpoint，
然后明确停在M4，不推送，不进入M5。
```

## 使用边界

只恢复状态时用提示词一；准备推进实现时才发送提示词二。本文件更新不修改 progress.md 中的 M4 USER HOLD。
若用户另定范围，以用户最新明确授权为准，并在执行前同步现有计划。
