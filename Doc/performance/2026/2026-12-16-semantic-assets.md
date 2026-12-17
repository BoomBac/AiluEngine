# 语义素材查找与批量放置：派生缓存及可观察成本

日期：2026-12-16。M3 已实现并通过后台真实验收。证据等级：一次同机端到端计量 + 源码分析；没有受控稳定加速结论。

## 问题与根因

原有asset.query提供名称/type/path筛选，但旧场景脚本逐资源查询GUID、bounds再逐实体放置。语义标签、尺寸、预览与布局信息散落在脚本，重复连接/查询和重复import会放大交互成本。
源码核对发现旧warm_living_room中的部分工具名称已不存在，不能把旧脚本当作当前接口事实。当前AssetSystem、AssetEditor、Mesh CPU Prepare、预览viewport、ImageCapture和M1事务均可复用。
源hash与published revision属于不同观察：直接改文件后resident快照可能仍旧。若将磁盘hash直接贴给旧bounds/PNG，会得到错误的缓存命中和“瞬间刷新”。

## 方案与数据流

```text
正常AssetEditor导入/移动与权威Catalog
 → 稳定URI分页 + 小型只读metadata
 → 可删除的project-local JSON目录
 → 独立GUID/type绑定人工labels/本地notice SHA
 → 本地搜索/有界topN
 → 显式CPU Measure或原生preview
 → 原M1 Plan预检/应用/Undo/保存
```

普通索引刷新不触发全部GPU资源加载。显式Measure只复用已有PrepareMesh的CPU流程，返回当前源/依赖proof及本地米制bounds；owner缓存以实际内容proof失效。
目录Search在已加载cache上做简单关键词/同义词和标签/type/style/尺寸过滤，按score/URI/GUID排序。无embedding/服务器/新资产库，cache丢失仍可内存查询重建。
人工labels独立文件保留revision，派生重建不覆盖。unknown许可/metadata不能由名称猜成事实。真实preview明确区分source_match与快照revision，并使用8请求有界缓存。

布局在Python构造普通M1事务，保留256预算与preview→apply约束；指定ground通过现有CPU三角形trace确认，所有8个bounds角旋转缩放后计算pivot高度。
单一seed的候选流和确定性拒绝规则复现坐标；实体仍使用正常GUID。源资产共享，不做每实例重复导入。地面/资产/scene在提交前重检，不自动覆盖用户新revision。

## 原理与取舍

- 本地cache消除重复网络往返，代价是显式Refresh/Measure及O(N)本地检索；不声称为高维相似搜索。
- CPU测量避免为尺寸问题建立GPU资源；仍可能解码、读依赖和hash，首次成本不能藏在“查询很快”后面。
- 源+依赖hash比单文件mtime更可靠，但要读取实际字节。默认metadata未知与显式测量分离，避免索引全量强制导入。
- 批量scene变更沿一次事务，减少逐属性RPC；ground query目前按候选与预检/提交重查，复杂地面重复建立CPU trace仍有显著成本，不承诺零往返。
- 间距只检查本layout的水平AABB，不是完整物理碰撞。负scale/父transform及无可信bounds的Prefab明确拒绝，避免便捷API给出错误保证。
- 原生preview只保留最近8个请求，避免图像缓存无限增长；HTML联系表引用真实PNG，不为可视化引入图像生成或Python第三方依赖。

## 效果与验证

