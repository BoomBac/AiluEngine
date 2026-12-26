# AiluEngine Weather System ExecPlan

## 1. Purpose

为 AiluEngine 设计并规划第一版简洁、低侵入、不污染场景序列化数据的天气系统（Weather System），完成从气象语义、预设管理、运行时插值/演化到现有环境/风场/雾子系统覆写桥接的统一契约，并为后续首个天气渲染子系统（Snow）以及未来的 Rain / Sleet 提供稳定的只读输入快照。

本文档当前为**设计定稿与执行计划**；代码尚未实现。Snow 渲染管线（降水粒子、遮挡图、地表积雪着色）需独立评估方案，不在本计划的实现范围内。

## 2. Scope / Non-goals

### In Scope (第一版天气系统)

- 5 个核心对象：
  - `WeatherState`：气象语义与运行时覆写参数的值结构。
  - `WeatherPreset`：`.alasset` 资产，定义晴天、阴天、小雪、暴雪等可复用目标预设。
  - `WeatherController`：归属单个 `Scene` 的运行时控制器，负责预设切换、平滑插值、手动覆写、暂停/重置与积雪累积量演化。
  - `WeatherBindings`：纯值映射层，产出只读 `WeatherRuntimeOverride` / `WeatherRuntimeSnapshot`，按 `Base Profile + Runtime Override = Resolved State` 驱动现有渲染子系统。
  - `WeatherEditor`：轻量编辑与预览面板（预设切换/保存、过渡时间、手动滑块、一键清除运行时覆写）。
- 场景持久化锚点：仅在 `ECS::EnvironmentComponent` 上新增一个 `_default_weather_preset` GUID 字段，用于指定地图加载时的初始天气预设。
- 风场融合：通过可选 `_wind_override_weight` 混合到现有 `WindFieldSnapshot`，保持单一风场权威及连续的 `prev/cur` 积分语义。
- 运行时渲染数据通道：将只读 `WeatherRuntimeSnapshot` 透传到 `SceneRenderData` 与 `CBufferPerSceneData`（`b2`），供现有与未来天气渲染子系统消费。
- 最小测试覆盖：插值、权重混合、风场连续积分、序列化兼容性及零覆写关闭路径的自动化/smoke 验证。

### Non-goals (明确不做)

- **Snow 子系统渲染管线**：飘雪粒子方案（如是否复用 `VfxWorldCellProducer`）、顶视遮挡深度图、Deferred/Forward 积雪着色、雪面微晶高光与 TAA 抗闪等，均留待独立评估文档确认后再立项。
- **Rain / Sand / 动态表面交互**：雨丝、Wetness、Puddles、雪痕/脚印压痕等。
- **平级 `WeatherGlobalComponent`**：不新增与 `EnvironmentComponent` 平级、争夺参数控制权的全局天气组件。
- **复杂气象系统**：区域化天气、天气锋面、真实气象学与温湿度场模拟、季节演化、多层局部风场求解、自动天气预报、节点图编辑器。
- **新全局单例**：不引入 `WeatherManager::Get()` 等隐式全局状态。
- **自动回写美术配置**：运行时天气切换或插值绝不修改 `EnvironmentComponent`、`WindGlobalComponent` 或 `VolumetricFog` 的序列化字段，也不将场景或资产标脏。

## 3. Architecture Constraints

1. **三层职责分离**：
   - `Weather` 层：气象语义与动态演化（预设、降水率、雪比例、积雪累积量、过渡插值）。
   - `Environment` 层：美术配置的基准渲染参数（`EnvironmentComponent`、`WindGlobalComponent`、`VolumetricFog`）。
   - `Renderer` 层：只读帧快照消费与 GPU 执行（`SceneRenderData`、`CBufferPerSceneData`、各 `RenderFeature` / Pass）。
2. **Base Profile + Runtime Override = Resolved State**：
   - 美术保存的配置是基准值，天气只提供运行时覆写与权重。
   - `_override_weight == 0` 或无活跃预设/覆写时，所有下游参数与现状逐位一致，保证现有云雾编辑器的独立调试能力。
3. **单一风场权威**：
   - 复用 `WindGlobalComponent` -> `Scene::RefreshWindField` -> `WindFieldSnapshot` 的现有数据流。
   - 天气通过 `_wind_override_weight` 混合目标风速/方向/阵风参数，**必须在推进 `cur_advection` / `cur_gust_phase` 积分之前完成参数混合**，确保植被与云层的 `prev/cur` 相位连续，不因天气切换产生倒退或闪烁。
