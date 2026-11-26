# M1　移除失效的 Surfel GI 算法字段

**目标**：从 ECS、Scene／Prefab 写出、两套 Inspector 和自动化目录删除失效的算法接口。当前 Debug 点集、圆盘、覆盖率和 tile 网格是独立的有效能力。M0 通过后实施。

## 删除边界

| 类别 | 当前字段或入口 | 处置 |
| --- | --- | --- |
| 布点／空间网格 | `_base_cell_size`、`_cascade_count`、`_grid_resolution`、`_target_pixel_radius`、`_spawn_coverage_threshold`、`_spawn_spacing_scale`、`_max_spawn_per_frame`、`_spawn_normal_threshold`、`_blue_noise_strength`、`_max_surfel_count` | 同批删除运行时成员、文档成员、复制和编辑逻辑 |
| 旧光照 | `_lighting_enabled`、`_two_bounce`、`_rays_per_surfel`、`_max_lighting_updates_per_frame`、`_lighting_hysteresis`、`_lighting_max_ray_distance` | 同上；改掉仍设置这些值的测试脚本 |
| 单步放置 | `_manual_spawn`、`_spawn_once_requested`、`render.surfel_spawn_once` 及其 `capture_pix` 参数 | 前两项是组件上的临时状态，后者当前只返回 `feature_removed`。删除状态、清零逻辑、命令注册和对外 schema；仓外旧脚本会收到未知方法 |
| 有实际消费者 | 组件的 `_enabled` 与 ECS 启用位、圆盘、coverage、tile grid、fixture 辐照度显示、曝光、级联筛选和 lighting debug mode | 保留各自语义。当前 `_debug_lighting_mode` 有反射，`_debug_draw_tile_grid` 是临时成员；两者都未进入 Scene 文档。本次保留其现有重载默认值，新增持久化另议 |

[组件与临时状态](../../../../Engine/Inc/Scene/Component.h) · [持久文档](../../../../Engine/Inc/Assets/AssetDocument.h) · [实际 Debug 消费](../../../../Engine/Src/Render/Features/SurfelGI.cpp) · [自动化注册](../../../../Editor/Src/Automation/AutomationCaptureService.cpp)

## 实施顺序

1. 按 M0 清单逐字段核对渲染、反射、脚本动态属性名与资产样本。并行的 [CPU 放置方案](../cpu-surfel-placement-execplan.md)可能引入新的点集生产者。若届时出现真实读取，先记录其新语义和替代字段，再迁调用；旧照明算法和新的 Debug 输入分别验收。
2. 对副本中的 Surfel component payload 按字段名剔除已淘汰的键，报告文件、实体和字段；保留身份、原有 Debug 值与两种启用状态。 M1 只处理这组字段，整份文档的版本和层级升级由 [M2](m2-scene-prefab-format.md)统一承担。已失效的键不再设运行时转换分支。
3. 同时修改 [场景捕获](../../../../Engine/Src/Scene/EntitySerializer.cpp)、[场景恢复](../../../../Engine/Src/Assets/AssetHandlers.cpp)、[Prefab 实例化与刷新](../../../../Engine/Src/Scene/PrefabSystem.cpp)、[单选](../../../../Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp)和[多选](../../../../Editor/Src/Inspector/ComponentInspectorFields.cpp)。运行 AHT。保留 `render.surfel_debug_load_fixture`、`render.surfel_debug_clear_fixture` 和 `render.surfel_debug_settings`。
4. 更新实际写旧字段的 [TAA 用例](../../../../Test/TaaM8Acceptance.h)和 [Streamline 用例](../../../../Test/StreamlineM2GiToggleAcceptance.mjs)。继续断言 feature 切换和渲染结果，避免通过删断言掩盖输出变化。

## Acceptance Criteria

- 用含非默认旧值的 Scene 和 Prefab 做离线转换、打开、保存、重载及实例化。新文件不再写上表旧键；已有 Debug 值、实体身份、组件存在性和启用位符合基线，输入原件哈希一致。
- 单选／多选均无失效控件；枚举自动化命令只暴露有效方法。旧方法返回通用未知方法错误，三个保留方法能加载、查询／调整、清空 fixture。
- 在相同点集和相机下对比 coverage、disk 或 tile-grid 输出及开关行为。单独记录 Debug 路径的画面和数值结果；本阶段不以 DXR 光照作为前置条件。通过后更新 [progress.md](progress.md) 与渲染架构文档。
