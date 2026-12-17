# 素材目录

`Catalog(game)` 通过现有 Editor 连接只读查询资产。首次搜索在内存建立目录，也可显式调用
`Rebuild()` 或 `Refresh()` 保存派生索引。项目目录不可写时仍可在内存使用。
`Status()` 返回是否已加载、记录数和失效数。

```python
catalog = game.Assets()
catalog.Refresh()
trees = catalog.Search("低多边形户外树木", type="mesh", size_min=3, size_max=10, limit=10)
for tree in trees:
    print(tree["uri"], tree["bounds"], tree["reasons"])
item = catalog.GetCurrent(trees[0]["guid"])
```

`Get` 按 GUID 或完整 URI 精确查找缓存。`GetCurrent` 在使用前重新查询原生 metadata，
比较身份、revision、source hash 和 bounds。来源证明缺失或内容变化时拒绝使用。
`Refresh` 按 GUID 跟踪移动，保留删除或类型变化的失效记录。`Rebuild` 丢弃派生记录后重新扫描。
两者都不修改资产库或导入资源。扫描超出 `max_items` 会失败，不保存不完整索引。

搜索支持类型短名或完整类型、标签、风格及中英文关键词。尺寸过滤使用局部 AABB 的最长边，单位为米。
未知 bounds 不参与尺寸过滤。需要测量某个静态 Mesh 时调用
`catalog.Measure(guid_or_exact_uri)`。它显式请求原生 CPU 准备，可能读取并解析源文件及依赖，
因此成本高于普通搜索和刷新。它会先核对身份与来源证明，测量后再次核对，再更新派生缓存。
不会触发 GPU 上传或重新导入。普通搜索和刷新不主动准备 Mesh。
bounds 来自原生 metadata，`bounds_basis` 说明来源。
标签和风格可来自名称规则或人工录入，不代表测量事实。搜索按匹配分数、URI、GUID 稳定排序。
完整 URI 不进行模糊匹配。

## 本地文件

- `.ailu/game-creation/asset-catalog-v1.json` 是可删除的派生缓存。
- `.ailu/game-creation/asset-labels-v1.json` 独立保存人工标签，重建目录不会覆盖它。

```python
catalog.SetLabel(item["guid"], source="artist review", date="2026-12-16",
                 expected_revision=0, tags=["tree", "outdoor"], style="lowpoly",
                 pivot_hint="bottom_center", placement="ground",
                 license={"id": "CC0-1.0", "source": "Licenses/notice.txt"})
```

人工标签按 GUID 和类型绑定。更新需传当前标签 revision，首次为 0。
许可仅在项目内 notice 文件存在且 SHA-256 与录入时一致时显示 `local_notice`。
这个状态证明本地文件未变化，许可适用范围仍需人工核实。缺失或变化时返回 `unknown`。
标签写入使用独占锁。若进程异常退出留下锁文件，确认没有写入进程后再清理。


## 已捕获缩略图

ContactSheet 等调用方可用 `RecordThumbnail(guid, path, sha256=..., source_hash=...,
revision=..., published_revision=..., source_match="matched" | "unknown")` 记录已有的项目内 PNG。
调用方须传入捕获时核对的资产证明。记录时重核原生身份、来源和发布 revision，并校验文件 SHA-256。
`unknown` 仅表示已发布快照的预览，不能证明完整源内容匹配。
文件最大 16 MiB，宽高各不超过 8192。搜索只返回引用，不读取 PNG。
`GetThumbnail(guid)` 重核原生证明与文件摘要后返回绝对路径。刷新仅保留证明未变化的引用，
重建可丢弃引用。调用方仍需正常处理文件访问失败。
