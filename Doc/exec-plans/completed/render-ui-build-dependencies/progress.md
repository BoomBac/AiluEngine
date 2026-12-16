# Render / UI 依赖治理执行记录

## Current Milestone

M5 完成。M1→M5 均按原计划的独立静态门槛通过；任务结束，不自动启动构建或性能采集。

## Progress

- [x] M1：BufferDataTypes、AssetRegistryLifetime，Shader/Material 完整资源及管理实现依赖收敛。
- [x] M2：PsoRuntimeTypes、CommandRecordingContext、CapturePassMetadata、ImageCaptureTypes；ShaderVariantHash 归 CoreType，Material 解除 Shader 依赖。
- [x] M3：UIRenderer 七处帧槽常量/DrawerBlock 依赖，UIStyleId、TextLayoutTypes 和 Basic 主题/字体依赖。
- [x] M4：26 个普通自由函数、4 个辅助类方法外移，真实消费者及三个独立目标列源补齐。
- [x] M5：Quaternion helper 复用、八处 span、光源文档三个方法、正常生成、最终静态审计和性能笔记。

## Decision Log

| 日期 / 阶段 | 选择 | 源码证据与影响 |
| --- | --- | --- |
| 2026-12-15 / 启动 | 按仓库大型任务规则拆分外部单文件计划 | README/progress/五个 milestone 文件；实施范围、独立验收及自动推进不变。外部原文保存在任务产物 source-execplan.md。 |
| 2026-12-15 / 启动 | 保留既有 dirty workspace，在其上做必要修改 | 起始 status、worktree/index patch、1944 个第一方 C++ 文件副本及诊断工具/文档副本保存在 F 盘。未 reset/checkout/stage/commit。 |
| 2026-12-15 / 全程 | 只实现和静态验收 | 外部计划明确禁止编译、链接、语法检查、测试程序、Editor 和性能复测；覆盖仓库默认 build-debug 验证步骤。 |
| 2026-12-15 / M1 | BufferDataTypes 保留 GpuResource.h | NativeHandle 是真实按值字段，定义属于该头；没有增加平行 native handle 合同。 |
| 2026-12-15 / M1 | Shader Texture setter 仅方法导出；PropertyBlock 析构单独导出 | 继承转换与 AL_FREE 在原 Engine CPP 中完成，封闭 DLL 链接缺口；不扩大类导出或改变分配器。 |
| 2026-12-15 / M1–M2 | Material 版本 fast path 保持 inline；完整 Shader 最终移除 | relaxed/acquire 与相等短路原文不变。ShaderVariantHash 迁入 CoreType 后，资源用 forward，属性值由 CoreType 提供。 |
| 2026-12-15 / M2 | Context 不采用 PImpl，不新增 CPP | 全类型体原文迁移，64 项 cache 与 64 项 inline binding/overflow 原样保留；算法仍归 GraphicsPipelineStateObject.cpp。 |
| 2026-12-15 / M3 | 使用已有帧槽常量和字体 owner Ref | 七处 array bound 指向同一 FrameConstants；Scope<TextRenderer> ctor/dtor 和 AssetRef<ComputeShader> 完整转换保持 CPP 上下文。 |
| 2026-12-15 / M4 | 保留 Basic/Container 完整基类及继承构造 | AddChild<T> 仍可实例化完整辅助控件；仅普通方法外移。 |
| 2026-12-15 / M5 | 复用既有 float FormatVector4 | 原 std::format 表达式、参数顺序及 precision 完全一致；实现已属于 Engine DLL 和 AiluMath 静态库，无目标配置改造。 |
| 2026-12-15 / 全程 | 不改默认名称计数器、AssetResidency/PageMgr、PCH/Unity/编译选项 | 这些方案涉及热路径、生命周期或独立性能实验，超出本计划范围。 |

## Surprises & Discoveries

