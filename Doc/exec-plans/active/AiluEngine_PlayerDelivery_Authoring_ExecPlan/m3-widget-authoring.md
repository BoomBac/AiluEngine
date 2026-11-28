# M3 · 建立可发现、可持久化的 Widget 创作与登记入口（P1）

**前置** M2 通过。**目标** 用户和 AI 能创建、保存、定位和复用项目 Widget，重开仍使用同一 GUID；全程无需编辑 Library/AssetDatabase.json。登记与是否被场景/脚本引用分开，创建 Widget 不自动加入 additionalAssets。

## 实施步骤

1. 追踪 AssetTypeRegistry、Asset Browser 的 CreateWidgetAsset → ResourceMgr::CreateAsset/SaveAllUnsavedAssets，再检查 AutomationContentService、已有 Widget 编辑器和 schema 帮助。先验证可用操作；GUI 与缺失自动化能力共用项目域创建保存通路，返回 URI、类型、稳定 GUID 和定位诊断。
2. 用 HUD、主菜单、暂停、升级、结算五个界面覆盖新建、保存、同目录重名、已有合法资产登记/导入。沿用 WidgetAsset 文档与控件树，冲突不能覆盖他人资产或悄悄生成第二个 GUID。样例不再把手工写库作为标准路径。
3. 保存/导入前校验可识别控件树和 child slot 契约，复用元数据/布局实现。以 Button 文本子节点使用错误 slot 为最小反例，返回项目路径、控件位置和实际/预期类型，避免延迟到 Play 断言。
4. 资产 owner 正常发布和持久化，失败重试后文件/目录/数据库一致。资源引用编辑与闭包在 M4 验收；本阶段只为其提供稳定已登记资产。涉及 Editor 控件遵循总览 UI 契约。

## Acceptance Criteria

- 空项目分别经可发现 Editor 与公开自动化入口新建/保存；五个 Widget 重开后按 URI/GUID 均可解析，文本修改不改身份；旧 Widget 可读取再次保存。
- 正常 Play 可实例化，重复请求及名称/GUID 冲突有确定结果，原引用有效，失败不留半注册项；仅创建不会产生 profile additionalAssets 副作用。
- 错误 slot 在创作侧得到定位诊断，Editor 保持可用，改正后同一工作流成功；操作记录与 diff 证明没有脚本直写资产库。
- 保存 GUI/自动化记录、重开前后 GUID 对照、正负例、定向 smoke 和 build-debug 结果。正常依赖使资产进入包由 M4 单独签收。

**交接** M4 使用这五个已登记资产，通过场景和脚本依赖表达资源使用关系。
