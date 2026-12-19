# M5 Blender 只读 MCP 验收报告

日期：2026-12-17

## 1. 实现摘要

- 复用现有 MCP Server（`server.py`），通过显式环境开关 `MCP_ENABLE_BLENDER=1` 启用 Blender 只读工具；默认关闭，保持 M2/M3 四个测试工具与既有测试不变（`test_m3.ps1` 回归 PASS）
- 在同一 MCP Endpoint 增加 5 个只读工具，均声明输入/输出 Schema 与 `readOnlyHint=true`、`destructiveHint=false`、`openWorldHint=false`：
  - `blender_scene_info`
  - `blender_list_objects`（type/collection/name 过滤，offset/limit 1–100 分页）
  - `blender_inspect_object`（精确对象名）
  - `blender_list_materials`（名称过滤，offset/limit 1–100 分页）
  - `blender_list_collections`（offset/limit 1–200 分页）
- 隔离数据源：
  - `blender_worker.py` 运行在独立 `blender --background --factory-startup --disable-autoexec <blend> --python blender_worker.py` 子进程
  - 仅接受固定只读命令白名单（scene_info/list_objects/inspect_object/list_materials/list_collections），无 `exec/eval`、无脚本执行、无 `bpy.ops` 变更、无保存/写文件
  - 父进程 stdin EOF 时 worker 自动退出；`stop.ps1` 额外按项目脚本路径清理 `--background` worker，不误杀用户 Blender
  - 不接触用户正在运行的 Blender GUI 进程；不返回本地路径/主机名/用户名
- `start.ps1` 新增 `-EnableBlender -BlenderFile <path> [-BlenderExe <path>]`，通过子进程环境传参并在结束后恢复；`test_m5.ps1` 一键本地测试；`dot_m5_blender_test.py` Dot 侧验证脚本
- README 更新 M5 使用与安全说明

## 2. 本地验证结果

报告：`reports/m5-blender-local.json`（`status=PASS`），命令：`.\test_m5.ps1`

- 工具列表：9 个工具（原四工具 + 5 个 Blender 只读工具）；五个 Blender 工具的输入/输出 Schema、`readOnlyHint=true`、`destructiveHint=false` 均通过
- 临时 fixture `.blend`（含父子关系、Props 集合、材质、Bevel 修改器、相机、灯光）：
  - `blender_scene_info`：Blender 5.0.1 / scene M5FixtureScene，5 对象（MESH 2/CAMERA 1/LIGHT 1/EMPTY 1），2 材质，1 集合，活动相机 TestCamera，世界 TestWorld；未泄漏文件路径
  - `blender_list_objects`：分页、MESH 过滤、Props 集合过滤、name_contains 过滤、limit>100 Schema 校验失败、未知集合 `ToolError`（"Collection not found"）
  - `blender_inspect_object`：TestCube 父 RootEmpty/子 ChildSphere/Props/MatRed/Bevel/8 顶点/6 面/尺寸 2×2×2；相机焦距/灯光类型正确；未知对象返回明确 `Object not found` 错误
  - `blender_list_materials` / `blender_list_collections`：过滤、分页与计数正确
  - fixture SHA-256 与 mtime 前后一致
- 真实场景只读烟测：`Woodland_Cottage_Astra.blend`（SHA-256 前后 `31b5bd051ad6aef6a84a0fdcd97d7c7ed681e6025147bbad2c0762e32e1ce524` 不变）：2356 对象（2350 MESH/2 CAMERA/4 LIGHT）、111 材质、6 集合；只读查询成功且未泄漏路径
- Worker 生命周期：首次 Blender 工具调用时启动 1 个 worker；`stop.ps1` 后 worker 数 0；用户运行中的 Blender 进程保持原样未触碰
- 本地 Dot 脚本烟测报告：`reports/m5-dot-script-local-dryrun.json` PASS

## 3. Dot 云端验证结果

报告：`reports/m5-blender-dot.json`（`status=PASS`，Linux Python 3.12.16，MCP SDK 2.3.0，协议 2025-11-25，总耗时 12852.392 ms）

- initialize + tools/list：9 工具，5 个 Blender 只读工具及 Schema/annotation 校验通过
- `blender_scene_info`（416.2 ms）：Blender 5.0.1 / Python 3.11.13，scene `Scene`，2356 对象（2350 MESH/2 CAMERA/4 LIGHT），111 材质，6 集合，活动相机、世界正确，无本地路径
- `blender_list_objects`（944.6 ms）：total 2356，前 5 对象正确；MESH 过滤 total 2350（929.1 ms），前 3 名称正确
- `blender_inspect_object`（377.0 ms）：`Bicycle | frame tube` 为 MESH，材质 `Bicycle| weathered olive enamel`
- `blender_list_materials`（349.6 ms）：total 111，前 5 名称正确
- `blender_list_collections`（631.5 ms）：total 6，6 个集合名正确
- 未知对象错误（341.6 ms）：`isError=true`，消息 `Error executing tool blender_inspect_object: Object not found: NoSuchObject_M5`
- `no_credential_leak=true`；输出未包含本地路径或 Token
- 收尾再次校验 `Woodland_Cottage_Astra.blend` SHA-256 仍为 `31b5bd...`，未变化；用户 Blender 进程仍存在且未被触碰

## 4. 安全与收尾

- 全程只读：无写工具、无任意 Python/文件系统/shell、未修改 `.blend`、未触碰用户 Blender GUI
- 临时 Quick Tunnel 已关闭，`runtime\state.json` 与 `runtime\auth_token.txt` 已删除，8765 端口关闭，无遗留 MCP Server/worker/隧道/watchdog 进程
- 当前 Token 未出现在日志、报告、源码中
- 已知边界：工具读取的是服务启动时配置的 `.blend` 快照（不读取运行中 Blender 的未保存修改）；Blender 4.x/5.x 数据模型差异未做广泛兼容性验证；仅暴露选定的只读属性，不含动画曲线/节点图全量数据等