4. **遵循现有模块边界与构建约束**：
   - `Engine` 不依赖 `Editor`；天气核心逻辑（`WeatherState` / `WeatherPreset` / `WeatherController` / `WeatherBindings`）不依赖 RHI 或 GPU API。
   - 修改 `EnvironmentComponent` 反射属性时，只修改源 header 并通过正常构建/AiluHeadTool 更新 `generated/*.gen.*`，禁止手改生成文件。
   - 兼容旧场景/Prefab：缺省 `_default_weather_preset` 反序列化为 `Guid::EmptyGuid()`，不触发任何天气覆写。
   - 遵循 `AGENTS.md`：命名规范（`_member`、`f32`/`u32`、`kConst`）、160 列控制、仅使用 `cmake --build --preset build-debug` 验证。
   - `WeatherEditor` UI 新增时需遵循 `Doc/architecture/ui-design-system.md` 与 `Doc/architecture/ui-layout.md`（B1 Light/Dark 共享几何契约）。
5. **多线程安全**：
   - `WeatherController` 状态更新与预设解析仅在 owner/main thread（`Scene::Update` 等同步点）执行。
   - `SceneRenderPreparation` 按值拷贝只读 `WeatherRuntimeSnapshot` 进入帧数据；渲染线程与 Pass 不反查 `WeatherController`、不加载资产。

## 4. System Design

### 4.1 分层与数据流

```text
EnvironmentComponent::_default_weather_preset (Guid, 唯一场景持久化锚点)
        │
        ▼ (场景加载 / 显式应用)
WeatherPreset (.alasset: Clear / Overcast / LightSnow / Blizzard)
        │
        ▼
WeatherController (Scene 持有运行时实例，仅内存态，不序列化插值进度)
        │  - 预设切换与平滑过渡 (transition_seconds)
        │  - 手动覆写 / 预览 / 暂停 / ClearOverride
        │  - _snow_accumulation 独立演化或手动锁定
        ▼
WeatherState (当前气象语义值)
        │
        ▼
WeatherBindings (纯函数转换，不触碰资产与 GPU 资源)
        │
        ├──► WeatherRuntimeOverride
        │      ├──► Scene::RefreshWindField()   ──► Resolved WindFieldSnapshot (含 prev/cur 相位)
        │      ├──► EnvironmentSystem::Update() ──► Resolved 云覆盖/环境调制 (不改写组件)
        │      └──► VolumetricFog 录制前解析     ──► Resolved 雾密度/雾距/环境散射 (不改写 Feature)
        │
        └──► WeatherRuntimeSnapshot (纯值快照)
               ├──► SceneRenderData::_weather
               └──► CBufferPerSceneData (b2) ──► 未来 Snow / Rain / Surface Shader 只读消费
```

### 4.2 核心数据结构（草案）

命名遵循仓库约定；具体类型头放置于 `Engine/Inc/Weather/`。

#### `WeatherState`

```cpp
struct WeatherState
{
    // 气象语义元数据（第一版不做温湿度场模拟，仅作预设语义与未来雨雪阈值参考）
    f32 _temperature = 15.0f;            // 摄氏度
    f32 _humidity = 0.5f;                // [0, 1]

    // 降水语义（_snow_fraction 是“降水中雪的比例”，天然支持雨夹雪）
    f32 _precipitation_rate = 0.0f;      // [0, 1]
    f32 _snow_fraction = 0.0f;           // [0, 1]

    // 地表累积状态（与瞬时降水解耦，支持“雪停但地上仍有积雪”）
    f32 _snow_accumulation = 0.0f;       // [0, 1]

    // 环境渲染覆写目标
    f32 _cloud_coverage = 0.0f;          // [0, 1]
    f32 _cloud_override_weight = 0.0f;   // [0, 1]
    f32 _fog_density = 0.0f;             // >= 0
    f32 _fog_override_weight = 0.0f;     // [0, 1]

    // 可选风场覆写（通过权重混合到现有 WindFieldSnapshot，不替代 WindGlobalComponent）
    Vector3f _wind_direction = Vector3f::kZero;
    f32 _wind_speed = 0.0f;              // m/s
    f32 _wind_gust_strength = 0.0f;      // >= 0
    f32 _wind_override_weight = 0.0f;    // [0, 1]，0 = 完全保留场景 WindGlobalComponent

    // 总覆写权重（0 = 完全使用美术 Base Profile，便于独立调试环境/云雾）
    f32 _override_weight = 0.0f;         // [0, 1]
};
```

