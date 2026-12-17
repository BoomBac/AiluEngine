# Game Creation SDK（M1 / M2 / M3）

Python 3.10+，仅标准库。连接**已经打开的任务私有 Editor**；不创建/替换用户 Editor、不在引擎内执行 Python。
先由可信 host 按需配置 `--automation-grant`。SDK 默认只读，`allow_write=True` 只是本地同意，不会授予 host 权限。

[Lua 文件迭代（M2）](lua-iteration.md) 提供更新/校验/状态、生命周期与恢复规则；不执行 C++ 热编译。

[语义素材与场景布局（M3）](semantic-assets.md) 使用派生目录、实际原生预览和指定地面的普通事务放置。

[Gameplay Kit（M4）](gameplay-kit.md) 通过现有 ScriptAsset 接口安装可组合玩法模块。

[Automated Playtest（M6）](playtest.md) 用版本化 JSON scenario、固定步进输入/UI 交互、原生断言与截图生成可读回归报告。

在 PowerShell 中将 `Tools/GameCreation` 加到 `PYTHONPATH`，或直接在该目录运行 `python -B -m ailu`。无需 pip。
显式提供工程目录和既有 MCP sidecar 的 argv，不查找邻近工程或自动安装工具。

```python
from ailu import connect

project = "F:/MyTask/project"
runner = ["dotnet", "F:/MyTask/mcp/AiluMcpServer.dll"]
with connect(project=project, runner=runner, allow_write=True,
             trace_path="F:/MyTask/calls.jsonl") as game:
    scene = game.Scene()
    plan = scene.Plan()
    table = plan.Spawn("Table", mesh="engine://Meshs/src_res/cube.alasset",
                       position=(0, 0.9, 0), scale=(2, 0.15, 1))
    plan.Spawn("Chair", mesh="engine://Meshs/src_res/cube.alasset",
               position=(1.5, 0.5, 0), scale=(0.6, 0.15, 0.6))
    sun = plan.CreateEntity("Sun")
    plan.AddComponent(sun, "Ailu.ECS.LightComponent")
    plan.SetProperty(sun, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.38268343, 0, 0, 0.92387953])
    plan.SetProperty(sun, "Ailu.ECS.LightComponent", "_type", "kDirectional")
    plan.SetProperty(sun, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
    plan.SetProperty(sun, "Ailu.ECS.LightComponent", "_light._intensity", 50000)
    print(plan.Preview())
    receipt = plan.Apply()
    table_guid = receipt["entity_guids"][table[1:]]
    update = scene.Plan()
    update.SetProperty(table_guid, "Ailu.ECS.TransformComponent",
                       "_local_transform._position", [0, 1.1, 0])
    update.Apply()
    scene.Save()
    game.Capture(view="scene", output="F:/MyTask/start.png")
```

[examples/garden.py](examples/garden.py) 演示桌椅、路径灯、树、相机和灯的 64+ 实例。所有 Mesh 必须已经注册，缺失/类型不符会拒绝。
`position` 为现有 ECS 米制 local XYZ，`rotation` 为单位 xyzw 四元数，`scale` 为正值。层级使用现有 reparent 命令的语义，不猜测坐标轴。

| 需求 | API |
| --- | --- |
| 按域看工具及参数 | `game.Capabilities(domain="scene")` |
| 精确资源 URI 和类型 | `game.ResolveAsset(uri, "Ailu.Render.Mesh")` |
| 只读组件属性 schema | `game.Schema("Ailu.ECS.LightComponent")` |
| 查询 / 检查已有实体 | `scene.Query(...)` / `scene.Inspect(entity_guid)` |
| 创建 / 属性 / 层级 | `plan.CreateEntity`, `AddComponent`, `SetProperty`, `SetParent` |
| 显式 Prefab 成员身份 | `plan.InstantiatePrefab(uri, requested_guids, expected_prefab_revision)` |
| 创建脚本资产 | `game.ScriptCreate("project://Scripts/Probe.alasset", source)` |
| 现有 Recipe | `game.RecipePreview(recipe)` / `game.RecipeApply(recipe, scene_guid=..., expected_scene_revision=...)` |
| 原始 Automation | `game.Call(method, arguments)`，仍执行本地权限和 host 校验 |
| 刷新资源/schema 缓存 | `game.Refresh()`；外部修改后显式调用，会话写操作后自动清空 |

