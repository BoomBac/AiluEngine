# M1 — Game Creation SDK / CLI

> 前置：M0 USER_SKIPPED，直接从这里开始。不要补做网页基准。当前仅 M1 可实施。

## Purpose / Scope / Non-goals

将 Agent 目前自行编写的 RPC、反射查找、GUID 解析、批量创建、保存、截图读取等胶水提炼成通用 Python 标准库 SDK。让创作文件表达内容而非 RPC 噪音，原始接口仍完整保留。
本期连接已打开的 task-owned Editor/Project；工程模板创建和 Agent Dock 留给 M7。资产语义搜索留 M3；Lua reload 留 M2。不做服务端 DSL、第二套事务或 Python 内嵌运行时。

## Baseline / Relevant Files

- `Tools/AiluMcpServer/{ToolCatalog,EditorConnection,McpServer,SessionLocator}.cs`
- `Test/NativeUIUsabilityAcceptance.py` 的真实 MCP stdio client；`Tools/SceneRecipes/warm_living_room/{rpc,common,setup,iterate}.mjs` 的现有操作。
- `Editor/{Inc,Src}/Automation/{AutomationContentService,AutomationSceneService,AutomationReadModel}.*`、AutomationRegistry / Command / Transaction 实际 owner。
- `Doc/architecture/content-authoring.md`；`Engine/Inc/Assets/AssetDocument.h`。
- 推荐新目录 `Tools/GameCreation/{ailu,examples,tests,README.md}`；先核对现有通用 client，可提取共享 transport，不复制整套 JSON-RPC 实现。

## Architecture Constraints / Target Outcome

### A. 最小可用 SDK

采用长连接 MCP stdio（沿用已有 sidecar），一个 task 一次 initialize / tools/list，后续 request 有 serial id、超时及关闭。显式 --project/runner 配置，核实 session descriptor 的项目/进程身份；断连或 session 替换时停止写入，重新读身份后才允许继续。stdout 只用于协议或结构化 CLI 结果，日志 stderr。权限沿可信 host 的既有配置，默认只读；明确授权后写，不让 SDK 自动提升。

Python 接口（建议名，不是现有 API）：
```python
from ailu import connect

with connect(project="D:/Games/BalloonPark") as game:
    print(game.capabilities(domain="scene"))
    scene = game.scene()
    plan = scene.plan()
    table = plan.spawn("Table", mesh="project://Art/Table.alasset", position=(0, 0, 0))
    plan.spawn("Chair", mesh="project://Art/Chair.alasset", position=(1.5, 0, 0), parent=None)
    print(plan.preview())  # read-only diff
    receipt = plan.apply()
    scene.save()
    game.capture(view="scene", output="artifacts/start.png")
```

实际 methods：优先既有 asset.query、scene.query_entities、scene.inspect_entity、reflection.get_type_schema、editor.apply_transaction、game.recipe.preview/apply、scene.save、capture request/status/read。
支持 asset.resolve(uri, expected_type)、plan.create_entity / spawn / add_component / set_property / set_parent / instantiate_prefab（若 existing owner 支持），script.create（复用 asset.create），query/inspect、capture、save；底层 call(method,args) 作为显式逃生口。避免通用动态 Python 反射魔法。
CLI 示例 `python -m ailu --project <path> inspect`、`... apply <recipe.json> --preview`、`... capture --view scene --output <path>`。Python authoring 源文件由 Agent 正常本地执行，CLI 不在 Editor 内执行任意 Python。
返回结构：ok/status、request id、scene/asset identity、revision/hash、warnings、耗时（可选）、失败 operation index/local id/property path。保留原错误码与 details，不吞异常。

### B. 内容描述与批处理

