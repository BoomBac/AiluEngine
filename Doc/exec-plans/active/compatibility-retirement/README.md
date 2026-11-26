# AiluEngine 剩余兼容代码退役计划

## Purpose

优先移除旧契约及其调用面。对仍有价值的用户资产做一次性迁移，对可重建的派生缓存和包重新生成；Editor、Player 和正常构建最终只维护当前实现。本文记录建议与验收条件，实施状态见 [progress.md](progress.md)。

## Scope

范围取自本轮兼容／冗余审查与三批修复。最值得硬切的是 Surfel 无运行时效果的作者字段、Scene／Prefab 旧层级读法、Render 到 RHI 的旧纹理与格式接口。后两项今天仍有真实消费者，应先迁调用方与数据，再删除桥接。

## Non-goals

本计划不扩大为全仓所有 `Legacy`、所有后端或所有历史资产的清理。线程调度器、后台线程池、原生 UI、当前相机投影／曝光模式各自承担有效功能。Player 的打包格式另有活跃计划，扩展建议列在文末。

## Architecture Constraints

- Scene 的 GUID、Prefab 局部 GUID、父子关系、兄弟顺序和 override 属于持久语义。迁移后用重载得到的实体核对，不能只检查 JSON 能解析。
- RHI 管物理格式、资源、视图和 GPU 生命周期；RenderGraph 管视口相对尺寸、访问和 barrier。淘汰旧 DTO 时把这些职责留在各自的 owner。
- 反射改源 header，通过 AiluHeadTool 正常再生成。面板改动遵循 [UI 设计](../../../architecture/ui-design-system.md) 与 [布局契约](../../../architecture/ui-layout.md)。渲染输出改动依照[帧验证技能](../../../../.agents/skills/ailu-render-frame-validation/SKILL.md)留存证据。

## Baseline

2026-11-26 工作树，基于 `34fc5893`，包含三批尚在工作树内的修改。Prefab 三种组件恢复、空 GUIPass、重复哈希、旧排序、Camera 共有字段写入、Player 重读 manifest、JobSystem 所有权和旧资源搜索 API 均已修改。第二批的专项运行证据待补，详见[状态表](progress.md)。

## Target Outcome

发布版本只写当前场景／Prefab 格式，只接受支持的版本，同一个纹理只有一条明确的物理创建路径。无效算法参数和占位命令从 Inspector、自动化目录及资产写出端消失。旧输入得到可定位的错误，受维护的工程能从迁移副本正常打开、编辑、保存和重新构建 Player。

## Relevant Files

| 范围 | 当前实现入口 |
| --- | --- |
| Surfel | [组件](../../../../Engine/Inc/Scene/Component.h)、[单选 Inspector](../../../../Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp)、[自动化](../../../../Editor/Src/Automation/AutomationCaptureService.cpp) |
| 持久化 | [文档读写](../../../../Engine/Inc/Assets/AssetDocument.h)、[场景加载](../../../../Engine/Src/Assets/AssetHandlers.cpp)、[Prefab 实例化／刷新](../../../../Engine/Src/Scene/PrefabSystem.cpp) |
| 纹理与格式 | [旧纹理桥](../../../../Engine/Inc/Render/LegacyTexture.h)、[旧格式桥](../../../../Engine/Inc/Render/LegacyFormat.h)、[RHI 契约](../../../architecture/rhi-dx12.md) |
| 其他残留 | [ThreadPool](../../../../Engine/Inc/Framework/Common/ThreadPool.h)、[Renderer](../../../../Engine/Src/Render/Renderer.cpp)、[Engine 构建入口](../../../../Engine/CMakeLists.txt) |

## Milestones

