# AiluEngine Repository Instructions

## 1. Working principles

- 优先保持实现简单、直接和高效。简单模块不要过度工程化。
- 修改前先确认现有 ownership、lifetime、threading、serialization 和 data flow，不要仅根据类型名推断职责。
- 优先在现有架构的正确位置修复问题，不要为了局部方便创建新的全局单例、隐式全局状态或跨层依赖。
- 不要把聊天上下文当作项目长期事实来源。长期架构事实来自源码和 `Doc/architecture/`；长任务状态来自
  `Doc/exec-plans/active/`。
- 源码是当前实现事实的最终依据。架构文档若与源码冲突，应先确认实际行为，再修正文档或实现。
- 避免与当前任务无关的大范围重构、格式化、重命名或目录移动。
- 避免不必要的局部封装，优先使用引擎设施或者标准库

## 2. Code style

- 普通变量：小写和下划线组合，例如 `frame_index`。
- 类/结构体成员变量：以下划线开头，之后使用小写和下划线，例如 `_frame_index`。
- 静态变量：以 `s` 开头。
- 常量：小写 `k` 开头，之后使用驼峰命名，例如 `kFrameCount`。
- 类、结构体以及函数名称：驼峰命名。
- 默认按 160 列控制新增和修改代码的行宽；不要为了满足行宽机械拆碎可读性更好的表达式，禁止if/for 和单行语句在同一行
- 同时遵循仓库 `.clang-format` 的其余格式规则。
- 不要对未触及代码做纯格式化修改。

> Repository note: 当前 `.clang-format` 的 `ColumnLimit` 仍为 140。若希望格式化工具与本规则完全一致，应单独将其改为
> 120；不要在普通功能任务中顺手修改。

## 3. Build and validation

默认构建验证只能使用：

```text
cmake --build --preset build-debug
```

不要使用：

```text
cmake --build --preset build-develop
```

验证遵循“最小充分”原则：

1. 先运行与修改直接相关的最小测试、smoke test 或静态检查。
2. 再执行 `build-debug` 验证编译和链接。
3. 只有任务本身需要时才启动完整 Editor、执行图像捕获或更大范围测试。

涉及渲染结果、时序稳定性、RenderGraph pass/resource 输出或 before/after 图像验证时，使用：

```text
.agents/skills/ailu-render-frame-validation/SKILL.md
```

以下结果是不同的验证层级，不要混为一谈：

- 源码检查通过；
- Debug 构建通过；
- 自动化测试通过；
- capture transport 完成；
- 图像/数值分析通过；
- 实际视觉验收通过。

构建日志不要整段复制进任务文档。只记录失败 target、关键错误、涉及文件和最终处理结果。

### Test artifact location