1. plan 是客户端内存有序操作列表，不是新增场景格式。局部 ID 只存在于一个 plan，用 existing recipe refs 或显式映射解析为真实 GUID。资产 URI 精确命中且校验 kind，歧义报错，不取首条。重复使用的资产/反射 schema 在会话内缓存，遇 schema/registry revision 变化刷新（若现有 API 无 revision，明确刷新边界）。
2. 预检：输入类型、有限数值、唯一 local id、父链无环、typed ref、路径 contained、目标 edit revision；引擎 owner 仍作最终校验。坐标系、旋转/单位与现有 ECS 一致，SDK 只提供明确转换辅助函数，禁止暗猜轴。
3. 创建资产 + 实体按现有 GameRecipe preview/apply 的真实能力实现；修改场景按 existing transaction。对已存在内容必须使用明确目标 GUID 和 expected revision；重放同一创建请求若不具现有幂等语义，则返回冲突并说明，不自动覆盖或重复创建。
4. 64 assets / 256 entities 为当前上限：M1 先保留。超限明确给 chunk 建议；跨 chunk 只在用户明确接受独立事务时启用，按依赖拓扑、每块预检、返回 committed list + failed item、可追溯 undo。不得宣称多块全局原子。若真实场景无法安全拆分，才在 owner 增加有预算的 batch；输入 bytes、operation count、主线程处理时间均有硬边界。
5. Undo 意义忠实于原接口：scene transaction 是一个历史项；资产创建可能无 Undo，失败 rollback 以 owner 报告为准。若 rollback 失败，返回显式部分提交及修复指引，停止后续写。
6. 捕获复用 request → bounded status poll → read；真正 PNG 或可读图像，而非不可访问路径。保存和 capture 等待验证在合法帧/资源安全点；不增加 busy-wait。
7. 对 Agent 文档保持精简：30 行起步脚本、常用能力索引/参数单位、失败例子；不要要求读取全部 reflected Component 类型。保留完整 schema 按需查询。

### C. 最小真实场景验证

在临时 Empty 工程、合法基础 Mesh/Prefab/Material 资源中创建原创桌椅、路径灯和树状几何场景（若无资源，使用既有基础网格），包含父子实体、同 mesh 多实例、相机、至少一个灯和若干属性。第二次修改明确找到已有对象并移动/替换其材质，保留手工改动和 GUID。示范批量 64+ 对象，目标调用往返显著减少；记录真实方法调用而不是仅记录 SDK 函数数。另以超过既有上限输入验证安全拒绝/显式 chunks，不要求为此提高上限。比较同等工作用原 RPC 和 SDK 的源码长度、RPC 次数与耗时（非跨引擎基准），无法测则说明。

## Validation / Acceptance Criteria

- [x] SDK/CLI 可安装/直接运行，依赖仅标准库和已有工具；项目身份、信任权限、timeout/reconnect 错误受控，未授权写拒绝。
- [x] 冷 Agent 只读短 README、示例、必要 schema 即生成和调整上述真实场景，无手工唯一 GUID 查找、无 Engine C++ 修改用于内容。
- [x] preview 不写；apply 后保存、真实截图、重开新 Editor 进程内容/GUID/引用正确；Undo/Redo 仅验证已有 owner 支持的范围。
- [x] 错误（非法组件/prop、错误 typed ref、坏父链、跨项目、旧 revision、超限）明确拒绝或有精确部分提交说明，原内容不被静默覆盖；截断/超时不递交未知重复请求。
- [x] 64+ 对象批量用例有实际 RPC trace 与简洁生成脚本；未批量化处有原因。真实运行 capture/rollback 有证据；相关既有 Automation/Recipe 测试通过。
- [x] 文档、测试和源码边界审查；progress 记录 PASS、命令、环境、证据与局限。

## Known Follow-ups / Outcomes / Resume Protocol

M2 脚本迭代复用连接与 capture；M3 高层语义查询/放置另做，不在 M1 预写 stub。若已有高层客户端实现同能力直接抽取和验收。未通过本阶段只继续修复 M1。具体进展追加 progress，初始 NOT_RUN。


## M1 验收结果（2026-12-16）

PASS。分层命令、所有历史失败、最终 main/Prefab run、视觉局限和性能证据见 progress.md 的 M1 final outcome。
仅 M1 几何与创作链路签收；没有声称成品美术、shader 参数编辑或 Cook/Player 验收通过。
