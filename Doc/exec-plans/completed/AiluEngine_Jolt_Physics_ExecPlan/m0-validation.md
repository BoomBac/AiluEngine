# M0 — Validation

## Gate

Passed（2026-11-06）：M0.1–M0.4 完成，三个 Acceptance Criteria 全部通过。此次执行仅完成 M0，不进入 M1。

## Provenance / M0.1

- 2026-11-06，checkout `C:/Users/liusongchen_e/OneDrive/AiluEngine`，`master`，HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
- 开始时 `git status --porcelain=v1 --untracked-files=normal` 为空；计划中的旧 dirty 基线已不适用，未恢复任何历史文件。
- CMake 4.2.0；`build-debug` → configure `debug` → `F:/AiluEngine/build/debug`，Debug，VS18 2026 x64，MSVC 19.50.35727.0。
  Cache 的 `CMAKE_HOME_DIRECTORY` 指向当前 checkout；产物根 `F:/AiluEngine/artifacts`。
- SDK：官方 [v5.6.0](https://github.com/jrouwe/JoltPhysics/releases/tag/v5.6.0)，commit `e77f175595e64cb44218cc9d9d56fc365ad0e36a`，MIT（SDK 根 LICENSE）。
  位置 `Engine/Ext/Packages/JoltPhysics-5.6.0`，已被现有 Packages ignore 规则排除，不修改第三方源码。
- 获取命令：`git clone --depth 1 --branch v5.6.0 https://github.com/jrouwe/JoltPhysics.git Engine/Ext/Packages/JoltPhysics-5.6.0`；
  `git ls-remote` 与本地 `rev-parse HEAD` 均返回上述 SHA。离线复用保留此 checkout（含 `.git`），通过 `AILU_JOLT_SOURCE_DIR` 指定。
- 已读取锁定版本 `Build/CMakeLists.txt`、`Jolt/Jolt.cmake`、`HelloWorld/HelloWorld.cpp`、Memory/RegisterTypes/JobSystemThreadPool 实现。
  Build 在子项目模式不创建 SDK sample/viewer；Jolt.cmake 默认降为 C++17，接入后须对 Jolt target 显式设 C++20。

## Configuration contract

以下配置已在 M0.4 对实际生成项目/Cache 复核，23 项检查全部通过。

| 配置 / 实际 SDK option | 值 / 说明 |
| --- | --- |
| JPH_BUILD_SHARED_LIBS | OFF，Engine PRIVATE 链接静态 Jolt；smoke 直接链接 Jolt |
| CXX_STANDARD / target feature | 20；不更改 Engine 标准 |
| USE_STATIC_MSVC_RUNTIME_LIBRARY | OFF；target CRT `MultiThreaded$<$<CONFIG:Debug>:Debug>DLL`，Debug /MDd |
| CPP_EXCEPTIONS_ENABLED / CPP_RTTI_ENABLED | ON / ON，与 Engine /EHsc、默认 RTTI 一致 |
| USE_ASSERTS | ON，错误回调使 smoke 失败 |
| DOUBLE_PRECISION / OBJECT_LAYER_BITS | OFF / 16，CPU 单精度 |
| 浮点模型 | SDK 自身 `Build/CMakeLists.txt` 设置 `/fp:fast`，仅作用 Jolt 子目录；Engine/smoke 保留默认模型 |
| USE_SSE4_1、USE_SSE4_2、USE_AVX、USE_AVX2、USE_AVX512 | 全 OFF，Windows x64 SSE2 基线 |
| USE_LZCNT、USE_TZCNT、USE_F16C、USE_FMADD | 全 OFF，无 host-native 探测 |
| JPH_USE_DX12、JPH_USE_VK、JPH_USE_MTL、JPH_USE_CPU_COMPUTE | 全 OFF；刚体 CPU 模拟不依赖额外 compute 接口 |
| OVERRIDE_CXX_FLAGS / INTERPROCEDURAL_OPTIMIZATION | OFF / OFF，不覆盖用户 Debug flags 或启用 LTO |
| FLOATING_POINT_EXCEPTIONS_ENABLED / CROSS_PLATFORM_DETERMINISTIC | OFF / OFF，不承诺跨平台确定性 |
| GENERATE_DEBUG_SYMBOLS / ENABLE_ALL_WARNINGS | ON / OFF，保留调试符号，不引入 SDK /Wall /WX |
| DEBUG_RENDERER_IN_DEBUG_AND_RELEASE / DEBUG_RENDERER_IN_DISTRIBUTION | OFF / OFF |
| PROFILER_IN_DEBUG_AND_RELEASE / PROFILER_IN_DISTRIBUTION / JPH_USE_EXTERNAL_PROFILE | OFF / OFF / OFF |
| DISABLE_CUSTOM_ALLOCATOR / USE_STD_VECTOR / ENABLE_OBJECT_STREAM / ENABLE_INSTALL | OFF / OFF / OFF / OFF |
| 任务 / scratch | smoke 固定 2 workers（另验证 0 workers），不用 hardware_concurrency()-1；10 MiB TempAllocatorImpl |

## Execution record

| 编号 | 修改文件 / 执行 | 结果 / 剩余问题 |
| --- | --- | --- |
| M0.1 | 仅本报告与 progress；环境检查、官方 revision 查询、SDK checkout 与源配置核对 | 完成；尚未编译 SDK |
| M0.2 | `Scripts/cmake/Jolt.cmake`、`Engine/CMakeLists.txt`；`cmake --preset debug`，检查生成 Jolt.vcxproj | 已生成独立 `_deps/ailu_jolt-build`；C++20、/MDd、EHsc、RTTI、asserts、16-bit layer 与无扩展 SIMD 定义已核对；未修改 preset 或全局 flags，编译待 M0.4 |
| M0.3 | `Test/JoltSdkSmoke.cpp`、`Test/CMakeLists.txt`；SDK API 逐项对照锁定 HelloWorld/源码；随应用分发 MIT notice | 实现 100 次完整 SDK 周期、600 步/尾部 120 步范围、0 worker、异常清理和分配计数；编译运行待 M0.4 |
| M0.4 | 所有实现文件与本阶段报告/progress；显式 smoke 构建/运行、配置诊断、完整 Debug、显式 Player、diff 审查 | 全部通过，命令/用例见下；无剩余 M0 问题；M1 未开始 |

## Acceptance

证据目录：`F:/AiluEngine/TestArtifacts/jolt-physics-m0-20261106-001/`。
旧 tlog 包含历史 GoogleDrive 路径，不能作为本次二进制来源证据；使用重新 configure 的项目及本次构建输出。

| 用例 | Expected | Actual | Status / evidence |
| --- | --- | --- | --- |
| 独立 Debug smoke 编译 | 只链接 Jolt，不依赖 Engine/窗口/GPU | 最终 build-debug target 构建 exit 0，无新增编译警告 | PASS / `build-smoke-final.log` |
| 600 步落地，尾部 120 步 | 全步位置/速度有限；尾部 y ∈ [0.47,0.53]，末速 <0.05 m/s | 101 例尾部 y min=max=0.479999751 m，尾部最大速度 0，全部休眠 | PASS / `smoke-final.log`、`numeric-summary.json` |
| 100 次完整 SDK 周期 | 每次 factory/types/jobs/world/body 创建和完整注销；无 SDK 错误 | 100 例 2-worker 全部通过，每次 body count 清零、Factory 清空、JPH 活跃分配块=0、errors=0 | PASS / `smoke-final.log` |
| 零 worker 同步路径 | 不创建 SDK workers 仍完成数值用例 | 第 101 例满足相同阈值、分配块归零 | PASS / `smoke-final.log` cycle 100 |
| 异常 teardown | body 创建后注入异常，RAII 完整释放 | 捕获指定异常，Factory=null、JPH 活跃块=0、errors=0 | PASS / `smoke-final.log` 末行 |
| 配置隔离 / 缺失 SDK 诊断 | ABI 相容，SDK usage PRIVATE，无全局 flags/cache 泄漏；不可用时失败 | 23 项全部通过；缺失及非法 revision 的独立 CMake probe 均明确失败并显示 SDK 路径/修复提示 | PASS / `configuration-results.json`、两个 `*-dependency.log` |
| 完整 Debug 构建 | 当前 checkout 默认 target 编译链接成功 | 最终 build-debug exit 0，Engine/Editor 产物来自本 checkout | PASS / `build-debug.log`、`build-debug-final.log` |
| Player 链接兼容 | 排除默认构建的 Player 显式编译链接成功 | `build-debug --target Player` exit 0 | PASS / `build-player.log` |
| MIT notice 部署 | 仓库 notice 与 SDK LICENSE 一致，应用产物包含 notice | Editor/Player/Test 目的地 hash 与源一致 | PASS / `delivery-manifest.json` |
| 最终源码 / 二进制来源 | 当前配置 smoke 为最新，实际运行二进制 SHA 一致 | `build-debug --target JoltSdkSmoke` exit 0，SHA256 `DA09B76CBD228805D6EBC5B8E843FE28495DC7DF26E3EFC762F1C49DBD216B41` 与已运行版本一致 | PASS / `build-smoke-verified.log`、`smoke-binary-sha256.txt`、`source-project-hashes.json` |

数值阈值未调整；SDK `PhysicsSettings::mPenetrationSlop` 默认 0.02 m，测试沿用默认求解设置。
源文件、生成项目与最终二进制 SHA256 在证据目录保存；不使用旧二进制替代本次构建结果。

实际命令（工作目录均为本 checkout；stdout/stderr 保存到上表日志）：

```powershell
cmake --preset debug
cmake --build --preset build-debug --target JoltSdkSmoke
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/JoltSdkSmoke.exe
python F:/AiluEngine/TestArtifacts/jolt-physics-m0-20261106-001/summarize-smoke.py
cmake --build --preset build-debug
cmake --preset debug -UUSE_STATIC_MSVC_RUNTIME_LIBRARY
python F:/AiluEngine/TestArtifacts/jolt-physics-m0-20261106-001/validate-configuration.py
cmake --build --preset build-debug
cmake --build --preset build-debug --target Player
cmake --build --preset build-debug --target JoltSdkSmoke
```

上述正式 configure/build/smoke/检查命令退出码均为 0；缺失/非法 SDK 的 negative probe 预期非零，工具明确返回 CMake FATAL_ERROR。
`-U` 仅移除本次初版接入引入、基线不存在的 SDK CRT cache，修正后的接入自行清理新增项，不要求用户例行使用此参数。

初次独立构建出现 ObjectLayer → BroadPhaseLayer::Type 的 C4244，已按已知两层映射显式转换，最终独立构建无此警告。
首次配置检查发现 SDK `cmake_dependent_option(USE_STATIC_MSVC_RUNTIME_LIBRARY)` 即便有局部 normal variable 仍写 cache；
接入在 add_subdirectory 后恢复原 cache 值/类型/help，原先不存在时删除 SDK 新建 cache 项，实际 target CRT 仍明确 /MD[d]。
最终 23 项检查确认 SDK options 不留通用 cache、根 CXX flags 与基线一致；Engine/Editor/Player 产物和 notice 已核实。
`git diff --check` 通过，未修改 preset、场景/资产/物理运行时代码或生成反射文件，SDK tracked 源码无修改。

## M1 SDK contract (handoff only)

本节记录所锁源码约束，不表示 M1 已实现。

1. `Jolt.h` 必须早于其他 SDK headers；所有 SDK 调用前安装 allocator，再安装 Trace/Assert 回调。
   `Core/Memory.cpp` 的五个 allocator hooks、`Core/IssueReporting.h` 的回调及 `Factory::sInstance` 是所链接 SDK 实例的共享状态。
   Engine 私有静态链接 SDK；不得由每个 World 重复注册，不允许其他 DLL 私自创建另一套物理 owner。
2. runtime owner 创建 Factory、赋给 `Factory::sInstance`，再 `RegisterTypes()`；它也初始化碰撞 dispatch/default material。
   `RegisterTypesInternal` 校验 JPH_VERSION_ID，配置不一致会 trace 后 abort，不能靠捕获异常恢复。
3. owner 管理受控共享 jobs；scratch 必须在每次同步 `Update` 完成前存活，不能让并发世界更新共享同一无锁 stack scratch。
   M0 使用 10 MiB TempAllocatorImpl、2 workers；0 workers 可由调用线程执行。M1 的实际容量/线程预算仍须在该阶段验证。
   `PhysicsSystem::Update` 等待 barrier 并销毁 barrier 后返回，读取/写入 ECS 只能在同步边界外进行。
4. World 持有其 bodies/shapes 和 entity mapping；layer mapping、两种 filter 必须比 PhysicsSystem 活得久。
   SDK worker 中的 contact/activation 回调只记录线程安全数据，不能触碰 ECS/脚本/UI。
5. teardown：禁止新提交，等待所有 Update/回调完成，remove/destroy bodies，释放所有 World/Shape 引用，join/destroy jobs、释放 scratch，
   `UnregisterTypes()`，删除 Factory 并清空 `sInstance`，最后恢复/清空不再使用的回调及 allocator 依赖。
   `UnregisterTypes()` 清 Factory registry/default material；不自动销毁用户 World。
   M0 的 RAII 作用域保证注销前 world/jobs/scratch 全部释放；异常注入点在 body 创建完成后。
6. EngineRuntime 现有源码中，SceneMgr 在 Initialize 后半段创建；Shutdown 已分 BeginShutdown、Drain、ShutdownScenes，随后释放 SceneMgr。
   后续 owner 应早于 SceneMgr 初始化、晚于全部场景销毁注销。`SceneMgr::ShutdownScenes` 覆盖普通、temporary、runtime 和两类 retired 场景。
   RenderPipeline 在 WaitForRender 后释放 retired 场景的同步点必须保留。
   EngineRuntime 当前析构不自动调用 Shutdown，初始化失败必须由物理 owner 自行 RAII 清理；同一 owner 重初始化和多实例互斥留给 M1 验证。
7. smoke 使用线程安全的 JPH allocator 活跃块计数，不能据此宣称所有 CRT/OS heap 分配无泄漏；硬 OOM/SDK abort 不属于 C++ 异常清理证据。
   本次没有 Editor/Player 运行、GPU、视觉、ECS、资产迁移或性能验收；M0 只证明 SDK 和 Debug 构建链路。