> 说明：为便于精确控制“天气只接管雾而不动云”或“只接管降水而不动风”，`cloud` / `fog` / `wind` 各自保留局部权重，并最终与总 `_override_weight` 相乘得到有效权重。

#### `WeatherPreset`

使用现有 `.alasset` 文档体系（JSON 编解码参考 `VfxAsset` / `AssetDocument` 的轻量模式，无需额外二进制格式）：

- `_preset_name`（`String`）：显示名称
- `_state`（`WeatherState`）：目标气象状态
- `_default_transition_seconds`（`f32`）：切换到该预设时的默认过渡时长
- `_accumulation_rate`（`f32`）：可选的积雪自然累积速率（每秒增量，受 `_precipitation_rate * _snow_fraction` 缩放；`0` 表示直接插值到目标 `_snow_accumulation`）
- `_melt_rate`（`f32`）：可选的融雪速率（每秒减量，供后续无降水/升温时使用）

内置 4 个基础预设（作为默认模板或测试资产）：
- `Clear`：晴天（`_override_weight = 1`，降水 0，积雪目标 0，低雾低云或留白权重 0）
- `Overcast`：阴天（高云覆盖、微增雾、无降水）
- `LightSnow`：小雪（`_precipitation_rate = 0.35`, `_snow_fraction = 1.0`, 中等云雾、轻风覆写）
- `Blizzard`：暴雪（`_precipitation_rate = 1.0`, `_snow_fraction = 1.0`, 高云高雾、强风/高阵风覆写）

> 细节约束：`Clear` 预设若希望“恢复场景原始云雾/风”，应将对应的局部覆写权重设为 `0`，而不是强行把场景雾密度覆写成 `0`。

#### `WeatherRuntimeOverride` / `WeatherRuntimeSnapshot`

由 `WeatherBindings::BuildSnapshot(const WeatherState &)` 统一计算（纯函数）：

- 有效总权重 `_active`：`bool`（当所有有效权重与降水/累积量为 `0` 时为 `false`）
- 降水与地表状态：`_precipitation_rate`、`_snow_fraction`、`_snow_accumulation`、`_temperature`、`_humidity`
- 有效环境覆写：
  - `_cloud_coverage` 与有效 `_cloud_weight`（`_override_weight * _cloud_override_weight`）
  - `_fog_density` 与有效 `_fog_weight`（`_override_weight * _fog_override_weight`）
- 有效风场覆写：
  - `_wind_direction`（已安全归一化，零向量/非有限值退化为权重 `0`）、`_wind_speed`、`_wind_gust_strength`
  - 有效 `_wind_weight`（`_override_weight * _wind_override_weight`）

### 4.3 `WeatherController` 行为契约

- **所有权与生命周期**：
  - 由 `Scene` 按值或 `Scope` 持有（与 `_wind_field_snapshot` 同级），不新建全局单例。
  - `Scene` 初始化 / 加载时读取活跃 `EnvironmentComponent::_default_weather_preset`（若非空且解析成功）并直接应用为初始状态（无过渡延迟）。
  - `Scene` Clone / Reset 时清空运行时过渡队列并重新从新场景初始预设初始化；Edit / Play 模式边界需明确：PIE 克隆拥有独立的 `WeatherController`，不会改动源编辑场景状态。
- **核心接口（概念签名）**：
  - `SetPreset(const Ref<const WeatherPreset> &preset, f32 transition_seconds = -1.0f)`
  - `SetManualOverride(const WeatherState &state, f32 transition_seconds = 0.0f)`
  - `ClearOverride(f32 transition_seconds = 0.0f)`（平滑或立即将所有有效权重归零，回到 Base Profile）
  - `SetAccumulationLocked(bool locked, f32 value = 0.0f)`（预览与回归截图时锁定 `_snow_accumulation`）
  - `SetPaused(bool paused)`
  - `Update(f32 delta_time)`
  - `const WeatherState &State() const`
  - `const WeatherRuntimeSnapshot &Snapshot() const`
- **数值安全与插值**：
  - 所有浮点输入经过 `isfinite` 与范围钳制（`clamp`）。
  - 过渡期间使用时间归一化平滑插值（`smoothstep` 或指数阻尼，确保帧率无关且终点精确收敛到目标值）。
  - `_wind_direction` 插值使用归一化球面/线性防零保护，避免相反风向插值穿过零向量产生瞬时无风或方向翻转。
  - `delta_time <= 0` 或暂停时只刷新 `Snapshot()`，不推进过渡计时和 `_snow_accumulation`。

