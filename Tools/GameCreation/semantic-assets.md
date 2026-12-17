# 语义素材与场景布局（M3）

继续使用短 README 的连接方式。资产由 AssetSystem 管理；SDK 只保存项目内可重建目录和独立人工标签，不写 AssetDatabase。

```python
assets = game.Assets()
assets.Refresh()  # 明确刷新当前GUID/URI/type/revision/源及依赖proof
candidates = assets.Search("低多边形户外树木", type="mesh", tags=["tree", "outdoor"],
                           style="lowpoly", size_min=3, size_max=10, limit=4)
```

尺寸过滤是本地米制 AABB 的**最长边**，不是由名称猜测的树高；需要单独高度时查看 `bounds.max[1]-bounds.min[1]`。
未知 bounds 不满足尺寸过滤。`Measure(uri)` 显式复用原有 CPU mesh 准备路径测量选定资产，不创建 GPU 资源；普通查询不全量触发导入。
建议先按名称/类型/标签筛选候选，再测少量资源并使用尺寸过滤。`metadata_status`、`bounds_basis`、`stale` 和未知字段必须保留。
完整URI查询只做精确匹配；候选有匹配理由并按score/URI/GUID稳定排序。人工标签与许可来源见 [CATALOG.md](CATALOG.md)。

## 导入本地包

无需手工生成 `.alasset` 或GUID。保留原包License与模型的纹理/缓冲依赖，在私有工程 `Assets/Source` 安放已审查源文件，再调用：

```python
result = game.ImportMesh("project://Source/Nature/tree.gltf", "project://Art/TreeImport01")
meshes = [item for item in result["outputs"] if item["type"] == "Ailu.Render.Mesh"]
```

导入走现有 AssetEditor，目标必须是既有父目录下的**全新目录**。可能输出Mesh、Material和Texture，以返回的真实路径/GUID为准，不猜模型内部名称。
当前薄入口明确支持无扩展glTF2 `.gltf`、项目内相对外部依赖或有界data buffer；GLB/FBX不在此入口支持范围，不能只改扩展名冒充转换。
限制源16MiB、最多64外依赖/总128MiB及accessor预算；不能下载或读取项目外的隐藏依赖。需要适配其他格式时使用对应现有导入能力并单独验收。
失败可能保留部分新目录内容，结构化恢复失败会阻止该SDK会话的后续写入；先检查，不自动重放或清理。

## 指定地面布局

```python
scene = game.Scene()
layout = scene.Layout(assets)
placed = layout.PlaceAlongPath(tree_uri, [(-8, -5), (8, -5)], 5, ground_guid,
                                name="Trees", ray_start_y=20, max_distance=40,
                                min_spacing=0.5)
print(placed)             # accepted/rejected/complete；不保证所有候选都能放下
print(layout.Preview())  # 审查现有事务的真实预检结果
receipt = layout.Apply()
scene.Save()
```

同一layout还提供 `PlaceOnGround(asset,xz,ground_guid,name=...,ray_start_y=...,max_distance=...)` 和
`Scatter(asset,[(min_x,min_z),(max_x,max_z)],count,ground_guid,name=...,seed=...,min_spacing=...,ray_start_y=...,max_distance=...)`。
scatter可用 `count=None,density=...`；候选/尝试最多256，失败计数可读。相同seed、输入及ground结果产生相同布局坐标，实体GUID仍按正常创建分配。

仅指定ground的真实CPU三角形命中参与吸附，不会吸到桌顶等其他实体。所有8个bounds角经过正scale/rotation转换，以最低点对齐命中高度，保留源pivot。
布局还要求 `geometry_source_matches=true`：当前源测量与实际发布模型不匹配时，先通过正常owner明确重导入/加载并刷新，不能用新bounds摆放旧模型。完整 `snapshot_source_matches` 单独记录，直接authoring发布缺少加载器key时保持未证明，不影响已严格核对的几何事实。
当前布局不支持父transform/负scale；Prefab缺乏可信递归bounds时明确拒绝，仍可使用M1显式InstantiatePrefab。
间距检查覆盖本layout已计划的水平AABB；不会假称已验证整个场景的物理碰撞或复杂坡面接触。斜面只在指定采样点命中，复杂footprint需额外验证。
preview/apply前重查scene GUID/revision、资产proof和ground命中，变更后重建计划，不自动采用新revision覆盖人工修改。
默认追加普通实体，使用同一Mesh引用，不生成运行时代理或改源资产。重新散布不自动删除旧集合。

## 实际预览

```python
sheet = game.AssetPreviews().ContactSheet([item["guid"] for item in candidates],
    project_guid=reviewed_project_guid,
    output=project / ".ailu/game-creation/previews/review01", resolution=256)
```

每次仅1~8个真实PNG和便携HTML联系表，目录必须全新且位于当前项目派生cache。使用正常preview/render/readback owner，不生成图像或用文件名代替画面。
Mesh/Material/Texture/Sprite走原生预览，Prefab预览明确不支持。Mesh图标沿用原生灰色几何预览，能检查形状，不证明源材质颜色；完整场景capture另验材质可见性。`source_match` 与磁盘hash、published snapshot revision分别记录；unknown不能当作新源画面已证明。
联系表完成后回填带SHA/source hash/published revision的派生thumbnail引用。Refresh仅保留同proof引用，GetThumbnail读取时再核对，未知完整来源仍显示unknown。
原生仅缓存有界最近请求；Search本身不发capture/import。显式预览可能冷加载选定资源，不能将它的加载成本计入普通索引查询。

```powershell
python -B -m ailu --project <project> --runner '<JSON argv>' assets-refresh
python -B -m ailu --project <project> --runner '<JSON argv>' assets-status
python -B -m ailu --project <project> --runner '<JSON argv>' assets-search "室内木桌" --type mesh --tag wood --limit 4
python -B -m ailu --project <project> --runner '<JSON argv>' --allow-write assets-preview project://Art/Tree.alasset --project-guid <guid> --output <project>/.ailu/game-creation/previews/review01
```

`assets-rebuild`重建派生数据，保留人工labels；refresh发现删除/类型转换后标stale，按GUID识别URI移动。
真实验收继续后台隐藏Editor、原Desktop独占锁；API smoke-only不满足30素材语义场景门禁，最终进度与证据见ExecPlan。
