# Asset System 交接提示词

以下是供用户选择并复制到新 chat 的提示词，不是当前 chat 的执行指令。
M2代码checkpoint为 b57273c2，后续纯文档提交不改变该实现基线。当前边界为 M2 PASS / STOP。

## 提示词一：仅恢复上下文

```text
请阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m2-accepted-2026-12-05.md

仅恢复上下文并核对当前状态，不修改代码、不编译、不启动 native 进程，不读取或启动 M3。
先读该工作树 AGENTS.md、README.md、progress.md、m2-validation.md，再按需读相关架构和源码。
确认 HEAD 包含已验收的 M2 代码checkpoint b57273c2；后续纯文档提交允许存在。
若发现后续源码漂移，说明实际差异，不 reset/checkout，不覆盖已有 dirty changes。
区分当前已验收交接和同日旧 handoff-2026-12-05.md（暂停WIP历史）。
简要报告 M2 状态、工作树/分支、剩余环境适配、证据入口及停止边界，然后等待新指令。
```

## 提示词二：明确授权开始 M3，完成后停止

只有准备开始下一阶段时才发送此提示词。它将新的执行边界明确限定为 M3，不授权进入 M4。

```text
我现在明确授权继续 Asset System Streaming 的 M3，M3 验收通过后停止，不进入 M4。

先阅读：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine/Doc/exec-plans/active/AiluEngine_AssetSystem_Streaming_ExecPlan/handoff-m2-accepted-2026-12-05.md

工作树：
C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine
分支：codex/asset-system-streaming
M2 已验收代码checkpoint：b57273c2（允许其后有纯文档提交）。

按交接恢复：先读 AGENTS.md、ExecPlan README.md、progress.md、m2-validation.md，核对 git status/log，
再读取当前 m3-load-pipeline.md，以及 architecture/index.md 指向的相关架构和实际 owning source。
不要读取 M4+，不要把 README 的最终目标或旧暂停WIP当作当前实现事实。

本提示词解除原“停在M2”的下一阶段限制，仅授权 M3 所必需的实现、旧路径迁移、文档同步及验证。
先依据 M3 实际内容确认范围、实现顺序和独立验收条件，更新现有拆分式 ExecPlan；
不要重新生成一个大计划，也不要重复实现已通过的 M2。

保持 M2 ownership/metadata/commit/serialization/GUID/alias 契约，不重新引入 Asset 包装、并行 owning pool、
URI镜像缓存或新全局服务；不以关闭多线程、热重载、正常业务路径或弱化断言通过验收。
明确区分 owner/main、JobSystem/ThreadPool worker、render submission 以及 GPU queue/fence。
保留全部已有 dirty changes；本地 CMakePresets/CMakeUserPresets 和 junction 是隔离环境，不提交为生产改动。

可以用子代理按明确文件ownership并行，但先约定接口，避免同文件覆盖；
尽量批量完成相关代码后集中编译，不每改一个文件就构建。
默认完整构建仅使用 cmake --build --preset build-debug，不使用 build-develop。
测试、fixtures、缓存、截图、日志和 TEMP/TMP 全部写 F:/AiluEngine/TestArtifacts/ 下新的任务专属目录。
不能用旧 M1/M2 二进制证明新 M3 通过；复用既有证据时说明未变的范围和实际二进制/源码身份。

运行与 M3 直接相关的最小充分检查，区分源码、Debug、自动化、capture transport、图像分析和实际视觉验收。
涉及渲染输出时使用仓库 ailu-render-frame-validation skill。保留失败记录及已有验证限制，不作无证据的性能结论。
现有 M2 原生检查器/runner只是复验入口，先检查参数与前置条件，避免与持有DLL的native进程并发部署构建。

完成 M3 实现 → 必要验收 → diff/架构审查 → 更新 progress 和验收报告 → 保存本地checkpoint，
然后明确停在 M3，不推送，不进入 M4。
```

## 使用边界

只需交接时使用提示词一；准备推进实现时才使用提示词二。
如果用户另定阶段边界，先同步 progress.md，再按新的明确授权执行。