### 4.4 `WeatherBindings` 与现有子系统的对接

#### A. 风场混合（已拍板：`_wind_override_weight` 混合到 `WindFieldSnapshot`）

在 `Scene::RefreshWindField(bool advance, f32 delta_time)` 中执行：

1. 读取场景中活跃的 `WindGlobalComponent` 作为 Base（若无组件，则 Base 为无风：`direction = 0, speed = 0, gust = 0`）。
2. 读取 `WeatherRuntimeSnapshot` 的风覆写（有效权重 `w = clamp(_wind_weight, 0, 1)`）。
3. 当 `w > 0` 且天气风方向有效时，在**计算本帧步进积分之前**合成有效风参数：
   - 若 Base 无有效风，可直接以天气风方向为基准、`speed = lerp(0, weather_speed, w)`、`gust = lerp(0, weather_gust, w)`。
   - 若 Base 有有效风，`direction = SafeNormalize(lerp(base_dir, weather_dir, w))`，`speed = lerp(base_speed, weather_speed, w)`，`gust = lerp(base_gust, weather_gust, w)`。
   - 保留 Base 的 `_gust_frequency`、`_gust_spatial_frequency`、`_turbulence`、`_cloud_speed_scale`（当 Base 无风组件但 `w > 0` 时提供合理默认正值，否则阵风无相位）。
4. 将合成结果写入 `_wind_field_snapshot`，随后执行原有的：
   ```cpp
   _prev_advection = _cur_advection;
   _prev_gust_phase = _cur_gust_phase;
   _cur_advection += resolved_direction * (resolved_speed * delta_time);
   AdvanceCloudWind(_wind_field_snapshot, wind_step);
   _cur_gust_phase += resolved_gust_frequency * delta_time;
   ```
5. **不回写 `WindGlobalComponent` 的任何字段**。当 `w` 降回 `0` 时，风速/方向自然回到 `WindGlobalComponent`，且积分相位依然连续。

> 潜在注意点：目前 `Scene::RefreshWindField` 在无 `WindGlobalComponent` 时会清空 `_wind_field_snapshot`（仅保留 `_cloud_advection`）。接入天气风覆写时，只要 `w > 0`，即便场景没有放置 `WindGlobalComponent`，也应允许天气风驱动 `WindFieldSnapshot`（`_has_global_wind = true`），并在 `w == 0` 且无风组件时恢复清空行为。

#### B. `EnvironmentSystem` / 云参数覆写

- 当前 `EnvironmentComponent::_clouds` 持有云区域密度/覆盖度（`CloudRegionSettings::_coverage`）与 hybrid height fog 参数。
- 在 `EnvironmentSystem::Update` 构造帧内 `_runtime` 快照时（不修改 `component` 本身），若 `_cloud_weight > 0`，按 `lerp(region._coverage, weather._cloud_coverage, _cloud_weight)` 生成运行时值。
- 针对纯纹理覆盖模式（`_cloud_coverage_mode == 2`），M2 阶段仅记录兼容策略（如不破坏已有绘制覆盖图，仅在需要时调整 `_coverage_remap_min/max` 的运行时副本或标注暂缓）。

#### C. `VolumetricFog` 覆写

- 当前基础近距雾参数（`_fog_density`、`_fog_distance` 等）是 `VolumetricFog` `RenderFeature` 的反射属性，并非 `EnvironmentComponent` 的成员。
- 在 `VolumetricFog::AddRenderPasses` / `OnRecordRenderGraph` 录制当帧 Pass 时，基于 `rendering_data._scene_data._weather` 计算局部 `resolved_fog_density = lerp(_fog_density, weather._fog_density, weather._fog_weight)` 传入当帧 Pass 参数与常量缓冲，**禁止写回 `VolumetricFog::_fog_density` 成员本身**（否则会污染编辑器面板显示和用户调试值）。

#### D. `SceneRenderData` 与 `CBufferPerSceneData` (`b2`)

- `SceneRenderData` 增加只读值成员：`WeatherRuntimeSnapshot _weather{};`
- `SceneRenderPreparation::Prepare` 从 `s.GetWeatherSnapshot()` 按值拷贝。
- `CBufferPerSceneData`（`Engine/Inc/Render/ShaderInterop.h`）末尾预留 2 个 `float4`（32 字节，配合现有尾部字段确保 `sizeof % 256 == 0`）：
  - `float4 _WeatherPrecipitation;` — `x: _precipitation_rate, y: _snow_fraction, z: _snow_accumulation, w: _override_weight`
  - `float4 _WeatherEnvironment;` — `x: _cloud_coverage, y: _fog_density, z: _temperature, w: _humidity`