- 临时测试文件、smoke/regression 日志、截图、capture、缓存和其他测试产物统一写入 `F:\AiluEngine\TestArtifacts\` 下的任务专属目录。
- 不要在项目 checkout 的 `TestArtifacts` 或 C 盘临时目录继续生成这类产物；复用已有证据时保留原目录结构，避免覆盖已有文件。

## 4. Repository map

主要目录：

- `Engine/Inc`：Engine public/internal headers。
- `Engine/Src`：Engine implementation。
- `Engine/Inc/RHI/DX12`、`Engine/Src/RHI/DX12`：DirectX 12 backend。
- `Editor/Inc`、`Editor/Src`：Editor-only code。
- `Player`：runtime player。
- `Test`：测试、smoke 和 regression executables。
- `AiluHeadTool`：reflection/code-generation tool。
- `Engine/Ext`：third-party dependencies。
- `Doc/architecture`：当前有效的长期架构事实。
- `Doc/exec-plans/active`：正在执行的长任务。
- `Doc/exec-plans/completed`：已完成任务的执行记录。
- `Doc` 根目录中的旧设计稿/任务包：历史参考资料，不自动视为当前架构事实。

默认不要修改 `Engine/Ext`，除非任务明确涉及第三方依赖。

## 5. Architecture source of truth

涉及某个 subsystem 的修改前：

1. 先阅读 `Doc/architecture/index.md`。
2. 只读取与当前 subsystem 相关的 architecture 文档。
3. 检查对应源码入口，确认文档仍与实现一致。
4. 如果任务会改变长期架构，完成代码后同步更新相关 architecture 文档。

不要为了“获取上下文”默认读取整个 `Doc/` 目录，也不要把旧 `Task_Package`、`Development_Plan` 或
`Refactor_Plan` 自动当成当前实现。

Architecture 文档描述“现在是什么”。

ExecPlan 描述“这次任务准备把它变成什么”，对拆分式 ExecPlan，只读取 README.md、progress.md 和当前 milestone 文件；
除非当前阶段明确依赖，否则不要读取其他 milestone 文件。

### Editor UI design contract

- 新增、修改或生成 Editor UI 代码前，必须阅读并遵循 `Doc/architecture/ui-design-system.md` 和 `Doc/architecture/ui-layout.md`。
- B1 Light / B1 Dark 共用控件几何与交互契约，颜色/状态通过对应主题及语义样式表达；不得只实现一套主题后假定另一套自动符合。
- 优先复用现有原生控件、布局 helper、字体角色和图标图集；不以静态覆盖层、文字占位图标或假业务状态模拟完成。
- 视觉和原生输入验证遵循 `Doc/editor-theme-visual-validation.md`；区分设计规范、当前实现能力与实际验收证据。

## 6. Generated reflection code

AiluHeadTool 扫描：

```text
Engine/Inc
Editor/Inc
```

典型生成文件位于：

```text
*/generated/*.gen.h
*/generated/*.gen.cpp
```

生成文件位于源码树并参与构建。

除非正在修改 generator 本身，否则：

- 不要手工修改生成文件；
- 修改带 reflection metadata 的源 header；
- 通过正常 code-generation/build 流程更新生成结果；
- 修改公共反射结构时检查 serialization 和旧资产兼容性。

详见 `Doc/architecture/reflection-codegen.md`。

## 7. Runtime architecture boundaries

高层依赖方向：

```text
Editor / Player
      ↓
    Engine
      ↓
Framework / Scene / Assets / Render
      ↓
GraphicsContext
      ↓
RHI / DX12
```

- Engine 不应依赖 Editor。
- `Application` 负责编排应用生命周期和 frame loop。
- `EngineRuntime` 持有主要 runtime subsystem 的生命周期。
- 新增长期 runtime subsystem 前必须先确认 owner、初始化顺序和 shutdown 顺序。
- 不要因为现有系统存在 `Get()`/singleton 接口，就默认新的 subsystem 也应该使用 singleton。

详见 `Doc/architecture/runtime-lifecycle.md`。

## 8. Rendering architecture

当前主要渲染路径：

```text
Scene
  ↓
Renderer scene extraction
  ↓
ScenePrimitive / PrimitiveData / ViewRenderData
  ↓
RenderFeature / RenderPass
  ↓
RenderGraph
  ↓
GraphicsContext
  ↓
RHI / DX12
```

`RenderObject`、`VisibilityObject`、`ViewEntity` 和旧 `FramePacket` 路径已移除。
当前 scene preparation/culling 通过 `Renderer` 的 `ScenePrimitive` / `ViewRenderData` 路径完成；
Pass 使用显式 Frame/Scene/View/Graph 上下文，不重新引入已移除的旧路径。

新的可选渲染能力优先通过 `RenderFeature` / RenderPass registration 接入，不要无必要继续增加 `Renderer` 对具体 feature 的
硬编码依赖。

详见：

- `Doc/architecture/rendering.md`
- `Doc/architecture/render-graph.md`
- `Doc/architecture/rhi-dx12.md`

## 9. Assets and scene boundaries

`ResourceMgr` 当前仍是较重的 orchestration facade，包含 asset database、import/reload、mount/path、runtime resource 等职责；
`AssetRegistry` 已承担稳定 handle、revision、publish 和 dependency state。

新增资产功能时，不要仅因为 `ResourceMgr::Get()` 易于访问就继续把所有逻辑塞入 `ResourceMgr`。

`Scene` 当前同时承担 entity ownership、hierarchy、ECS、persistent GUID、prefab、update 和部分 GPU/acceleration data 工作。
不要因为某数据“属于场景”就默认它必须成为 `Scene` 成员。

详见：

- `Doc/architecture/asset-system.md`
- `Doc/architecture/scene-ecs.md`

## 10. Threading

区分以下概念：

- main thread；
- render thread / render submission synchronization；
- `JobSystem` worker jobs；
- `Core::ThreadPool` background task pool；
- GPU queue/fence synchronization。

不要假设 worker job 可以直接访问 main-thread-only、Editor UI、Scene mutation 或 GPU API。

跨线程修改资源或场景时，优先使用现有的 queue / synchronization point / dispatcher 模式。

详见 `Doc/architecture/threading.md`。

## 11. Long-running tasks

跨多个阶段、多个 subsystem，或预计会经历多次上下文压缩的任务，应创建：

```text
Doc/exec-plans/active/<task-name>.md
```

使用 `Doc/exec-plans/TEMPLATE.md` 作为起点。

ExecPlan 至少维护：

- Purpose
- Scope / Non-goals
- Architecture constraints
- Relevant files
- Current milestone
- Progress
- Decision Log
- Surprises & Discoveries
- Validation
- Outcomes

每个 milestone 必须能够独立验证。

每完成一个 milestone：

1. 完成实现；
2. 执行对应验证；
3. 更新 ExecPlan；
4. 检查 git diff；
5. 再进入下一阶段。

不要依赖聊天上下文保存长期任务状态。

任务完成后，将 ExecPlan 移入：

```text
Doc/exec-plans/completed/
```

稳定、长期有效的设计结论提炼到 `Doc/architecture/`，不要永久只保留在 ExecPlan 中。

## 12. Change discipline

- 不要删除看似 unused 的代码，除非确认 runtime、Editor、serialization、reflection、generated code 和资产兼容性。
- 涉及 ownership、resource lifetime、main/render thread 交互时，显式检查初始化与销毁顺序。
- 修改公共数据结构时检查 serialization、reflection、generated code、asset version 和旧数据迁移。
- 修改渲染资源时检查 CPU ownership、GPU lifetime、frame resource 和 fence。
- 修改 RenderGraph resource access 时检查 import/read/write、资源状态、subresource 和 barrier 语义。
- Windows 下避免使用可能破坏 CRLF 的全仓库批量 `sed -i` 操作。
- 保留用户已有 dirty changes；不要用 reset/checkout 覆盖与当前任务无关的修改。

## 13. Performance engineering & knowledge retention

### 13.1 优化记录要求

所有以提升性能、降低资源消耗或改善执行效率为目的的代码修改，都必须在任务完成前创建或更新性能工程笔记。

适用范围包括但不限于：

- CPU / GPU 执行效率优化。
- 内存分配、数据布局、缓存局部性及内存带宽优化。
- 多线程调度、同步、锁竞争及流水线优化。
- 渲染提交、资源管理、数据上传及 GPU 资源复用优化。
- 算法复杂度、冗余计算及重复工作消除。
- 资产加载、序列化、文件 IO、网络传输优化。
- 编译、构建及编辑器工具效率优化。
- 普通功能开发过程中附带的具有实际技术意义的性能优化。

性能工程笔记统一存放于：

`Doc/performance/<year>/YYYY-MM-DD-<topic>.md`

同一任务中的相关优化可以合并记录，但不同的优化机制应分别解释。不需要为每个微小代码修改单独创建文档。

### 13.2 记录目标

性能工程笔记的主要读者是引擎开发者，而非负责继续执行任务的 Agent。

记录的核心目标是帮助开发者理解性能问题的产生原因、分析方法、优化机制、工程权衡以及可迁移的设计思想。

不得仅罗列修改的文件、函数和最终结果，也不得简单复述 git diff。

文档使用中文编写，保留必要的英文技术术语。

### 13.3 必须记录的内容

每份优化记录至少包含以下内容：

1. **问题与背景**：原有实现如何工作，问题出现于什么场景，为什么值得优化。
2. **根因与分析过程**：从什么现象或代码特征定位问题，真正的成本来源是什么，区分已确认事实与推测。
3. **优化方案**：修改前后的实现机制、数据流、执行流程及关键区别。必要时使用精简代码、伪代码、流程图或时序图。
4. **性能原理**：为什么该方案能够降低开销，从算法、数据结构、CPU/GPU 硬件行为、内存访问或线程调度等相关角度解释。
5. **工程权衡**：方案适用条件、引入的额外成本、潜在风险，以及为什么没有采用其他方案。
6. **效果与验证**：记录已有的性能数据、行为变化、复杂度变化及正确性验证结果。
7. **可迁移的经验**：提炼能够应用于其他模块或其他工程的通用优化思想，并说明如何识别类似问题。
8. **源码索引**：列出关键文件、类型和函数，方便开发者阅读实际实现。

### 13.4 性能验证原则

继续遵循最小充分验证原则。

- 优先复用任务过程中已有的 Tracy、PIX、日志、统计计数器、Benchmark 等证据。
- 如果已有可靠的优化前后数据，应记录测试条件、指标及对比结果。
- 如果没有现成性能数据，可以使用源码分析、操作次数、数据传输量、算法复杂度等解释理论收益。
- 明确区分实测结果、静态分析结果、理论预期及尚未验证的假设。
- 不得编造性能数据，不得将理论收益描述为已经证实的实际收益。
- 除非任务本身要求性能指标验收，否则不要仅为了补齐优化笔记而增加耗时的 Benchmark、完整场景测试、额外构建或图形捕获。
- 缺少实测性能对比不构成笔记交付失败，但必须明确注明。

### 13.5 文档质量与维护

- 优先解释 Why 和 How，而不是仅描述 What。
- 从实际代码和已获得的证据出发，不要生成脱离当前实现的通用技术教程。
- 简单优化简洁记录；复杂优化应充分解释机制、关键决策及其正确性约束。
- 不追求固定篇幅，不重复 ExecPlan 中的任务进度、完整构建日志或无关内容。
- 保留有学习价值的失败尝试及其失败原因。
- 历史优化记录不因后续实现变化而删除；必要时注明其已被新的方案替代。
- 性能工程笔记属于历史案例，不作为当前架构事实来源。
- 不要求 Agent 在普通开发任务开始时加载全部历史性能笔记。

### 13.6 任务完成条件

性能相关任务结束前，必须确认：

- 已完成对应的代码修改及必要验证。
- 已创建或更新性能工程笔记。
- 笔记准确反映实际实现，而不是最初计划。
- 已记录性能收益的证据等级及尚未验证的事项。
- 已在最终任务总结中提供性能工程笔记的文件路径。

缺少性能工程笔记时，不得将性能优化任务标记为完整完成。

### 13.7 参考示例

编写性能工程笔记前，参考 `Doc/performance/EXAMPLE.md` 中的组织方式、分析深度和证据表达方式。

示例仅作为质量参考，不要求机械复刻其篇幅和章节数量。根据优化的实际复杂度决定解释深度。

文档应使开发者在不了解本次 Agent 执行过程的情况下，能够独立理解问题根因、优化原理、方案选择及可迁移的工程思想。

优先保证技术解释的准确性和学习价值，而不是形式上的完整性。
