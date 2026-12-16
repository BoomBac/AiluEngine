# Progress

## Current Milestone

M2 实现、静态审查及 Debug 编译链接已完成。Agent 范围交付；M3 为用户自行运行的后续验收，不标记通过。

## Progress

- [x] 核对架构、现有 Full Sync、资产提交与 Scene mutation ownership。
- [x] 用户确认 Save Assets 原生按钮及自动化命令。
- [x] M1 静态验收：暂存 Scene 与独立 deferred metadata publication 方案成立。
- [x] M2 实现暂存提交、deferred 注册、显式保存和 UI/Automation 接入。
- [x] 80 条头文件编译依赖边界静态规则通过。
- [x] M2 Debug 编译链接通过，包含 Editor、AiluBlenderLiveLink 与相关 smoke 可执行文件（仅编译，不运行）。
- [ ] M3 原生行为验证、smoke 和 The Shed 计时由用户自行完成。

## Decision Log

- 不将实体 detach 当作禁止渲染；渲染提取遍历 ECS Register。
- 不直接使用 AssetEditor::Create 代替保存：DescribeCandidate 仍调用 handler Save，Mesh 会构造/序列化完整 sidecar。
- 资产内存注册保持现有 GUID/AssetRef/Environment 解析合同，避免新增另一套资源 owner。
- 用户选择 Save Assets 按钮和自动化命令，Sync 后不自动调用它。
- 用户明确仅要求 Debug 编译链接，运行验证自行完成。

## Surprises & Discoveries

- `Doc/exec-plans/TEMPLATE.md` 当前不存在；按仓库要求手工建立拆分结构，不修改其他历史文档。
- `BeginEntityMutation(false)` 不回滚实际 ECS，不能用于跨帧 staging 或伪装异常回滚。
- Texture 延迟保存必须保留原路径/导入设置与预期 hash；AssetEditor 现拥有 provenance，显式 Save(Guid)/SaveAll 可恢复这些信息。

- 首轮 Debug 构建暴露既有薄头直接依赖缺失，已补前声明并修正使用方依赖，保持公共头边界。

## Validation

M1 源码审查通过；80 条静态头依赖规则通过。Debug 编译链接最终通过：
`cmake --build --preset build-debug --target ALL_BUILD AssetDeferredCreationSmoke BlenderLinkControlSmoke BlenderLiveLinkReuseSmoke --parallel 2`。
日志：`F:/AiluEngine/TestArtifacts/BS15/build-debug-04.log`，exit 0。
前几轮失败涉及 Engine/Editor 薄头的遗漏前声明/直接 include，以及插件新增依赖 lambda 的 const Object* 参数；均已定点修正，不恢复重型头传播。
运行 smoke、原生 Editor/Blender、The Shed 计时和图像验收未执行，遵循用户“确保编译通过，运行验证不做”。没有修改后性能数据。

## Blockers

无 Agent 构建 blocker。实际运行行为、视觉、性能和保存后重开仍待用户验收。

## Next Step

用户按 `m3-user-validation.md` 自行运行验收；Agent 不自动启动任何运行验证。

## Outcomes

实现、Debug 编译链接和静态头边界检查完成。性能工程笔记：`Doc/performance/2026/2026-12-15-blender-link-staged-sync-deferred-save.md`。
运行与修改后性能结论保留未验证，执行计划以本次实现交付范围归档。