| 顺序 | 范围 | 通过条件摘要 |
| --- | --- | --- |
| [M0 基线与上批验收](m0-baseline.md) | 补 Camera／Player 的专项证据，登记真实资产和外部使用方 | 能区分现存回归与硬切引入的差异 |
| [M1 Surfel](m1-surfel.md) | 移除失效算法的字段、面板与命令 | 旧参数不再写出，保留的 Debug／放置功能有正向用例 |
| [M2 Scene 与 Prefab](m2-scene-prefab-format.md) | 迁移仍需维护的内容，收敛运行时读写 | 当前格式往返语义一致，旧版本／未知版本明确拒绝 |
| [M3 纹理描述](m3-rhi-textures.md) | 迁移 Render 描述和创建调用方 | 资源尺寸、mip、视图和输出均经验证，旧 DTO 可删除 |
| [M4 格式枚举](m4-rhi-formats.md) | 迁移旧格式标识、持久化与工具后移除映射表 | 对照资产和 GPU 结果一致，旧 ordinal 无法被静默误读 |
| [M5 小型残留](m5-runtime-render-cleanup.md) | 退役后台池旧入口、空统计链和已停用的渲染实现 | 有效调用正常，已删接口、未调度的实例与空翻译单元消失 |

## 全局规则

每个阶段独立验证，写回结果、检查 diff 并通过验收后再进入下一阶段。删除需覆盖调用、反射、序列化、脚本、工具、测试和实际内容。保留旧资产样本作为迁移或拒绝用例；原来要求旧 reader 成功的测试要改写其预期。对外 C++ ABI 删除列出替代入口和重编要求。迁移默认写到新目录，记录输入版本、输出、拒绝原因及原件位置；交付方案与实际覆盖原件分别处理。

## Known Follow-ups

- **其他组件的 Scene／Prefab 恢复**：第一批共享了 Camera、PostprocessVolume 和 SkeletonMesh 的转换。DDGI 的 probe spacing／ray distance、Environment 的天空设置等仍在场景加载、Prefab 实例化与刷新中分别赋值。某类组件下次变更时集中其字段转换，并用非默认值对比三个入口；Prefab 的 override 选择、实体身份仍由 Prefab 层处理。[场景加载](../../../../Engine/Src/Assets/AssetHandlers.cpp) · [Prefab](../../../../Engine/Src/Scene/PrefabSystem.cpp)
- **Camera 单选专属字段**：Render Scale、Upsampling、镜头及曝光仍走定制回调。建议再统一成带快照的属性命令；仅在所选相机模式均可写时开放批量编辑。物理焦距模式继续显示计算所得 FOV。验收覆盖连续输入合并、每个实体分别还原、切换模式后重建控件。属于上次「共有字段」以外的功能工作。[Camera Inspector](../../../../Editor/Src/Inspector/ComponentEditors/CameraComponentEditor.cpp)
- **仅 manifest 的发行 Player**：建议与 [BuildPipeline 计划](../AiluEngine_BuildPipeline_ExecPlan/progress.md)合并安排。先让 CMake 的开发／最小包及两个 benchmark 产出有效 manifest，再令发行 Player 拒绝缺失、未知或 `loose_compat` 的 `assetMode`，老包从源工程重建。以启动场景、动态资产、损坏 payload 拒绝和基准可运行验收。独立 Runtime 的只传路径入口与 shader 编译策略分别审计，各有不同消费者。[Player 入口](../../../../Player/Src/PlayerApp.cpp) · [开发包](../../../../Player/CMakeLists.txt) · [E2E](../../../../Test/E2eBenchmark.py) · [Probe](../../../../Test/ProbePlayerBenchmark.py)
- **GpuTerrain／VoxelGI**：`SupportsView` 当前恒为 false，但保留了作者侧类型。若产品决定正式退役原型，盘点反射属性、`CVXGI` 组件、Inspector、Scene／Prefab 写出、Debug 视图和 shader 后一起切。以旧样本迁移报告及相关视图验证收尾。该决定独立于清理无调用的 `DepthOnlyPass`。[现状](../../../architecture/rendering.md)

## Resume Protocol

从本页进入 [progress.md](progress.md)，只加载当前 milestone 的文档、相应架构说明和源码入口。先记录工作树与外部工程版本，按通过条件记录证据。全部阶段通过后归档本目录，并把新的稳定契约同步到对应架构页。
