# Game Creation M1：复用连接、缓存与批量事务

日期：2026-12-16。证据等级：当前机制已实现，已完成同机真实 RPC 对比、Debug、原生 Automation 与场景保存重开验证；单次耗时不能外推为稳定加速比。

## 问题与背景

原有创作脚本直接组合 MCP/Automation 调用：每个实例都要创建实体、添加组件、赋值和绑定资源。即使使用持久连接，逐条 RPC 仍让固定的
协议解析、pipe 往返与主线程队列调度成本随属性数量增长。重复查询同 URI/type 和同一反射 schema 也不增加有用信息。
本任务优化创作工具效率，不修改 Renderer、Scene 存储或 Engine 依赖，不补做 M0 网页 A/B。

## 根因与分析

`Test/NativeUIUsabilityAcceptance.py` 已有长连接 MCP client，`Tools/AiluMcpServer` 已将 tools/list 映射至正式 Automation schema。
因此连接/协议能力无需新建；缺少的是可共享 client 和将有序创作操作提交给既有事务 owner 的薄层。
场景 mutation 受 GUID、revision、线程、Undo 和持久化约束，减少 RPC 不能直接改资产 JSON 或跳过这些约束。

## 实现机制

1. 将既有测试 client 的 stdio 请求路径抽取到 `Tools/GameCreation/ailu/transport.py`，旧测试使用 adapter，SDK 与 CLI 共用。
   一个连接只 initialize / tools/list 一次。请求串行 ID、消息预算、timeout、session 身份检查和关闭维持一致。
2. `Game.ResolveAsset` 按精确 URI/type 缓存已校验资产；`Game.Schema` 按类型缓存公开 schema。客户端写操作后清空，外部变化后显式 Refresh。
   没有可靠 registry/schema revision 时不假装实时追踪：这会增加调用者的刷新责任。
3. `Plan` 在客户端内存累计操作，preview / apply 编译成既有事务；Recipe 复用原实现并保留 64 assets / 256 entities 上限。
   父链和临时 ID 不是新的场景格式，真实 GUID 仍由现有 command/serializer 维护。
4. Editor 对事务、Recipe、save 增加可选 expected_scene_guid，并在实际主线程 owner 同 revision 校验。
   这是防止客户端预检和提交之间发生同 revision 场景切换的正确性约束，不把客户端缓存当权威。

## 性能原理与工程取舍

若 N 个对象各需要 P 条原始操作，逐条调用的 mutation RPC 数约为 N×P；批量事务为一次 apply，外加显式 preview、身份读取和按 distinct URI 的查询。
操作本身仍在 owner 内执行，复杂度没有从 O(NP) 变为 O(1)。主要预期收益是减少协议往返/调度和重复查询，不代表 Scene mutation 或 GPU 时间同比下降。

较大事务会增加单次主线程处理时间、payload、Undo 快照和 rollback 成本。因此保留实体/资产上限及操作/消息预算，不自动分块，不能声称多个事务全局原子。
超时后结果可能未知；禁止自动重放。owner 报告部分恢复失败时停止后续写入，让恢复步骤保留精确失败 operation/details。
资产创建的 Undo 与场景事务不同，SDK 不扩充其保证。PNG 捕获、图像分析和实际视觉验收分别记录。

## 效果、验证与局限

- 静态分析：同 Mesh 的多个实例可共用一次精确 URI/type 查询；一组操作可以通过一条事务 apply 提交。
- 初始模拟协议 / SDK / CLI 各 5 项通过；完整 C++ 构建负载中合跑曾在模拟 sidecar initialize 的 2 秒启动预算触发两项 ERROR，
  尚未执行到对应 slow/truncated 故障注入。该次运行是失败，不作为通过证据；后续复测保留相同故障 oracle。
- 最终真实结果见下表；早期失败记录保留，不用模拟测试替代真实 owner / 持久化 / PNG 证据。
- 这些比较仅面向同机器同任务的创作工具调用；没有网页对比、普通 Editor 帧率或 GPU 性能结论。

## 可迁移经验

先确认能承载批量工作的现有 owner，再消除边界外的重复协议工作。将缓存的失效边界写成明确 API 契约；没有版本令牌时显式刷新好于隐含长期缓存。
压缩往返不能压缩错误语义：身份冲突、未知提交结果和部分回滚必须仍对调用者可见。

## 源码索引

- `Tools/GameCreation/ailu/transport.py`：McpTransport / Request / Call / session identity / trace。
- `Tools/GameCreation/ailu/sdk.py`：Game / Scene / Plan / typed URI / cache / capture。
- `Tools/GameCreation/ailu/__main__.py`：结构化 CLI 和显式目标 revision。
- `Editor/Src/Automation/AutomationTransaction.cpp`：事务与 Scene guard。
- `Editor/Src/Automation/AutomationContentService.cpp`：原 GameRecipe owner。
- `Test/NativeUIUsabilityAcceptance.py`：共享 transport adapter。

### 实施中确认的正确性成本

