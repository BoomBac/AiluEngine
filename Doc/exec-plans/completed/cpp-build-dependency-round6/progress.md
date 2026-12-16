# Round 6 M1–M4 进度

## Current Milestone

M1–M4 静态实施及用户授权的 build-debug 已完成，构建退出码0。M5两端future已按追加要求应用当前主线工作区，build-debug已通过；运行与性能验证Pending。
M5两端future已应用当前主线工作区，独立补丁保留为回退边界；M6/M7未实施，目标PCH所有权、宏及构建调度策略保持。归档到 completed 表示实现、静态检查及默认Debug构建完成，不表示运行或性能验收完成。

## Progress

| 日期 | Milestone | 状态 | 实际变更与证据 | Pending |
| --- | --- | --- | --- | --- |
| 2026-12-15 | M1 Undo | Static passed | 16个函数体迁移逐一去空白比对；前后include列表、完整类型及直接消费者审计；5处测试source根覆盖19目标 | MSVC链接，Undo/revision/快照/场景命令 |
| 2026-12-15 | M2 JsonArchive | Static passed | 4段反射循环复用现有helper，2个Object重载唯一定义；48个真实消费者补Type.h；静态include图审计 | JSON round-trip、自定义路径、异常/缺字段 |
| 2026-12-15 | M3 特化 | Static passed | 4组8个方法体去缩进比对完全一致；export/default/开放模板检查 | DLL链接，Color/Matrix/Quaternion/Transform运行 |
| 2026-12-15 | M4 资产合同 | Static passed | 3个窄头；5段声明逐字搬迁；唯一owner/字段顺序/pin生命周期；真实CMake/AHT规则审计 | 新旧生成owner实际替换、构建、旧资产兼容 |

每项详细Acceptance Criteria、实现与证据见各mX文件。核心实现：Undo.h/.cpp、JsonArchive.h/.cpp、SerializeSpecializations.h/.cpp、
Assets/{AssetDependency,AssetLoadResultTypes,AssetEditSession,AssetCommon,AssetDocumentHeader,AssetEditor}.h；辅助修改为真实消费者直接include和Test/CMakeLists.txt。

## Decision Log

- 用户确认“推进M1–M4”，遵循原ExecPlan只实施/静态验收，显式不执行构建、codegen、Editor、smoke或性能测量。
- 按多里程碑规模拆分原计划；Doc/exec-plans/TEMPLATE.md不存在，使用原计划所有必要栏目。
- 当前主树有大量已有 staged/unstaged 修改，包括目标源码，基于当前内容精确增量修改，没有reset/checkout、提交或覆盖既有工作。
- 独立文件可并行准备，各里程碑按M1→M4顺序核对静态验收。最终另做跨项依赖和定义检查。
- SceneQueued显式外置默认移动操作以保留外置析构前的隐式可移动能力和noexcept；无新所有权访问API。
- SubAssetLoadResult单独窄值头避免session→AssetCommon；完整pin保持按值、原成员位置与生命周期。
- 不手改生成文件；真实规则已静态证明可发现新头、强制生成缺失输出并覆盖旧owner，实际输出等待用户后续验证。

## Surprises & Discoveries

- 默认git status访问DirectXTex子模块元数据被拒；后续使用--ignore-submodules=all读取主树，不访问第三方变更。
- 独立测试显式编入Editor实现，不能只依赖Editor主目标glob；在5处source根加Undo.cpp，既有复用规则覆盖19个目标。
- 独立复查发现TransformPropertyCommand.cpp失去Scene完整定义，已补Scene.h；Physics/MultiComponentEditor和WorldOutline也补实际依赖。
- 仅传StaticType()返回的Type指针和PropertyInfo引用不要求完整metadata；真实Type/Enum操作才补Type.h。
- 本机python别名不可启动，使用已有Node执行源码搬迁/文本检查，无新增工具依赖或构建策略。

## Validation

- 联合静态检查：git -c core.safecrlf=false diff --check（排除Engine/Ext）exit 0；未重写已有LF文件。
- 4个新增代码文件+6个计划文件+1个性能笔记，共11个新文件通过尾空白、冲突标记、结尾换行检查。
- 最终脚本核对Undo重头删除、JSON无Type完整操作、四特化各两声明/唯一CPP定义、资产4个struct owner唯一及DocumentHeader窄依赖，全部通过。
- M1迁移时比较16个函数体；M3比较8个函数体；M4比较5段声明；M2核对helper语义/4处分派及消费者文本include图。
- 架构更新：cpp-build-boundaries.md、asset-system.md。性能笔记：Doc/performance/2026/2026-12-15-cpp-build-dependency-round6.md。
- 没有执行configure/build/codegen/编译器/运行/性能采样，没有编译成功、运行通过或实际提速结论。

