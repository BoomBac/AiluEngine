# 资产选择器：打开弹窗不应加载候选资产

日期：2026-12-21。范围：Inspector/Editor 共用的 `ObjectAssetDropdown`，不包含 Asset Browser 的主动预览策略。

## 问题与机制

弹窗打开先查询资产数据库，再把每个匹配项做成 UI 行。旧的图标回调调用 `AssetTypeRegistry::GetIcon`，它会为未缓存的候选排队。延迟数帧后，`RetryPendingPreviews` 在一次主线程更新里遍历到期项，对未驻留对象使用同步 `AssetSystem::Load`。纹理预览直接使用原纹理；模型还可能拉起材质、外部贴图和导入依赖。弹窗还有一个较小的隐式加载入口：候选索引变化时，内部选中状态同步触发了和用户点选相同的回调。

## 修复与取舍

- 弹窗只查看已驻留的纹理/Sprite 以及仍匹配资产版本的缓存预览。没有预览时用已缓存的类型图标，或者启动时预热的一张通用图标。打开和搜索都不投递预览，也不调用磁盘加载。
- 刷新列表、静默设置 GUID 时使用不通知的选中状态同步；只有显式选中才延续原来返回资产对象的行为。候选名称不再构建两次。
- 保留原有 Asset Browser 预览队列。用户打开选择器时看不到冷资源的真实缩略图，这是去掉卡顿所接受的预览降级。没有引入异步缩略图或虚拟行，CPU 枚举和布局的开销仍在。

## Windows 实测

同一 AiluTestProj 隔离副本、同一空场景、窗口版 Debug Editor、GTX 1050。点击耗时是 UI 回调 CPU 耗时，不是 click-to-present；预览耗时是一次主线程队列处理的时间。

| 类型 | 候选项 | 点击 CPU：修改前 → 修改后 | 打开后新增的同步预览批次：修改前 → 修改后 |
| --- | ---: | ---: | --- |
| 纹理 | 118 | 50.5 → 46.5 ms | 约 969 ms（85 张原纹理）→ 无 |
| 材质 | 48 | 26.1 → 19.5 ms | 约 669 ms → 无 |
| 网格 | 28 | 25.2 → 12.0 ms | 约 45.6 s（冷加载样本包含外部贴图依赖）→ 无 |

三个进程启动早期依然能观察到原有的 Asset Browser 预览批次；它们发生在打开选择器之前，不归因到此次修复。绝对耗时是这台机器的单次样本；网格 45.6 s 不是每次开弹窗的承诺。原生选择器验证：静默绑定保持候选未驻留，不匹配搜索为空，大小写不敏感搜索命中，显式选择传回正确 GUID 和对象，再次打开不重复通知。移除探针后的 Debug 构建通过。

## 可迁移经验

预览查询、明确加载是两种不同的副作用，分别提供 API。用真实打开/筛选/选择路径测量，并观察随后的数帧，不能只测弹窗构建函数。

## 代码索引

- `Engine/Src/UI/ObjectAssetDropdown.cpp`：`RefreshItems`、`SetSelectedGuid`、`GetPreviewTexture`。
- `Editor/Src/Assets/AssetTypeRegistry.cpp`：`GetCachedIcon`、`RetryPendingPreviews`。
- `Editor/Src/Launcher/EditorAppProjectHandoff.cpp`：选择器的缓存式图标提供者。

