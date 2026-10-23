# M5 — Release Hardening、Shader Cook、运行时依赖收敛与端到端验收

**Prerequisite**: M4 PASS. **Deliverable**: 有审计依据、能脱离源码运行、失败可回滚、可重复验证的 Windows x64 Release Package。**Final milestone.**

## Purpose

确保 Pipeline 不只在开发机“碰巧能跑”，而具备可交付游戏样例所需的完整性：发布模式不假借旧 HLSL/FBX/Editor 文件兜底；Shader Variant、引擎资源和运行时 DLL 均被有意识地部署，包文件不可任意穿越路径；工具自动验证并为后续增量优化提供可信报告。

## Scope

- 审计 Shader 编译与动态加载入口，建立受控 Shader Cook/Shader runtime artifact 优先路径；至少覆盖发布样例使用的真实 variants。
- 审计必需/可选 DLL 和 runtime support（DXC、PIX、FBX、FSR/Streamline、脚本/音频/插件等按实际启动路径）；Development 与 Release 分级，避免不必要发布调试组件。
- Release Build Profiles 参数/配置净化、路径与哈希校验、subasset/payload 完整性、输出目录安全与回滚验证。
- 真正的离线/隔离目录自动 Smoke Test + 各类异常注入，结构化 `BuildReport/ValidationReport`。
- 计算产物大小分布、Cook 缓存命中率、打包耗时、未使用资产清理效果，给出实际已测性能基线。
- 编写最小的 Build Pipeline 使用说明与已知限制，标记完整 V1 发行能力。

## Non-goals

不承诺此阶段删除一切 HLSL 或支持动态任意 permutations；不改造通用 PSO/Shader 系统为全新架构、不做文件压缩/加密/热补丁/商店签名；不因 Release 优化而破坏 Debug 在 RenderDoc/PIX 下调试。

## Architecture Constraints

1. **显式支持范围**：Release 若遇到尚未 Cook 的 Shader variant 或不可静态追踪的运行时源文件，必须 fail 或使用 profile 明确批准的兼容路径，不能静默落回源码目录。
2. Shader key 必须涵盖 entrypoint、target/profile、defines/keywords/permutation、transitive include content、compiler version/flags、引擎 shader metadata/schema；不能只按 `.hlsl` 路径缓存。
3. HLSL include 中直接引用 `ShaderInterop.h` 等 header 的版本变化必须使相应 shader payload 失效；不能因为 CMake 单独复制了 header 而漏掉 cache invalidation。
4. ShaderCook 输出可复用已存在 Shader Artifact Cache（若可完整消费），不强制重复设计 ShaderCache 类；Cook 实际产物只允许 immutable bytes + explicit metadata，运行时不要求源码存在。
5. 调试符号 `.pdb` 默认不随 Release 包发布，可作为可选 separate symbols artifact；敏感路径/个人帐号/CI token 不得写入 Player package manifest/report。
6. 运行时 DLL 列表依据实际依赖/延迟加载审计，不把所有仓库 Ext DLL 一股脑复制；可选功能如 FSR/Streamline 不启用时不可要求对应 DLL 才能正常启动。
7. 保留上个成功包的失败回滚/安全删除不变量，升级算法须覆盖 Windows 文件锁、断电等无法实现“完全原子”的边界并准确报告。
8. 以图形真实启动为 Release 关键验收。CPU-only manifest-only check 不代表图形通关；无 GUI/GPU 的自动化只能将图形部分标记 blocked。

## Baseline

- M0-M4 已有可移动 Player、Manifest/Runtime mounts、Asset Closure、CookCache、CLI 与 Editor Build。
- `Player/CMakeLists.txt` 历史上始终 Stage DXC / FBX / PIX DLL，并把整个 `Engine/Res` 复制；当前 Runtime Shader `Shader::Create` / `D3DShaderCompiler` 有运行时编译行为，直接将全部 HLSL 删除可能致命。
- `Engine/Inc/Render/Shader.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Src/RHI/DX12/{D3DShader,D3DShaderCompiler}.cpp` 是先审核的 shader 来源；同时存在 `Doc/AiluEngine Shader Artifact Cache 一步到位重构开发文档.md` 可作为已有设计参考。
- 多处 Render Feature 使用 `GetResSysPath(L"Shaders/...hlsl")` 创建 shader；shader source usage 不全通过 AssetDatabase。

## Target Outcome

