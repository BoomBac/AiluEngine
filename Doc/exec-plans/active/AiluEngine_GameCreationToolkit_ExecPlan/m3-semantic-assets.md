# M3 — Semantic Asset Catalog & Scene Composition

> 前置 M2 PASS。目标：将已有模型包转为 Agent 可检索、可确定放置、可检查的素材，不更换 AssetSystem。

## Purpose / Scope / Non-goals

在 asset.query 之上构建轻量派生索引、类型/标签/风格/尺寸/预览/放置语义。利用用户已有 Kenney、Quaternius 或项目许可明确资源。先支持静态 Mesh、Material、Prefab、Texture/Sprite 的必要字段。先规则和人工/Agent 离线标签，不引入 embedding 服务、自动下载、海量资产导入、训练/美术生成，未知许可不分发。

## Baseline / Relevant Files

`Engine/{Inc,Src}/Framework/Common/AssetSystem.*`、AssetRegistry/Catalog 及类型化 metadata 实际实现、`Editor/Src/Automation/AutomationReadModel.cpp`、asset.query 的注册 owner、`Tools/SceneRecipes/warm_living_room/{setup,import,detail_preflight}.mjs`、既有 Mesh/Prefab preview/thumbnail、`Doc/architecture/{asset-system,content-authoring}.md`、M1 SDK。

## Architecture Constraints / Target Outcome

### A. 派生目录，不是第二套资产库

在 project writable cache（现有 cache 目录命名按 checkout）保存版本化 JSON/SQLite（只择一；小规模默认 JSON）索引；按 GUID + URI + source/content revision/hash 刷新，AssetSystem 是权威。禁止写原 Catalog；无索引仍能工作。路径仅 project contained; 可删除重建，source 移动时按 GUID 更新 URI；删除/类型转换标 stale，不作为候选。
建议记录：
```json
{
  "guid": "<existing asset GUID>",
  "uri": "project://Art/wooden_table.alasset",
  "type": "Mesh",
  "name": "wooden_table",
  "tags": ["furniture", "wood", "indoor"],
  "style": "low_poly",
  "bounds": {"min": [-0.9, 0, -0.45], "max": [0.9, 0.8, 0.45], "unit": "m", "space": "local"},
  "pivot_hint": "bottom_center",
  "placement": "ground",
  "source_license": {"id": "CC0-1.0", "source": "<verified local notice>"},
  "metadata_status": "ready",
  "thumbnail": "<artifact reference>"
}
```
GUID/类型/真实 bounds 从已有 metadata/CPU mesh bounds 读，若未 ready 显式 unknown，不强制全量 GPU hydration。标签/placement 为可编辑建议，与测量字段分层。bounds 必须标单位和 local space；带父 transform、负缩放等放置时转换真实 world AABB 或明确不支持，不猜尺寸。所有资产许可使用本地 notice/source manifest；不从文件名推断。
标签可由文件名/目录规则 + 小型人工或 Agent patch 离线生成；覆盖要有来源、日期、revision。用户手工标签优先；重建 derived 数据不丢人工维护的标签文件。

### B. 搜索与预览

SDK `assets.search(query, type=..., tags=..., style=..., size_min/max=..., limit=...)` 返回有界候选、明确匹配理由、GUID/URI、尺寸、预览 refs、未知字段。优先简单关键词/同义词及 filter，稳定排序（匹配分、URI）；精确 URI 不走 fuzzy。默认不返回海量缩略图；只请求 top N、真实 preview/capture 编码和 bounded contact sheet，不能拿 filename 充当画面。重复查询不重复 import/capture；缓存带 content revision。
CLI 索引 rebuild/refresh/status/search，M1 asset.resolve 继续支持准确引用。若 owner 已有等价查询扩展则直接适配。

### C. 场景放置便利设施