- 实际仓库具有完整 CMake、VectorFormat.cpp 和已存在的 debug AHT，无外部源码包缺失 blocker。
- ComputeDispatchSnapshot 是 DispatchBindingSnapshot 的 alias，不能错误前向声明成 struct；Shader 保留等价 alias 与实际 snapshot 的 forward。
- RHI::EPrimitiveTopology 的真实定义在 RHI/Types/PipelineDesc.h，Context 显式依赖它。
- AHT 的单行 namespace 前向声明解析曾造成 Ailu::Ailu 元数据；改成多行、逐层闭合后正常生成恢复一致。新窄头也采用该安全声明形式。
- AHT namespace 缓存仅追加候选。已备份并初始化空缓存，通过现有 -force 正常重建；第一次缺缓存时退出 3，初始化空文件后退出 0。最终全量生成退出 0。
- AssetImportQueueSmoke 经 EditorPopup 使用 AddPropertyRow，除两个直接 Inspector smoke 外也必须列入新 CPP。三个目标均已补源。
- 独立复查补齐 SceneDrawSubmissionValidation.h 的 Material 直接依赖，以及七处通过 ObjectAssetDropdown 返回指针访问成员的 CPP。最终复查无新增确定缺失。
- 原始完整图为 1944 文件 / 11579 边 / 111 unresolved。补齐起始副本中未修改的 22 个 Plugins 文件后，完整基线图的统计、未解析清单及 reflection_outputs 与最初报告逐项一致。
- 唯一既有 include 环为 Scene/ComponentManager.h ↔ Scene/Entity.h；未为本任务修复该独立问题。

## Validation

所有结果均为静态证据，不是编译、运行时或性能验收。

| 阶段 / 检查 | 结果 | 证据 |
| --- | --- | --- |
| M1 原边界 + 新边界 | 59/59；15 项字段/热路径/生成核对通过 | m1-contracts-final.json、m1-static-audit.json |
| M2 Context/PSO/Capture | 65/65；16 项原文/生成检查通过 | m2-contracts-final.json、m2-static-audit.json |
| M3 UI 合同 | 73/73；14 项原文/槽数/生成检查通过 | m3-contracts-final.json、m3-static-audit.json |
| M4 普通方法外移 | 80/80；57 项签名/默认参数/唯一方法体检查通过 | m4-agent-boundaries-final.json、m4-function-audit.json；独立复查并补七处完整控件 include |
| M5 Math/span | 8 项表达式/目标归属/借用构造核对通过 | m5-math-span-audit.json |
| M5 Light document | 三个方法体等价、字段/反射标记/导出保留 | m5-asset-document-audit.json；AssetDocument.gen.cpp 与基线字节相同 |
| 全部原 47 条 + 新规则 | 80/80，原 47 条 JSON 逐项不变 | final-boundaries.json、final-static-audit.json |
| 第一方图 | 1951 文件 / 11734 边；0 条新增循环边，111 unresolved 清单与基线完全一致 | baseline-cycles-complete.json、baseline-final-inspections.json、final-boundaries.json |
| 组件族边界 | errors=[]，aggregate direct/reachable 均为 0 | final-component-families.json；该工具扫描范围不同，自己的 unresolved=98 不与头边界工具混算 |
| 正常 AHT / Lua 生成 | 最终 -force 退出 0；127 个输入的 GENERATED_BODY 行号匹配 | final-codegen.log、final-static-audit.json |
| 生成输出 | 比较 256 个文件；全部 gen.cpp 字节不变，只有 6 个 gen.h 的行号数字变化 | Shader、Material、Basic、UIStyleBasic、UITheme、AssetDocument；无手工修补生成源码 |
| 最终原文与范围审计 | 24 项通过，10 个迁移类型唯一，7 个新增源码文件；git diff --check 与新增源码空白检查通过 | final-static-audit.json、final-diff-check.txt、final-task.patch、final-task-changes.json |
| 消费者迁移 | 82 个文件仅增加/替换真实直接 include；逐头删除依赖与补充依赖有清单 | final-consumer-includes.json；无新增聚合头 |
| DLL / Math-only / source discovery | 静态核对通过，非链接证据 | Engine/Editor 现有 CONFIGURE_DEPENDS glob；三个 Test 显式列源；既有 VectorFormat 双目标与导出宏不变 |
| 编译 / 链接 / 运行 / 视觉 / 性能 | Not run | 遵循外部执行计划；未调用任何构建、编译器或测试程序 |