- 无活跃天气时两槽全为 `0`，Shader 端可用 `any` / 阈值快速分支跳过。

### 4.5 `EnvironmentComponent` 唯一持久化挂点（已拍板）

在 [EnvironmentComponents.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Components/EnvironmentComponents.h#L253-L315) 的 `EnvironmentComponent` 中仅新增 1 个反射字段：

```cpp
APROPERTY()
Guid _default_weather_preset = Guid::EmptyGuid();
```

- 序列化/Prefab/SceneStreaming 跟随 `EnvironmentComponent` 反射与现有文档路径自动处理（需核对 `EntitySerializer.cpp` / `PrefabSystem.cpp` 是否按字段手写）。
- 旧场景或未配置该字段的场景默认 `Guid::EmptyGuid()`，加载后不启用任何天气覆写。
- `EnvironmentComponent` Inspector 中仅多出一个预设资产选择槽；运行时的实时切换与调参统一放在 `WeatherEditor`。

### 4.6 `WeatherEditor` 最小交互设计

- 独立轻量面板，仅操作当前活跃 `Scene` 的 `WeatherController` 与 `WeatherPreset` 资产：
  1. 预设选择下拉 + “应用”（按默认过渡时间切换）/ “立即应用”
  2. 新建 / 保存当前滑块值为 `WeatherPreset` 资产
  3. 过渡时长（秒）与暂停/恢复按钮
  4. 手动覆写滑块：总覆写权重、降水率、雪比例、积雪累积（含锁定开关）、云/雾/风覆写值与各自权重
  5. “清除运行时覆写”按钮（一键回到美术原始 `Environment` / `Wind` / `VolumetricFog`）
  6. 只读状态区：显示当前 `WeatherState` 与是否正在覆写 `Wind / Cloud / Fog`
- 主题与控件复用 B1 Light/Dark 原生规范，不自定义静态覆盖层。

### 4.7 预留给后续渲染子系统（Snow / Rain）的接口边界

后续评估 Snow 渲染方案时，可以直接以 `SceneRenderData::_weather` + `CBufferPerSceneData` 为只读输入，无需回头重构天气控制层：

- 降水驱动：`_precipitation_rate` × `_snow_fraction`（雪）、`_precipitation_rate` × `(1 - _snow_fraction)`（雨）。
- 地表驱动：`_snow_accumulation`（雪覆盖/厚度），后续雨子系统可在同一契约下扩展 `_wetness`。
- 风场驱动：直接读取现有 `WindFieldSnapshot` 与 `b2` 中的 `_Wind*` 槽位。
- 待独立评估的 Snow 渲染议题（不在本计划内定案）：
  - 飘雪粒子路线（如复用工作区现有的 `VfxWorldCellProducer` vs 独立 GPU 粒子 Pass vs 屏幕空间方案）
  - 屋檐/室内遮挡方案（顶视正交 Shelter Depth Map vs 已有阴影/碰撞查询）
  - 地表积雪方案（Deferred Pre-Lighting GBuffer 覆写 vs 材质层统一节点 vs 混合方案）
  - 探针视图、透明/水体与 TAA 兼容性策略

## 5. Module Layout & Relevant Files

### 拟新增文件

- `Engine/Inc/Weather/WeatherTypes.h`（`WeatherState`、`WeatherRuntimeSnapshot`）
- `Engine/Inc/Weather/WeatherPreset.h` / `Engine/Src/Weather/WeatherPreset.cpp`
- `Engine/Inc/Weather/WeatherController.h` / `Engine/Src/Weather/WeatherController.cpp`
- `Engine/Inc/Weather/WeatherBindings.h` / `Engine/Src/Weather/WeatherBindings.cpp`
- `Editor/Inc/Windows/WeatherEditor.h` / `Editor/Src/Windows/WeatherEditor.cpp`（或按 Editor 现有面板目录约定放置）
- `Test/WeatherSystemSmoke.cpp`（M1/M2 无头单元测试与契约检查）

### 需修改的现有文件

- [EnvironmentComponents.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Components/EnvironmentComponents.h)（新增 `_default_weather_preset`）
- [Scene.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Scene/Scene.h) / [Scene.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Scene/Scene.cpp)（持有 `WeatherController`、推进更新、`RefreshWindField` 权重混合）
- [SceneRenderPreparation.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/SceneRenderPreparation.cpp)（拷入 `_weather` 快照、写入 `b2`）
- [RenderingData.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/RenderingData.h)（`SceneRenderData::_weather`）
- [ShaderInterop.h](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Inc/Render/ShaderInterop.h)（`CBufferPerSceneData` 末尾新增 2 个 `float4` 并保持 256B 对齐）
- [Environment.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Environment.cpp)（只读云覆盖度覆写）
- [VolumetricFog.cpp](file:///c:/Users/liusongchen_e/OneDrive/AiluEngine/Engine/Src/Render/Features/VolumetricFog.cpp)（录制期局部雾密度覆写）
- `EntitySerializer.cpp` / `PrefabSystem.cpp`（如 `EnvironmentComponent` 为手写序列化字段，需补 `_default_weather_preset` 读写与旧数据缺省兼容）

## 6. Current Milestone & Milestones

**Current Milestone**: M1–M3 实现与验收完成（BoomBac DX12）；M4 Snow 尚未开始，独立立项。

- **M1：核心对象与纯 CPU 契约**
  - 实现 `WeatherState`、`WeatherPreset`（编解码与 4 个默认预设参数）、`WeatherController`、`WeatherBindings`。
  - 编写 `WeatherSystemSmoke`：验证默认空状态无覆写、预设平滑插值、暂停/重置、积雪率与降水率解耦、非法/NaN 输入保护、风方向相反插值稳定性。
  - 验证：`WeatherSystemSmoke` 通过 + `build-debug` 通过。
- **M2：Scene、Wind、Environment、VolumetricFog 与 `b2` 接线**
  - `EnvironmentComponent` 新增 `_default_weather_preset`（检查反射生成与序列化兼容）。
  - `Scene` 持有 `WeatherController` 并在 `RefreshWindField` 完成 `_wind_override_weight` 混合。
  - `SceneRenderPreparation` / `ShaderInterop` 写入 `SceneRenderData::_weather` 与 `CBufferPerSceneData`。
  - `EnvironmentSystem` 与 `VolumetricFog` 消费只读覆写（不修改序列化字段与 Feature 反射属性）。
  - 验证：无 `WeatherPreset` 时旧场景行为不变；开启天气切换不污染场景 dirty 状态、不修改 `WindGlobalComponent` / `VolumetricFog` 原始值；风速/方向切换时 `prev/cur` 相位连续；`build-debug` 通过。
- **M3：`WeatherEditor` 面板与基本预览**
  - 实现轻量 `WeatherEditor`（遵循 B1 Light/Dark 规范），对接预设切换/保存、手动覆写与一键清除。
  - 验证：手动/预设切换驱动现有云/雾/风变化，点击“清除运行时覆写”立即恢复基准配置；`build-debug` 通过。
- **M4（后续独立立项）：Snow 渲染管线评估与接入**
  - 另起评估/ExecPlan，基于已稳定的 `SceneRenderData::_weather` 与 `b2` 槽位设计并实现 Snow 子系统。

## 7. Progress

- [x] 完成现有 `EnvironmentComponent`、`WindGlobalComponent` / `WindFieldSnapshot`、`VolumetricFog`、`SceneRenderPreparation`、`ShaderInterop` 源码调研。
- [x] 确定第一版设计边界与关键决策（不另建平级天气组件、风场通过 `_wind_override_weight` 混合、Snow 渲染管线独立评估）。
- [x] 完成本设计文档归档。
- [x] M1：核心对象与 Smoke 测试（2026-12-25，BoomBac）。
- [x] M2：Scene / Wind / Fog / Cloud / `b2` 接线（CPU/Debug gate）。
- [x] M3：`WeatherEditor` 实现与验证（双主题、实际预设应用/保存/清除及 GPU 对照）。

## 8. Decision Log

| 日期 | 决策 | 原因 |
| :--- | :--- | :--- |
| 2026-12-25 | 采用 `Weather -> Environment -> Renderer` 三层语义与 `Base Profile + Runtime Override = Resolved State` | 避免天气切换污染场景序列化数据，保留云雾编辑器独立调试能力。 |
| 2026-12-25 | `_snow_fraction` 定义为“降水中雪的比例”，并单独提供 `_snow_accumulation` 表示地表累积 | 自然支持雨夹雪，同时支持“雪停后地面仍有积雪”的独立控制。 |
| 2026-12-25 | 第一版使用可选 `_wind_override_weight` 混合到现有 `WindFieldSnapshot`，不新建第二套风场 | 仓库已有 `WindGlobalComponent` 与 `prev/cur` 积分相位供植被 MotionVector / 云移动消费，避免双权威。 |
| 2026-12-25 | 不新增平级 `WeatherGlobalComponent`，仅在 `EnvironmentComponent` 上增加 `_default_weather_preset` GUID | 避免与 `EnvironmentComponent` 争夺控制权，最小化组件与序列化改动面。 |
| 2026-12-25 | 将 Snow 渲染管线剥离到后续独立评估 | 当前先收敛天气系统本身；`VfxWorldCellProducer` 等渲染底座仍在活跃 GPU VFX ExecPlan 演进中。 |

## 9. Surprises & Discoveries

- **风场早已独立于 `EnvironmentComponent`**：`WindGlobalComponent` 是平级组件，`Scene::RefreshWindField` 已维护 `_cur_advection` / `_prev_advection` / `_cur_gust_phase` / `_prev_gust_phase`；因此天气覆写必须在积分前混合，否则切换天气会破坏植被 MotionVector 与云移动连续性。
- **雾与云参数宿主分散**：Hybrid Height Fog 与云区域参数位于 `EnvironmentComponent::_clouds`，而近距 Froxel 体积雾参数位于 `VolumetricFog` `RenderFeature` 的反射属性中。`WeatherBindings` 不能假定存在单个可写回的 `EnvironmentComponent`，必须在录制/更新期分别应用只读覆写。
- **`VfxWorldCellProducer` 为当前工作区未提交文件**：属于 `Doc/exec-plans/active/AiluEngine_GPU_VFX_ExecPlan/`，后续评估 Snow 飘雪粒子方案时应先确认其合入与维护归属。

## 10. Validation

- 设计阶段原始记录：仅完成设计与文档归档。M1–M3 后续实际实现及构建见 §11。
- 后续实现阶段遵循最小充分验证：
  - M1：`WeatherSystemSmoke` + `cmake --build --preset build-debug`
  - M2：序列化/兼容性测试、风相位连续性检查、零覆写回归检查 + `cmake --build --preset build-debug`
  - M3：Editor 实际交互与双主题 UI 检查 + `cmake --build --preset build-debug`
- 所有临时测试产物与日志统一写入 `F:\AiluEngine\TestArtifacts\<task>\`。

## 11. Outcomes

M1–M3 已完成，稳定架构见 `Doc/architecture/weather.md`。M4 不属于本轮，另立 ExecPlan。

### M1 implementation / validation (BoomBac)
- WeatherState、WeatherPreset/WeatherPresetDocument（反射 JSON）、WeatherController、WeatherBindings 及 4 个 engine://Weather/*.alasset 已新增；注册 AssetHandler 和无引用资产 extractor。
- Build-debug Engine 本体 exit 0；首次 Smoke 编译缺 Objects/Type.h，补 include 后第二次 Engine + WeatherSystemSmoke exit 0。实际 WeatherSystemSmoke PASS，覆盖默认、插值、暂停、权重、风向对置、NaN、累计、锁定、反射文档 roundtrip。
- 日志：F:\AiluEngine\TestArtifacts\AiluEngine_Weather_System_ExecPlan\M1\build-01.log / build-02.log / smoke.log；M2 将补真实 AssetSystem/Scene 预设加载。
- 当前未验收 GPU/Editor，不进入后续 Snow 渲染。
### M2 implementation / CPU gate (BoomBac)
- Scene 持有独立天气 runtime，copy 语义清空；Environment GUID/SceneEnvironmentComponentDocument/Prefab/依赖提取；每次 Update 或 LateUpdate 只推进一次，Refresh 不递增；天气风在积分前混合，Clear 恢复 base。
- Runtime snapshot 独立轻头文件，不含资产与反射；b2 按计划追加两 float4（保留已有字段 offset；C++尾部 14 float4 对齐），同步两个项目模板。因计划明确 b2，首轮 ShaderArtifact 依赖需重建，不额外引入公共字段。
- 环境 runtime scalar coverage 按权重覆盖，不修改作者 Region，Texture/Paint mode 的映射暂不覆写；VolumetricFog 对实际近距、Hybrid primary 参数应用只读权重，不修改 Feature 成员。 
- Debug build Engine + Editor + WeatherSystemSmoke + WindFieldSmoke 成功。首轮 Scene copy 构建失败已修；原 WindFieldSmoke 的旧大气吸收系数 4.4 与 HEAD 既有默认 SSA=.9、吸收=.444 不一致（非天气改动），只更新过时断言，增天气 wind A/B/prev-cur/双更新/序列化；重测实际两个 Smoke PASS。
- 日志：F:\AiluEngine\TestArtifacts\AiluEngine_Weather_System_ExecPlan\M2\build-01/02/03.log、WeatherSystemSmoke.log、WindFieldSmoke-02.log。M3 继续实际 Editor 场景/面板验收；未宣称 GPU 画质通过。
### M3 implementation / actual rendering gate (BoomBac)
- WeatherEditor Dock / Window → Weather；原生 B1 控件；可选 WeatherPreset 资产／默认、立即、自定义过渡；总覆写/云/雾/风/降水/温湿/雪积累/锁定/暂停；清除；新建独立 project://.alasset（不覆盖现有资产）。Environment Inspector 新增 Default Weather 资产槽。AiluHeadTool 正常生成反射。
- Build-debug Editor 最终 exit 0（M3/build-03.log），初次 build glob 重生成未链接新 TU，第二次 Widget 前置声明缺 include，均已修复。
- 真实 Editor 渲染验证暴露引擎内置资产目录注册需求：已将 4 个 preset 登记于 Engine/Res/assetdb.alasset。四组独立测试场景共用固定 camera、CP1 天气覆盖率画刷与基本光照，A=无天气，B=LightSnow，C=Blizzard，D=Clear。天气场仅控制现有云/雾/风，无降雪粒子。
- RTX5070 960×540 实际 RPC 完成；每组 Cloud native / FogAccum native / FogComposite native / ToneMapping PNG 4 帧，4组 scene_has_unsaved_edits=false；Cloud Compute mean(A/B/C/D) 0.917/0.828/0.830/0.918 ms，Fog Integration 0.0392/0.0387/0.0391/0.0389 ms，差异含内容变化、非独立 overhead。抽样32,400像素 RGB MAE(A→B/C/D) 27.063/26.519/0.335 每255。Clear 基准图近似恢复。RPC exit0；为避免长时测试 Editor 由脚本有界关闭，非自然退出。结果位于 F:\AiluEngine\TestArtifacts\AiluEngine_Weather_System_ExecPlan\M3\Run_weather；Weather_RealTime_ABCD.png；weather_visual_metrics.json。
- 最终修复面板根节点裁切、行高、滚动及控件同步；实际 Debug Editor rebuild exit 0（build-04-ui-layout.log / build-05-ui-root.log）。真实窗口 Dark/Light、LightSnow 应用、保存、清除均验收，非只看 GPU 对照。
### M3 actual UI acceptance
- 在独立窗口 Editor 的 `Menu → Window → Weather` 用真实鼠标操作；Light/Dark 面板可完整滚动，资产选择器列出四个内置预设。选择 `LightSnow` → `Apply immediately`：实际显示 master 1、T=-5℃、湿度 .85、降水率 .35、雪比例1、云覆盖 .85、风权重 .55；场景雾变化，Resolved State 的积雪量随时间 .21→.25（此阶段仅数值，未绘制雪）。
- 在测试项目（非用户正式工程）通过 `Save new preset` 实际创建 `Assets/NewWeather.alasset`：1106B，header 类型 `Ailu::WeatherPreset`，GUID `7bb4584a-8c3b-44b1-9285-fe8cd66f28ad`，JSON 回读温度、湿度、降水、雪比例、云/雾/风及 rates 与预期一致，资产选择器变 NewWeather；未覆盖任何现有资产。
- 点击 `Clear runtime override`，master/降水/雪/云/雾/风权重均归零，温湿回到非活动默认草稿（15℃/.5），原天空恢复；RPC 最终 scene_has_unsaved_edits=false，edit/structure revision 始终 2。4 张真实 MainWindowUI BackBuffer 抓帧全部 completed，无错误：`M3/Run_ui/{dark_window,light_window,applied_weather,after_interaction}`，证据 `ui_receipt.json`。RPC exit0；owned Editor 由测试脚本有界关闭。
- 未逐项进行 UI Undo、Pause 与 Custom transition 点击测试；其 controller 契约有 CPU Smoke，Environment GUID/旧场景兼容有 WindFieldSmoke；非 Vulkan/GPU Snow/真实地方气候验收。

**本阶段完成结论**：天气作为可选 Scene runtime 控制层工作；现有无天气场景保持旧行为；现有 Render 云/雾/风无额外天气 Pass；没有实现 GPU 雪花、积雪材质或世界遮蔽，也不将全局 `snow_accumulation` 数值冒充雪地外观。下一步须另立 M4 Snow 计划，按独立 GPU VFX 既有路径进行评估。