- `AiluBuild build --profile windows_release` 完整生成 Release package，自动通过 Manifest verification、file hash 校验、可移动启动及真实 scene render smoke。
- Shader 运行时加载优先 precompiled artifact；所有发布样例使用的 variants 在 build 前已按 key 枚举/编译，未覆盖路径在 report 显式列出，Release 策略拒绝误用。
- 关闭可选技术的 Profile 不携带相应可选 DLL；移除无关 debug/editor files，不影响 GPU 正常启动。
- 在不暴露源码/本地 Library/Editor 目录、从任意工作目录、可读但不可写 Data 的独立位置运行并退出成功。
- 在缺 DLL / 破损纹理 / corrupted manifest / build cancel / compile error / no write permissions 等情况下失败准确、可复核且不会破坏旧包。

## Relevant Files

- `Engine/Inc/Render/Shader.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Src/RHI/DX12/{D3DShader,D3DShaderCompiler}.cpp`。
- `Engine/Res/Shaders/**/*.hlsl*`, `Engine/Inc/Render/ShaderInterop.h`, `Engine/Src/Render/Features/*.cpp`。
- `Player/CMakeLists.txt`, `CMakePresets.json`, `Engine/CMakeLists.txt`, `Engine/Src/Framework/Plugin/PluginManager.cpp`。
- `Engine/Src/RHI/DX12/{FsrRuntime,StreamlineRuntime}.cpp`、Audio/Script 的动态加载路径；M2 `PackageBuilder/RuntimeManifest`，M3 Cook，M4 CLI/Editor。
- 现有 Shader/Renderer/Scene regression（`Test/`）；新增 `Test/BuildReleaseAcceptance.*`、必要的 Win32/PowerShell harness。

## Milestones

当前执行 **M5**，任务顺序：M5.1 运行时文件/variant 审计 → M5.2 Shader Cook → M5.3 DLL/配置裁剪 → M5.4 端到端故障验证 → M5.5 Legacy 收尾/发布说明。完成后 BuildPipeline V1 才能验收。

## Shader Cook Contract (targeted, not universal permutation explosion)

建议 manifest shader entry 中显式记录以下字段（名字按现有 Shader 类型调整）：

```json
{
  "logicalShader": "engine://Shaders/hlsl/standard.hlsl",
  "entryPoint": "VSMain",
  "target": "vs_6_0",
  "defines": ["USE_NORMAL_MAP=1"],
  "shaderKey": "sha256:...",
  "payload": "Engine/Shaders/Cooked/....dxil",
  "payloadHash": "sha256:...",
  "metadataVersion": 1
}
```

- 对 compute、ray tracing、shared HLSL include、multi-pass material，不能只枚举 VS/PS 两个 entry。先实际审计 Shader asset、Shader metadata/parser、runtime compile calls，再确定 Variant 枚举入口。
- 将引擎核心 built-in passes 与项目使用的 Material/keywords variants 分开：核心 pass 以显式登记清单覆盖，项目 pass 以 M1 closure/Material keywords 收集；动态变量/运行时热切换若不能静态枚举，要显式 profile whitelist。
- 不把 PSO 的 runtime driver-specific blob 当作跨机器可发布资产；仅缓存/发布可移植的 shader bytecode + 必要 metadata。PSO 继续由运行时针对机器创建。

## Implementation Steps

### M5.1 — 盘点所有发布期文件访问与 Shader variants

1. 全局搜索 `Shader::Create`, `ComputeShader::Create`, `RayTracingShader::Create`, `D3DShaderCompiler`, `.Compile`, `GetResSysPath(L"Shaders/`、HLSL `#include` 及 Runtime dynamic loading。
2. 运行代表性 Scene 的真实渲染/后处理/阴影/UI/动画等功能，记录运行期间读取的 shader path / metadata / entrypoint / keyword / compiler target；把静态搜索与动态 trace 合并，建立可审计的 `runtime-file-inventory.md` 或 JSON 机器清单。
3. 分类：`builtin-required`, `project-required`, `optional-feature`, `editor-only`, `build-input-only`。Release Profile 应能关闭不用的 feature，不能把 Editor shader 当常规 Runtime 必需。
4. 审计 ShaderInterop.h 的生成/复制链和 include 搜索目录；确保 shader source/header 变更会使对应 CookKey 改变。
5. 对可按需生成的变体定义显式列表与最大数量限制：不能为所有组合笛卡尔积爆炸式全编译。若有脚本生成 keyword，要求声明 runtime variants。

### M5.2 — Shader Cook + Runtime 容错

