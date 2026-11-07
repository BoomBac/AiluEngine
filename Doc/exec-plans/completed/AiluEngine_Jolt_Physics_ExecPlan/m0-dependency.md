# M0 — Dependency and SDK Smoke

## Purpose / Entry Gate

起始阶段；确认 Jolt 可在本项目构建约束下可靠使用。仅需要 README、progress 和本文件。

## Scope / Relevant Files

`Engine/CMakeLists.txt`、`Scripts/cmake/`、`Test/CMakeLists.txt`；拟新增 SDK smoke target。
本阶段不注册场景系统、不改变资产或 Editor。

## Implementation

1. 记录 checkout/commit/dirty delta、CMake/MSVC/debug preset 和输出目录；核实 CMakeCache 来源。
2. 从官方仓库选定稳定 tag 并锁定完整 commit，记录许可证及依赖来源；不跟踪浮动 master/latest。
   沿用仓库依赖布局，优先可复现的缓存/本地 SDK 路径；缺依赖明确失败，不在每次构建中隐式联网更新。
3. 建立私有 CMake target 链接；核对 C++20、x64、Debug CRT、异常/RTTI、断言、SIMD 指令集和精度配置。
   禁止 SDK 全局选项污染整个工程；关闭非必要 sample/viewer；不要改写用户现有 preset 的其他选项。
4. 最小测试只使用 SDK：初始化、创建地面/动态方块、固定步模拟、释放全部对象并注销；不依赖 GPU/窗口。
5. 核对所锁版本的 allocator/factory/type registration、任务设施、scratch memory 和错误回调要求。
   为 M1 留下初始化/销毁顺序及多实例限制，失败配置给出可诊断错误。

官方入口：[Jolt](https://github.com/jrouwe/JoltPhysics)、[CMake HelloWorld](https://github.com/jrouwe/JoltPhysicsHelloWorld)。
实施时以锁定版本源码为准，不把计划阶段的网页概述当 API 契约。

## Execution Checklist

按 M0.1–M0.4 顺序执行；每一项完成后在 progress 记录到具体编号。下列新增文件/target 是计划名称，不表示已经存在。

### M0.1 — 定位构建环境，不先修改代码

- 读取根 `CMakeLists.txt`、`CMakePresets.json`、`Engine/CMakeLists.txt` 中依赖根目录和 CRT 设置。
- 使用 `git status --short`、`git rev-parse HEAD` 记录基线；不要恢复 dirty preset 或 Test/CMakeLists.txt。
- 确认 build-debug 对应的 configure preset/binaryDir；从其中 CMakeCache 核对源目录、编译器、平台与依赖路径。
- 读取所选 Jolt 版本的 Build/CMakeLists 和 HelloWorld；在报告列出实际 option 名及值。
  本计划不预填未验证的 SDK 选项名，不能猜测名称后把“configure 没报错”当作生效。
- 输出：版本/commit、源目录、binaryDir、CRT、浮点精度、SIMD、异常/RTTI、线程数策略组成的配置表。

### M0.2 — 添加可复现依赖

- 建议新增 `Scripts/cmake/Jolt.cmake`；集中处理 SDK 根路径、缺失检查和目标创建。
- 优先使用现有依赖根下的固定 revision 源目录；若使用 FetchContent，必须锁 SHA 并明确下载缓存位置。
  SDK 属于依赖，不放测试证据目录；日志及运行 fixture 才放专属 TestArtifacts 目录。
- SDK 已有目标时不要二次 add_subdirectory；独立 binaryDir，避免覆盖 SDK 源目录或用户缓存。
- 仅 Engine PRIVATE 链接 SDK；M0 smoke 直接链接 SDK，不能为了方便链接整个 Engine。
- 首版按 CPU 单精度构建，SIMD 以目标机器共同支持的级别为准，不启用 host-native 探测来隐式提高最低要求。
- 暂不新增“多个物理后端切换”选项；依赖不可用时给出根路径和修复提示，禁止静默回退旧求解器。
- 检查目标级配置是否满足 SDK 要求；无法局部设置时先记录所选 SDK 的真实限制，再做最小调整。

### M0.3 — SDK smoke executable

- 建议 `Test/JoltSdkSmoke.cpp`，target `JoltSdkSmoke`；沿 Test/CMakeLists 的输出目录和 add_test 风格注册。
- 最小程序结构：注册 allocator/错误回调 → factory/types → scratch/jobs → world/layer filters → bodies → Step。
  具体 API 签名逐项参照锁定版本 HelloWorld，不能凭本计划的概念名字调用 SDK。
- 地面取半尺寸 (10,0.5,10)、中心 (0,-0.5,0)，动态 box 半尺寸 (0.5,0.5,0.5)、中心 (0,5,0)。
  重力 (0,-9.8,0)，恢复系数 0；显式激活动态体并设置静态/动态碰撞过滤。
- 每步读取位置、速度；存最终值和最后 120 步的 min/max。非有限数值、SDK 错误或阈值失败返回非零。
- teardown 必须先 remove/destroy bodies，再销毁 world/jobs/scratch，再注销 types/factory；异常路径同样释放。
- 100 次循环包含完整初始化/注销，不只重复 body 创建；不要用进程退出代替资源销毁验证。

### M0.4 — 验证与交接

- 实现后先针对新 CMake/源码检查目标依赖和配置，再执行允许的 build-debug 构建；使用核实后的二进制运行 smoke。
- 如果 target 使用 EXCLUDE_FROM_ALL，必须显式用 build-debug 的 target 构建；不能只跑全构建就声称测试目标已编译。
- 保存实际命令、退出码、每例结果和数值摘要。`m0-validation.md` 填入依赖表及 M1 所需生命周期顺序。

## Failure Boundaries

- 找不到 SDK、无法验证 revision、ABI/CRT 不匹配：停在 M0，不通过改 Engine 全局编译开关掩盖问题。
- 落地失败先检查激活、layer filter、重力、尺寸和时步；不先放宽数值阈值。
- 全构建若被已有 dirty changes 阻断，分别记录独立 smoke 结果和全构建失败；本阶段仍不 Passed。

## Tests

- 无渲染场景：水平地面顶面 y=0，半边长 0.5 m 方块从 y=5 m 无初速落下；60 Hz 模拟 600 步。
- 最后 120 步中心高度落在 0.5±0.03 m，位置/速度有限，末速度模长 <0.05 m/s；休眠时按静止检查。
- 初始化/创建/销毁重复 100 次，退出码 0；SDK 错误/断言为失败，记录对象计数或可用泄漏诊断。
- 执行 `cmake --build --preset build-debug`；核实使用本 checkout 的输出。

## Acceptance Criteria

- [x] revision、许可证、获取和离线重用方法及全部 ABI/编译配置可复现。
- [x] 独立 smoke 满足数值和生命周期条件；Debug 编译/链接通过。
- [x] 无生产场景语义改变；git diff 范围清晰；M1 SDK 契约记录在本阶段验收报告。

2026-11-06：M0.1–M0.4 全部通过，见 [m0-validation.md](m0-validation.md)。本次停在 M0，未开始 M1。

## Handoff

证据写入专属 F 盘目录；在本目录添加简短 `m0-validation.md`，记录命令和结果，不复制完整日志。
更新 progress；任一条件未满足保持 Failed/Blocked/InProgress，不进入 M1。