最终边界命令：

```powershell
python Tools/BuildDiagnostics/Check-HeaderBoundaries.py --contracts Tools/BuildDiagnostics/HeaderBoundaryContracts.json --milestone M5 --baseline-cycles F:/AiluEngine/TestArtifacts/RenderUiBuildDependencies-20261215-01/baseline-cycles-complete.json --output F:/AiluEngine/TestArtifacts/RenderUiBuildDependencies-20261215-01/final-boundaries.json
python Tools/BuildDiagnostics/Check-ComponentFamilies.py --output F:/AiluEngine/TestArtifacts/RenderUiBuildDependencies-20261215-01/final-component-families.json
```

最终报告另通过 --inspect 记录八个热点头的可达图。原边界工具新增 direct/transitive 模式、阶段过滤和 SCC 循环对照，没有扩展测量功能。

### Blockers

本次约定的实现与静态验收范围内无剩余 blocker。未执行的编译、链接、旧资产/UI/PSO 生命周期和性能验证属于明确的后续工作，不能当作本次已经通过。

## Known Follow-ups

- 用户另行授权后，执行 Engine/Editor/Player/独立 smoke 的实际 Debug 构建和链接，核实新导出、CMake 收源、Math-only 与 SDK 导入。
- 旧资产读写、光源迁移、PSO/FrameDebugger 开关、字体/主题/cache 与 GPU fence/跨帧 owner 生命周期回归。
- 同配置重复 Rebuild 与无插桩基线、增量触头实验；八分钟参考目标未在本轮测量或验收。
- AssetResidencyControl/Pin、Allocator PageMgr、更深的 Shader/AssetDocument/Type 拆分、默认名称 TU-local 计数器及 Lua 生成粒度优化仍独立评估。
- AHT namespace tracker 与只追加 namespace 缓存的行为是独立工具问题；本轮通过合法源码声明、正常全生成和输出对照处理，不修改生成器。
- 111 个 unresolved quoted includes 与唯一既有 include 环仍保留为工具/源码基线缺口。

## Outcomes

M1–M5 完成，全部静态里程碑通过。新增六个窄合同头和一个 Editor CPP，迁移上传/lifetime/runtime-key/录制/capture/文字布局值，保持字段、热路径与 owner 协议。
Shader/Material、CommandBuffer、UI/Inspector 与光源文档的实际消费者使用真实直接依赖；普通函数外移未改变签名、默认参数、回调与布局。

| 头 | 起始可达第一方文件 | 最终 |
| --- | ---: | ---: |
| Shader.h | 76 | 59 |
| Material.h | 90 | 67 |
| MaterialDrawState.h | 59 | 53 |
| CommandBuffer.h | 90 | 66 |
| UIRenderer.h | 97 | 67 |
| Basic.h | 63 | 57 |
| ComponentEditorHelpers.h | 126 | 65 |
| AssetDocument.h | 101 | 97 |

这些是同一文本图工具的范围变化，不能当作 TU 数、解析耗时或实测加速。编译/链接/运行正确性及实际编译收益均未测量。

性能工程笔记：`Doc/performance/2026/2026-12-15-render-ui-build-dependencies.md`。
长期事实同步至 `Doc/architecture/cpp-build-boundaries.md` 与 `asset-system.md`。

## Resume Protocol

本任务已在约定静态范围完成。恢复时先读 README、本进度和需要复核的 milestone，再读实际源码/diff及最终证据；不要重做已通过的阶段。
用户若请求后续构建/运行，按新请求和仓库规则执行，单独记录新证据；不要把本轮静态通过升级为实际运行或性能通过。
保留既有 dirty workspace；不自动提交、清理、构建、启动 Editor 或进行下一轮性能优化。

## Evidence

`F:/AiluEngine/TestArtifacts/RenderUiBuildDependencies-20261215-01/`：外部计划原文、起始 status/index/worktree patch、起始源码副本、各阶段审计、正常生成日志、最终差异和消费者清单。