1. 优先检查已有 Shader Artifact Cache 的接口、版本/键语义/运行时反射信息，若已满足需求只需添加“从 Cache 导出到 Package/Manifest”能力；不足时提供最小转换器，不创建第二个并行缓存。
2. 编译 Shader 的 CPU-only 路径可使用 DXC（无 GPU device）生成 DXIL；任何 Runtime 特性需要 GPU 才能验证时，将编译与 GPU pipeline creation 分阶段，不混用。
3. ShaderKey 输入包括 source 与全部递归 include 内容、entrypoint、defines、target、compiler flags/DXC version、shader metadata 和对应引擎兼容版本。失败报告带 exact failing shader/variant/include chain 和编译错误。
4. 对已审计的 builtin passes 和项目 Material variants 生成 `shader-manifest` entries；需要 Runtime shader 名称映射到 bytecode/metadata；核心 Shader 运行时入口优先从 Manifest 查找，成功后直接创建 D3DShader/PSO；缺少 variant 在 Release 不尝试打开 repo HLSL。
5. Development profile 保留有意识的 runtime compile fallback（方便 shader 迭代/工具），Release 默认 strict precompiled；profile 中如有“带 HLSL 的 Release compatibility”必须清晰标记为有兼容依赖且另测，不可伪称 full cooked release。
6. 补 Shader unit/integration cases：普通 VS/PS、Compute、带一层与多层 include、宏变体、改变 ShaderInterop、编译器版本变化、故意编译失败、DXIL 文件损坏、缺 shader key、未声明变体。
7. 引入至少一段真实 RenderPipeline 发起的 Shader/PSO 创建并成功绘制的证据，而不只是离线 DXIL 编译 exit 0。

### M5.3 — Release DLL/Plugin/Config 裁剪

1. 审计 Player 的 import table (`dumpbin /dependents`) 与 `LoadLibrary`/动态插件代码；区分真正 OS-provided DLL、需要随包提供的第三方 DLL、按 Profile 启用才需要的 DLL。
2. 将 manifest 或 package plan 标记 module role/optional feature：例如不开启 FSR/Streamline 时不应要求该 runtime 插件及 DLL 才能启动；删除 optional DLL 后默认基本渲染正常。
3. FBX DLL：若 M3 的 Cooked Mesh/Animation 已不再运行时解析 FBX，则在 Release 删除它，并用隔离启动测试证明；若少数格式仍需 FBX，Report 标成 compatibility dependency，不擅自删 DLL。
4. DXC/DXIL DLL：若 Release 完全使用预编译 shader，确认所有代码（包括 fallback/runtime compute）都不再强依赖，再移除；若仍需要，按实际动态链接策略保留并标注。
5. PIX/Tracy/RenderDoc 和 Editor 专用资源只在明确 Development/诊断 Profile 进入包；独立 symbol 目录可选，不影响运行时。
6. 生成面向 Player 的精简 EngineConfig，不从 Editor 配置全文直拷；检查 Debug-only 开关/路径/个人环境变量不被写到 `player.json/BuildInfo.json`。
7. 检查 license/third-party notices（如果所用依赖要求随包分发），写入所需 Notice 文件；不要因体积小忽略分发授权约束。

### M5.4 — 全量验证矩阵与故障注入

1. 建小/中两个真实 test project：A（Scene+1 Mesh+Texture+Material+Camera+Sprite）、B（SkeletonMesh/Animator/Audio/Script/Prefab/后处理/Shader variants），覆盖在旧 Package Player 下容易漏的资源类型。
2. 为 CLI `build -> verify -> isolated_run` 定义脚本：复制 Package 到临时隔离目录，改变 cwd，保证测试运行没有访问/修改开发树；Windows 图形环境运行固定帧数或设置自动退出事件并收集帧输出/日志。进程超时/崩溃不算通过。
3. 跑 M0~M4 全部 Smoke；如 headless/offscreen 自动化已有，利用现有 Editor/Engine batch 模式来降低手工操作，但**不能**把 offscreen 与 Standalone Player 互相替代。
4. 给数据目录设置只读；验证加载不写 AssetDB、DDC、Manifest、payload；对 user writable logs/saves 的路径单独测。
5. 缺失 DLL、Manifest 损坏、payload hash mismatch、shader key 缺失、path traversal、依赖环、invalid profile、空间不足、输出路径锁定、取消、强制进程终止；按错误分类核对非零退出/日志/旧包保留。
6. 一次完整干净 Release build（cache cold）+ 第二次 warm build + 单个 Texture/Shader 修改构建；比较 payload hash、文件修改范围、耗时与包大小，输出数据表而非主观“快了很多”。
7. 对 Release 包做静态扫描：不能包含 `.pdb`（除非符号选项）、`Editor/`、用户绝对路径、完整源 FBX/PNG（对已 Cook 类型）、无用 Test scenes、`Library`、私有日志/缓存。
8. CI/Linux 无 Windows GPU 的情况下，静态/CPU-only 项可以通过，但 Release graphical acceptance 标记 `Blocked: no Windows GPU runner`，不允许改为 PASS；需找可用机器运行。

