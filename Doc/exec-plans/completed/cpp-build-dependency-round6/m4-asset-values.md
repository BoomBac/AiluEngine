### M4 — 资产值合同收窄

**问题：** AssetDocumentHeader.h 为 Vector<AssetDependency> 引入 AssetCommon.h（232 个解析 TU），资产编辑会话消费者为少量值字段引入 AssetEditor.h（88 TU）；后者又包含 Database、Registry、ImportSettings。

**实现步骤**

1. 创建窄头 `Engine/Inc/Assets/AssetDependency.h`，迁移 EAssetDependencyType、AssetDependency 和文档格式 version 常量（若实际工程已有合适等价窄头则复用，不创建重复定义）。只包含 Guid、必要基础类型、反射宏/自身生成头等实际依赖。FArchive 可前置声明。保持 AssetDependency 的构造、APROPERTY、AENUM、生成宏、导出属性与字段布局，原 Deserialize 实现可继续保留在 AssetDocument.cpp。
2. 让 AssetCommon.h 包含新合同，其他原合同暂留原处，包括依赖 Origin 和各种 Load/Save 上下文；AssetDocumentHeader.h 改包含窄头。逐项搜索 EAssetDependencyType、AssetDependency、kSerializedAssetDocumentVersion 所有调用，选择真正需要的头，保留兼容入口。
3. 在完整仓库确认 AiluHeadTool 对新反射头的扫描、generated include basename 和输出路径，确认旧 AssetCommon 生成文件不再生成重复 owner。保持 fully-qualified 名称、枚举次序/数值、反射字段与序列化名称、legacy 依赖名映射不变。静态核对实际生成规则；若必须运行 codegen 才可更新生成物，标记待生成与阻塞的编译验证，禁止手改或伪造 .gen 文件；若发现新头未被扫描，先修复真实输入规则。
4. 新建窄头 `Engine/Inc/Assets/AssetEditSession.h`（或已有等价合同），迁移 AssetEditSession / AssetEditPublication；视实际独立消费审计，只迁移与之紧密相关的值合同。AssetEditSession 按值持有 AssetResidencyPin、Vector<SubAssetLoadResult>，必须包含完整定义；若 AssetCommon 成为唯一剩余重大依赖，可将 SubAssetLoadResult 放入轻量资产加载结果值头并由 AssetCommon 兼容引入，但不得为此拆分 IAssetHandler 体系。保持 Ref<Object> 引用计数及所有成员顺序，不能改变 pin 生命周期。
5. AssetEditor.h 兼容包含新 session 头。只消费 session 的 Editor 实现改用窄头；真正调用 AssetEditor::PublishEdit/BeginEdit 等 API 的仍包含 AssetEditor.h。私有 PreparedSave、ImportSettingValue、maps 的按值完整类型需求保留；若仅作为 CPP 局部实现且未出现在成员或内联路径，可小范围外移私有定义，禁止全面 PImpl。
6. 审计所有直接消费者、生成头、CMake source/codegen 发现规则。关注移走反射声明导致生成 ID 的潜在变化；标准是外部可观察反射身份/持久化名称保留，而不是生成符号拼写必须与旧文件路径相同。若生成器将文件路径绑定到持久化标识而无法保留，停止该子项并记录 blocker，不替资产格式迁移。

**静态 Acceptance Criteria**

- [x] AssetDocumentHeader.h 不再 include AssetCommon.h，只引用合法窄值合同；旧 AssetCommon 使用者继续可访问同一类型。
- [x] AssetEditSession 的轻消费者不再为 session 本身 include 完整 AssetEditor；类型与 pin/revision/slot/publish 行为保持。
- [x] ASTRUCT/AENUM、反射属性和序列化标识逐项核对；无双份定义、旧 owner 残留的已知风险，明确 codegen 后续步骤。
- [x] 完整类型及公开 API 约束满足；无需引入新的业务抽象、分配/虚调用。
- [x] git diff --check 通过；生成器或完整构建验证未执行的部分显式列为待验收，不声称生成/编译通过。


## 实施与静态验收 — 2026-12-15

状态：Static passed；实际codegen/编译/运行 Pending。新增 AssetDependency.h、AssetLoadResultTypes.h、AssetEditSession.h。依赖enum/struct、SubAssetLoadResult、session/publication五段声明搬迁时逐字比对通过，version常量不变。各非生成源码owner唯一；字段顺序、反射/APROPERTY、pin和Ref控制块均不变。Deserialize仍在AssetDocument.cpp未改，旧依赖名称映射保持。

AssetCommon兼容包含Dependency/LoadResultTypes；AssetEditor兼容包含session。DocumentHeader改依赖Dependency；Editor/Inc/Editors/AssetEditor.h、AutomationCommand.h、GraphDocument.h改窄session。Editor基类保留实际需要的CatalogTypes/Handle及ImportSettings variant完整值。真实Authoring API调用CPP直接包含完整AssetEditor，不引入PImpl或虚调用层。已更新asset-system架构文档。

### 生成链静态证据

- AiluHeadTool/main.cpp:242扫描aht.ini中的Engine/Inc，261–280用路径缓存+内容hash加入变更AssetCommon和新Dependency；298–304更新namespace表再Parser。
- AiluHeadTool.cpp:1893每Parser清tracker，1899–1901 stem用于cur_file_id/生成宏；984–999的类型全名来自namespace+name，1055–1057字段名/offsetof来自原成员，1112–1125枚举全名/值来自原声明。
- Parser:2195、2332–2333覆盖同stem的gen输出，2343–2350仅遍历当前头的classes/structs/enums。新AssetCommon仅保留EAssetDomain，因此正常重生成后旧依赖owner退休，新Dependency拥有原全名。
- CMakeLists.txt:66扫描generated include，84登记missing，96–98生成build-dir bootstrap CPP，130–134 missing触发-force，145–147建立codegen输入依赖；Engine/CMakeLists已有generated source收录/去重和codegen前置依赖。无需改生成器/构建规则。

当前 AssetDependency.gen.* 尚未生成，旧 AssetCommon.gen.* 尚有旧owner；这些既有生成文件未手改。必须通过正常 CMake regeneration + ailu_reflection_codegen 同步替换，随后确认新输出收录、旧符号消失。此处只证明源码规则，不声称产物已经正确或当前checkout可编译。scoped diff --check及3新头空白/160列检查通过。

## 追加授权后的构建验收 — 2026-12-15

用户追加授权编译，执行 cmake --build --preset build-debug，exit 0。正常codegen及Engine/Editor编译链接通过，本项涉及的主目标源码/生成源已收录。
未执行EXCLUDE_FROM_ALL独立目标或运行测试；行为与性能验收仍Pending。日志与警告摘要见progress.md的“后续构建验收”。此节更新前述静态阶段的编译/生成Pending状态。