资产/反射接口没有统一可靠 revision 时不声称自动追踪外部变化。原始接口的 `revision/hash/warnings` 和错误 details 保留。
同一连接仅 initialize/tools/list 一次；同 URI/type 与 schema 查询可复用缓存。`Plan` 一次 preview、一次 apply，不逐对象 RPC；实际调用数写入 JSONL trace。

```powershell
$env:PYTHONPATH = (Resolve-Path Tools/GameCreation).Path
$runner = '["dotnet","F:/MyTask/mcp/AiluMcpServer.dll"]'
python -B -m ailu --project F:/MyTask/project --runner $runner inspect
python -B -m ailu --project F:/MyTask/project --runner $runner apply recipe.json --preview
python -B -m ailu --project F:/MyTask/project --runner $runner --allow-write apply recipe.json --scene-guid <reviewed-guid> --expected-scene-revision <reviewed-revision>
python -B -m ailu --project F:/MyTask/project --runner $runner --allow-write capture --view scene --output F:/MyTask/frame.png
```

CLI stdout 为一个 JSON 结果；日志到 stderr。退出码 0 成功、1 MCP 原生失败、2 本地输入失败。
Recipe JSON 使用现有 `game.recipe.preview` schema，不是新格式。CLI apply 必须提供审查时的 Scene GUID/revision；不自动采用提交时的新 revision 覆盖手工修改。

物理光照需显式单位：先设置灯类型，再设 `_light._intensity_unit`，最后设 `_light._intensity`。日照方向光可用 `kLux` / 50000，点光源可用 `kLumen` / 800；曝光和方向仍需真实截图确认。2 candela 不能代表可见日照。M1 不提供 shader 参数编辑；替换材质使用已有注册 Material 的精确 URI 和 typed GUID。

错误和恢复规则：

- 未授权写：本地拒绝，host 仍独立检查；不会自我提升权限。
- 错误组件/属性/资源引用：保留原错误，owner 是最终校验者。事务 preview 证明的内容以返回结果为准，不代表所有运行时写操作都能成功。
- 场景 GUID/revision 变化：重读并审查差异后构建新 plan，不自动覆盖手工修改。
- 重复 local id、父链环、非有限数值、错误 typed URI：拒绝；既有实体层级最终由 owner 校验。
- 创建 plan 上限 256 实体；Recipe 保留 64 资产/256 实体限制，超限提示独立事务，不自动拆块、不声称跨块原子。
- 已提交 plan 不再重放。超时/断连/会话替换停止连接，结果可能未知：重新连接后先检查实际内容，再决定下一步。
- Undo/Redo、rollback 沿现有 command owner；资产创建可能不支持 Undo。`state_restored:false` / rollback failures 必须人工审查恢复，不能当作全局原子。
- Capture 有截止时间，走 request/status/read；输出独占创建，拒绝覆盖已有文件。PNG 传输成功与视觉验收分开记录。

测试入口：`python -B -m unittest discover -s Tools/GameCreation/tests -p "test_*.py" -v`。
真实验收需私有 Empty 工程、任务二进制和 Desktop 资源锁，见 tests 下 runner；结果以计划 progress 和实际报告为准。

Widget composition uses `game.UI()` / `game.ui()`: see [ui-authoring.md](ui-authoring.md) and `examples/ui_kit/author.py` for the typed AST,
stable node identity, revision-guarded local patches and ordinary Lua binding. `game.Visuals()` / `game.visuals()` supplies three finite,
scene-local recipes with preview, apply, no-change and restore receipts; see [visual-presets.md](visual-presets.md). The examples keep the
native WidgetAsset, Scene and AssetSystem as the authoritative editable content. They add no Engine/Player Python dependency.