### M5.5 — 关闭 Legacy 与发布文档

1. 若新 Pipeline 各阶段已完整可用，将 CMake `package_player` 标注为 legacy（可移除前确认所有文档与 Editor 入口已迁移）；旧 workflow 的兼容 alias 可以改为调用新的 `AiluBuild`，但不可继续全量 copy 整个 Engine/Res。
2. 在 `Doc/` 补简短“如何从 Editor/CLI 构建示例游戏”的用户手册：配置 Profile、Include Scenes、AdditionalAssets、环境依赖、查看错误、分发包目录与外部 DLL 说明。
3. 报告分平台/每阶段时间、首包与增量包大小、Cook hit%、Release Shader variant 数量、compile failures、动态引用白名单与残留兼容类型。
4. 将后续 Pak/VFS、更多 asset cook types、Shader variant 剔除/尺寸优化、CI 远程缓存写成可执行的 Known Follow-ups，而不在本里程碑无限扩张。

## Automated Validation Matrix

| Scenario | Pass condition |
|---|---|
| Clean Release small project | build+verify+isolated Player render succeeds, exit=0 |
| Clean Release medium project | animation, script, audio, sprite, material and shaders can be exercised, no missing runtime files |
| Read-only Data + alternate cwd | no writes to resource mounts; Player still starts |
| Delete source repo after stage (isolated test) | no fallback/absolute path reference; Player still runs |
| Precompiled shader key absent | explicit shader diagnostic, Release does not runtime import HLSL |
| Include / ShaderInterop change | impacted variants recook; unrelated variants remain cache hits |
| Optional FSR/Streamline disabled | no unused runtime dependencies required for normal launch |
| Missing DLL / corrupted texture / bad manifest | stable nonzero failure, useful errors; old published package intact |
| Abort Stage | last successful package can still launch, temporary files do not become published |
| 3 repeated warm builds | stable asset/payload content hashes and expected cache behavior |

## Acceptance Criteria

- [ ] Release 对已支持 shader variants 可读取预编译 DXIL/metadata 完成真实渲染；未知 variants 有明确拒绝/受控兼容策略。
- [ ] Shader Key 涵盖所有有意义的 source/include/defines/compiler/metadata 输入，修改时失效正确。
- [ ] Runtime dependencies/DLL 清单有可复核的调用证据；Development 与 Release 发布内容不同且均可启动。
- [ ] A/B 两个项目通过真实 Windows x64 图形独立运行（固定帧数/退出码/场景及功能证据）；使用只读 Data 和隔离源码路径。
- [ ] 所有失败注入有明确诊断，取消/中断后旧发布包完好；没有危险 recursive deletion。
- [ ] build-report、验证报告、对比数据和打包手册已提交；所有先前 M0~M4 regression 仍通过。
- [ ] `progress.md` 标记 M5 PASS，记录实际通过日期、commit、工具链、GPU/驱动、命令、样例包路径、限制和后续任务。

## Failure Modes / Boundaries

- **删除全部 HLSL/DXC 就认为 cooked**：若运行时存在 direct Shader::Create/动态 variant，将直接崩溃；必须全路径审计与 fail-fast。
- **PSO binary 直接跨机器发布**：驱动/设备特定；发布可移植 shader bytecode，PSO 仍 runtime 创建。
- **把 optional DLL 当必需**：会在未开相应功能时让玩家因缺依赖无法启动；做 feature-aware pruning。
- **只检查 files 存在不运行 Player**：无法证明 PSO、Shader、GPU 上传及场景真正可用。
- **把缺 Windows GPU 的 CI 结果当作图形验收**：只能标记 blocked，所有 Acceptance 必须诚实反映环境。

## Current Milestone

M5 — Release validation；需要 M4 PASS。

## Progress

仅在 `progress.md` 记录实际验证通过/阻塞的 Release 项目、Shader variants 和运行时依赖。

## Decision Log

记录所有 Release shader 兼容白名单、保留/删除 DLL 的原因以及默认发布配置。

## Surprises & Discoveries

记录动态 Shader 创建、缺失的 transitive include、GPU/驱动兼容和独立包运行访问失败。

## Validation

报告两个真实 Windows x64 样例 isolated render 的命令/GPU/驱动/退出码及截图/日志证据；故障注入、冷热缓存和包大小对照。

## Known Follow-ups

Pak/VFS、multi-platform、remote cache、DLC/patching、进一步 shader pruning；全部另起后续计划。

## Outcomes

仅当 Acceptance Criteria 全部通过，才能在 `progress.md` 写 `BuildPipeline V1 release accepted`。

## Resume Protocol

只读 README、progress、M5；从最后缺失 shader variant / DLL / isolated smoke 失败证据继续。