在 SDK 复用 plan.spawn / existing prefab instantiate。提供明确 `place_on_ground`、`place_along_path`（线段均匀采样）、`scatter`（指定区域、seed、count/density、最小间距）三类简单布局；最多有限 candidate 及失败计数；执行前 preview，碰撞/地面检查采用实际 scene.raycast/已有可用几何 query，无法确认则 unknown；不添加地形/新物理算法。地面吸附只按指定 ground surface，避免吸在桌顶等错误物体，保持真实 pivot 与 scale，不修改源资产。用户可手动调整生成实体。
批量放置遵循 M1 预算/事务。将结果保存为普通场景实体，不引入静态模型运行时代理格式；Mesh 重复引用同 asset。任何重新散布都显式选择由本工具创作的集合 GUID/revision，默认追加，不覆盖整个场景。

### D. 最小验证场景

以至少 30 个有许可、跨 3 个类别的本地资产为样本；达不到数量时说明资源 blocker，不下载不明资源，允许已有引擎合法原型资产补足且记录。执行“低多边形户外树木，尺寸 3~10m”“室内木桌”“可供游戏游客使用的座椅”等查询，检查真实 metadata、候选 thumbnails 与错误/未知字段。构建 3D park/room 场景：路径、重复树木、桌椅/设施、地面吸附和一处相机；保留已有用户实体。确认相同 seed 的布局坐标稳定，源资产不重复导入。移动/修改/删除少量资产，验证 refresh 与 stale 识别。

## Validation / Acceptance Criteria

- [x] 索引是派生 cache，重建不损权威 Catalog 或人工标签；未知许可/metadata 明示，不伪造尺寸或素材。
- [x] 类型/标签/关键词/尺寸过滤、候选排序、错误选择和增量 refresh 测试通过；重复查询无重复导入。
- [x] Agent 用高层 query/place 创建实际场景，批量操作可预检、失败诊断有定位、保存重开正确、真实视图/资产缩略图可读。
- [x] same seed 布局稳定，ground/pivot 对齐、无明显意外穿插；定量检查地面接触与间距。至少审查真实画面。
- [x] 记录普通查找 vs 索引/批量放置的调用/耗时样本（若能测）；相关 asset/Automation/recipe/scene 测试 PASS；更新 progress。

## Known Follow-ups / Outcomes / Resume Protocol

不建立网络素材商店、不做复杂布局优化及生成式美术。M4 使用本期稳定 URI/Prefab 入口；M5 复用素材 style 标签。M3 PASS；M4 尚未读取或实施。


## Final acceptance — 2026-12-16 PASS

完整证据与失败历史见 [progress.md](progress.md) 的 M3 final acceptance。证据根 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/`。

- `unit-tests-07.txt`：59/59；`build-20261216-08`：默认 Debug 与六个相关 target 编译链接 PASS。
- Catalog166 / Scene189 / glTF（native02 指定三项）、Persistence118（native03）、Diagnostics48（native04）、Mesh HiddenCompat79（mesh-placement02）PASS。
- `semantic-run-20261216-11`：30 个真实 CC0 Mesh 跨树/桌/椅，三类查询与 native 缩略图；18 个普通实体、相同 seed、真实 ground ray、revision/stale/Undo、保存重开与引用复用通过。
- 几何和 snapshot 来源 proof 分层；不把未知元数据/不支持测量的 FBX 或 Prefab 猜成可安全自动布局。
- 原始 report 保留自动 PASS 待视觉状态；独立 `acceptance-evaluation.json`、`root-visual-review.json` 为功能可读性 PASS。
  全景 frame2246/rev16 与近景实际审查，非单凭 PNG 文件存在签收。
- 最大 AABB 底部/triangle hit 计算误差 0.0m、最小计划水平 gap 0.485714m；已有约0.02m bounds padding，路径另由正常 Plan 抬高0.02m。
  不保证逐顶点接触、斜坡完整 footprint 或全场景物理无碰撞。负 scale/父 transform/无可信 Prefab bounds 自动布局显式拒绝。
- 后台 SW_HIDE 与窗口抽样证据见 progress；没有前台输入。源包未修改，GLB 派生及 unlit→PBR 差异有 hash/provenance。
- 时间/调用样本与理论边界见 [性能笔记](../../../performance/2026/2026-12-16-semantic-assets.md)。无网页 A/B 或稳定提速承诺。

Cook/Player 不属于当前 gate，记 NA；所有原失败保留。M3 到此结束，不自动进入 M4。