证据根 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/`。最终 `semantic-run-20261216-11/acceptance-evaluation.json` 的实际计量：

| 路径 | 状态/口径 | 总耗时 | 原生调用 |
|---|---|---|---|
| raw asset.query | 20 次实时查询 | 0.789571s | 20 RPC |
| cached Search | 已加载目录，20 次本地查询 | 0.040658s | 0 RPC |
| Rebuild | 初始目录扫描，不含后续30模型全测量 | 5.435963s | 见 semantic trace |
| semantic index | 30项显式CPU测量和labels | 23.466786s | 含实际owner调用 |
| smoke layout | 原生ground检查及普通事务 | 3.121557s | 含预检/重检 |
| semantic layout | 18实例布局 | 2.959805s | 含预检/重检 |

这是同机单 run 固定顺序样本。raw 查询取 owner 实时状态，cached Search 使用显式刷新后的派生事实，新鲜度和结果处理不同；不能将比值当等价契约的稳定加速。
缓存检索去掉了该 warm 路径的20次RPC，但初始索引/测量成本真实存在，布局仍会重核源/scene并按ground射线调用。
没有网页A/B、统计分布/p95、帧率收益或受控编译前后数据。CPU Prepare内容proof缓存的收益只按机制分析，未单独隔离计量。

正确性证据：59/59 Python tests（unit-tests-07）；build08 Debug及相关targets；最终Engine匹配的Catalog166、Scene189、Diagnostics48、Persistence118、glTF和Mesh HiddenCompat79全部PASS。
30个CC0实际模型（15 KayKit树、9 Kenney桌、6 Kenney椅）正常导入，用户D盘源包不修改；未下载ZIP。Kenney GLB派生glTF+BIN且明确记录unlit→PBR差异。
18个Park实例复用GUID，同seed一致，保存新Editor重开后引用一致；改源未重导入会拒绝旧published几何布局。
真实全景/近景与3张原生缩略图独立审查为功能可读性PASS，不作美术质量保证。平地、浅色材质、弱接触阴影和灰色缩略图仍是限制。
AABB底部到真实triangle hit的最大计算误差0.0m、最小计划水平AABB gap0.485714m，仅验证本布局保守bounds；现有约0.02m padding及路径额外抬高0.02m不等于逐顶点物理接触。

## 可迁移经验

缓存的是可重建事实与proof，人工意图单独维护。先区分“源已变”“快照已发布”“画面已读回”，再比较耗时，才能避免把少做验证误当成性能提升。
把批量便利层编译为已有事务，仍把真实几何与版本边界留给owner；未测或无法确认的状态明确unknown。

## 源码索引

- Tools/GameCreation/ailu/catalog.py：派生目录/labels/搜索/显式Measure及proof重核。
- placement.py：布局数学、候选预算、ground确认、普通Plan。
- previews.py：有界native协议、PNG完整性和联系表。
- Editor AutomationAssetService/AutomationSceneService：metadata、稳定分页、Move、ground query。
- AutomationContentService：合法新目录mesh import，复用AssetEditor。
- AutomationAssetPreviewService：既有viewport/generator/capture生命周期。
- Engine Assets/AssetHandlers：既有PrepareMesh CPU元数据薄入口，无GPU。

## 测试闭包与首次真实失败

新增ground射线回归若直接链接全部AutomationSceneService，会拖入FirstPerson/Dock等无关Editor UI符号；不是几何测试需要它们。
实现移到同owner的独立production TU，完整Editor与smoke复用同一RegisterGeometry与相同断言。它缩小编译/链接依赖闭包，不修改ground算法或取消测试。
没有受控构建耗时对比，不宣称编译加速；实际证据是build05/06完整TU闭包链接失败，拆出同owner Geometry TU后build08相关target及79项原生Mesh测试PASS。

首轮后台semantic-run-20261216-01：隐藏审计、glTF循环/展开预算拒绝通过，随后正常Sentry导入失败，源自Mesh先于所引用新Material发布。
这属于既有导入owner的依赖顺序缺陷，不能禁材质或取消依赖检查。普通AssetEditor改为Material/Skeleton先于Mesh/Clip发布，仍保持原首对象返回及新输出逆序清理；真实材质GUID/slot/deps导入与重开在最终Mesh宿主及语义run11通过。原失败、部分输出与SDK锁写保留。
CPU资产诊断还发现无EditorApp时的进度观察空指针，CDB栈保存于diagnostic-debug-01；只跳过不存在UI主机的进度观察，不改变load ticket或断言。

后续真实失败也保留：重复Capture刷新丢thumbnail ref，通过相同proof保留修复；stale layout先查ground导致错误域不稳，复用M1 scene guard先拒绝并加测试。
run10自动链路成功但图像过曝不可读，未签PASS；run11通过正常fixture材质/灯/相机调整获得可辨认画面，没有改Renderer或放宽安全/持久化断言。
将读取成本从每次查询移至显式刷新时，必须同时保留陈旧检测和失败可观察性，否则节省的时间可能只是漏做了正确性工作。