## Blockers

当前无构建阻塞。正常build-debug已生成AssetDependency.gen.*并更新AssetCommon.gen.*，旧依赖owner已移除；Engine/Editor链接成功。
独立EXCLUDE_FROM_ALL测试目标的编译、运行回归与性能实测仍未执行。

## Next Step

正常CMake regeneration、ailu_reflection_codegen与build-debug已完成，新生成源以bootstrap CPP收录并编译，旧owner退出，DLL链接通过。
后续按原计划验证Undo/Redo、revision恢复、基类快照、场景命令、旧JSON round-trip、Color sRGB、Matrix数组边界和依赖旧名映射。
如授权性能实测，先测本轮主线并保持相同生成状态/配置；M5–M7仍需独立范围，不能混入主线结果。

## Outcomes

本次授权的M1–M4实现与静态验收完成，未提交。已移除明确不必要的直接依赖边，保留开放模板、类型布局、序列化及所有权语义。
无本轮实测性能数据；110s/100s目标未验证。编译/生成已通过默认Debug构建；运行及性能Pending，不能把构建通过解读为完整功能验收。

## 后续构建验收 — 2026-12-15

- 授权：用户追加“编译一下看看”，原静态阶段不构建限制在本次验证范围内解除。
- 命令：cmake --build --preset build-debug（默认目标）；cache确认CMAKE_HOME_DIRECTORY为当前checkout，build根F:/AiluEngine/build/debug。
- 结果：exit 0，编译/构建error计数0；Engine_d.dll、Editor.exe及默认包含的插件/工具/测试可执行文件生成成功。未额外编译EXCLUDE_FROM_ALL目标，未运行任何测试或Editor。
- 正常CMake自动regeneration成功，AHT正常codegen完成；AssetDependency.gen.h/.cpp生成，AssetCommon.gen.*不再包含AssetDependency/EAssetDependencyType owner。反射全名仍为Ailu::AssetDependency、Ailu::EAssetDependencyType，bootstrap源AssetDependency.h.cpp已实际编译并链接。生成文件由工具更新，未手改。
- 本次未发生需要修复的编译错误，没有新增业务代码修改。日志中有2条C4273（LightTransportMathGpuSmoke/LightTransportPathGpuSmoke本地编译ShaderArtifact.cpp的BuildGraphicsShaderContentIdentity DLL linkage）和1条C4244（LightTransportPathGpuSmoke wchar_t→char）。未扩大范围修复这些本轮未修改位置。另有FreeType CMake兼容性提示及缺少PkgConfig提示，未阻塞。
- 日志：[build-debug-20261215-215515.log](F:/AiluEngine/TestArtifacts/CppBuildDependencyRound6_20261215/build-debug-20261215-215515.log)。本次不是受控Rebuild/性能A/B，不用本次耗时推断编译性能收益。

以上是新增的构建证据；前面的“未执行构建”条目记录最初静态交付阶段，当前状态以本节及Current Milestone为准。

## M5追加候选交付 — 2026-12-15

用户授权“进行m5”。M5 Static passed，详细记录与启用/回退命令见[m5-future-pch.md](m5-future-pch.md)。
交付candidates/m5-engine-future.patch与m5-editor-future.patch，各只增加一行future include，单独及联合apply --check通过；候选未应用主树。
已查现有tlog确认Engine/Editor PCH未覆盖future，普通依赖读取分别77/68条；这不是新的解析性能采样。三套目标私有PCH及业务必要include保持。
性能笔记：Doc/performance/2026/2026-12-15-future-pch-candidate.md。未执行候选build/codegen/A/B，没有提速结论。M6/M7未推进。

## M5追加主线应用 — 2026-12-15

用户要求“直接应用到主线”。两份补丁已应用（Engine/Inc/pch.h:37、Editor/Inc/EditorPch.h:14），业务头future依赖保持；反向apply --check与scoped diff --check通过，build-debug已通过。未提交，未执行性能A/B。

## M5主线构建结果 — 2026-12-15

Engine/Editor两端future已应用master工作区，cmake --build --preset build-debug exit 0，PCH重建及编译链接通过。
构建后的PCH依赖记录各自包含future和ppltasks.h，确认已覆盖预期头；独立补丁保留为回退边界，未提交。
无编译错误，3条既有位置警告；未运行测试/Editor、未做性能A/B，不宣称提速。日志：[M5 build-debug](F:/AiluEngine/TestArtifacts/CppBuildDependencyRound6_20261215/M5/build-debug-20261215-230304.log)。