批量父子创建的真实 Undo 发现 sibling 恢复与 deferred deletion 冲突：创建命令 Undo 已排队删除后创建的节点，但它们在合法 Scene safe point 前仍留在物理 sibling 链中。
不能为提高批量效率提前销毁这些节点/资源。`Scene::RestoreHierarchy` 改为校验存活邻接关系、跳过仅 pending-delete 的中间节点，然后按物理链插回；原存活 anchor 变化仍拒绝。
扫描有 entity count 边界，新增成本随待删除链长度增长；在当前 256 实体上限内保留此可解释的恢复开销，不声称 Undo 为常数时间。
真实 110 对象 apply 成功后 Undo 失败的旧证据保留在 `acceptance-final-01`，最终修复的通过状态须由新 run 证明。
静态 Mesh 属性补齐也需要 owning 副本/资源 Ref 快照和加载后身份重检；这是避免同步 publish 回调使 ECS 指针失效的必要成本，不能通过减少检查来优化。

## 最终真实结果与测量口径

最终主场景证据：`F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1/acceptance-final-07/`，原始 `comparison-raw.jsonl` / `comparison-sdk.jsonl`、
`create.trace.jsonl` / `reopen.trace.jsonl`、binary/source hashes、三个独立 Editor session 和分层评价均保留。

| 指标 | 原 RPC | SDK | 口径 |
| --- | ---: | ---: | --- |
| 等量对象 | 64 | 64 | 裸实体创建、设置相同 position、清理回原状态 |
| `tools/call` | 258 | 7 | 实际 trace，不是 Python 函数调用数 |
| 单次总耗时 | 6.5167 s | 0.4511 s | 同机，包含连接/发现/清理，固定 raw → SDK 顺序 |
| 作者 helper 源码行数 | 9 | 7 | `inspect.getsourcelines`，不含共用 SDK/transport 实现 |

原始路径有 64 create + 64 property + 128 单项 Undo，另 2 次 state；SDK 将 128 个子操作放入一条事务，并用一次 transaction Undo 清理，另有身份读取。
两种方式执行的子操作仍存在，SDK 将它们的队列/协议边界合并，也改变了用户所见的历史粒度。不能把耗时差全归于 Python 或引擎算法改进。
`tools/call` 口径不含 initialize/tools/list/initialized notification；两个路径各有一次相同 MCP 初始化/发现，耗时包含它们。
没有控制 cold/warm 顺序、重复采样、负载统计或置信区间，不将该比值宣传成稳定性能提升；没有完整 110 对象逐条 raw 对比。

主创作场景的 110 对象使用一次批量 apply，包含父子、多 Mesh 实例、相机和光。真实 preview 无 mutation，Undo/Redo、按明确 GUID 修改、无关对象保留、
错误组件/属性/typed ref/场景身份与 revision 拒绝、完整回滚、脚本与 Recipe replay/conflict、保存新进程重开后的 GUID/Material/Mesh/Script 引用和 transform 均验证。
23 项标准库测试通过；当前链接版本 Automation 31/31 与 MeshPlacement smoke 72/72 通过。Debug 完整构建与后续必要增量构建通过。

PNG transport 完成并实际查看 960×540 图像，几何可辨；luma 均值 53.02/255、P95 180.53 是输出空间采样，不能代替视觉验收。
默认棋盘材质、部分顶面过曝、无地面/地影是可见局限，只签收 M1 几何可见性，不声称成品美术或红色材质视觉品质合格。
shader 参数编辑当前没有公开 adapter，fixture 复用正常已注册 Material 做 GUID 替换；资产绑定/持久化是数值验证，与颜色编辑能力分开。

### 加载句柄与默认材料的取舍

64 对象较长前置流程曾使首次 `_mesh_guid` 赋值失败（`acceptance-final-05`，state_restored=true）。源码核实两个不可靠前提：
加载前 GetHandle 可能尚无 registry slot，LoadSnapshot 的发布才创建它；Editor 默认材料只存 weak reference，可在未被场景持有时失效。
现在加载后重新取得 current handle，仍严格比较 published pointer/type/Ready/bounds；默认 weak 失效时通过同一 AssetSystem URI 取得已有 M_Default，
不添加新全局强引用。两项修复同时复验，未隔离 A/B，因此不认定哪一个是该次失败的唯一原因。

显式材料先绑定，再赋 mesh，避免创建无用默认材料槽和依赖；显式空数组仍在 mesh 绑定后清槽，忠实保留 owner 语义。
这项效率收益仅有操作路径分析，没有单独性能采样。新默认加载可能触发同步发布回调，所以必须保留副本 staging 与 Scene/entity/revision 重检。

补充源码入口：`AutomationReadModel.cpp` 的 StaticMesh descriptor、`AutomationCommand.cpp` 的资源引用快照与回调后提交、
`Engine/Src/Scene/Scene.cpp::RestoreHierarchy` 的逻辑邻接恢复。迁移到其他批量工具时，应同时检查预算、默认资源寿命与失败恢复，而不是仅减少 RPC。

Prefab helper 也已通过独立原生 `prefab-01`：正常资产创建、published revision、过期拒绝、实例化、Undo/Redo 与保存新进程重开保持父子 GUID，未修改权威 JSON。
