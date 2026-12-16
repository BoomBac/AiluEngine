# 编译依赖优化 P1/P2（仅实现）

## Purpose
实现 2026-12-14 编译诊断报告列出的全部 P1/P2，减少公共实现传播、重复模板实例化和重复扫描/解析。

## Scope / Non-goals
P1：RHI Binding/Pipeline 算法移 CPP、TextureUtils 移 CPP、Component/Renderer 前向声明。
P2：Mesh span getter、Application/RenderPipeline/Dock/Widget 接口收窄、稳定 PCH、无 modules 目标关闭自动扫描、Lua registry forward 与 ScriptSystem 私有状态隔离。
不进入 P3，不改资产格式/渲染算法/UI交互，不合并生成 TU，不手工改 generated 文件。

## Architecture Constraints
保持 ownership、返回视图 lifetime、注册/订阅销毁顺序和线程责任；独立 RHI 类型消费者必须显式接上移出的实现。
保持既有 dirty changes；新 C++ 遵守160列与命名/控制语句风格。
**用户明确只实现、不编译，完成即停止**：不执行 build/configure/codegen，也不启动 Editor；验收门仅为源码/接线/静态检查。

## Baseline / Target Outcome
基线是当前 dirty checkout；诊断采集见 F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261214。
目标：八项 P1/P2 均有具体实现和静态检查，性能笔记准确说明机制与未编译/未测量边界。

## Relevant Files
Engine/Inc 与 Src 的 RHI/Types、Render/{Texture,Mesh,Renderer,RenderPipeline}、Scene/Component、Framework/{Common/Application,Script}；
UI/Widget、Editor DockWindow；Engine/Editor/AiluHeadTool CMake、独立 RHI consumer 接线。

## Milestones
- M1 implementation：八项独立工作包并行实现，以源码/静态接线检查验收。
- M2 review-and-note：整合检查、架构事实与中文性能记录；不编译。

## 全局规则 / Known Follow-ups
无 after 实测，不声称编译通过或实际加速。反射源扫描的输入头虽然修改，不手工刷新生成代码，后续正常构建再验证生成兼容性。
后续由用户另行安排一次 Debug 构建及 correctness/性能 A/B；不自动进入。

## Resume Protocol
读 README、progress 与当前 milestone；先查 live agents 与当前 diff，保留已完成工作，不启动构建。
