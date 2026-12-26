# Weather / Environment runtime override

## Ownership and data flow

天气是 Scene 的可选运行时控制层，不是第二个 Environment 或第二套 WindField。`EnvironmentComponent::_default_weather_preset` 存储 WeatherPreset 资产 GUID；旧场景缺字段时默认空。资产引用参与 Scene/Prefab 序列化和依赖收集，场景不保存实时插值状态。`engine://Weather/{Clear,Overcast,LightSnow,Blizzard}.alasset` 为内置资产并登记到引擎 AssetDB。`WeatherPreset` 采用反射 `WeatherPresetDocument` codec 和 `WeatherPresetHandler`；普通项目也可新建此类型。

```text
WeatherPreset / WeatherEditor manual state
          → WeatherController (Scene-owned, owner-thread)
          → WeatherRuntimeSnapshot (plain data)
          ├─→ Scene::RefreshWindField → existing WindFieldSnapshot
          ├─→ EnvironmentSystem: resolved scalar cloud coverage
          └─→ SceneRenderPreparation → SceneRenderData / scene b2
                                      → VolumetricFog recording local settings
```

Scene 懒创建 controller；Scene copy/PIE 和 Reset 重新初始化，不共享 runtime。Active Environment 与 EnvironmentSystem 使用相同选择逻辑；默认 preset GUID 变动才 load/apply。Scene 更新路径仅在 `RefreshWindField(advance=true, dt)` 推进 controller，render preparation 不推进时间；不同视图消费同一 scene snapshot。Scene 持有共享引用是为隐藏定义/适配现有 Scene copy，不意味着共享逻辑状态。

## State contract

`WeatherState` 是反射/可编辑状态：℃、相对湿度、归一化降水、雪比例、归一化积雪量、目标云覆盖/雾密度/风、各子系统控制权重、总权重。`WeatherBindings::Sanitize` 清理 NaN、非法方向和非物理负量；`Interpolate` 采用标量混合及稳定单位方向插值（反向风也不会归零）。`WeatherController` 管理 from/target、smoothstep 过渡、暂停、清除、独立积累/融化及手动锁定。雪比例 * 降水率 表示雪降水强度；积雪量是独立历史值，不随当前降水直接归零。

`WeatherRuntimeSnapshot` 在独立轻头文件中，无资产/反射依赖；各有效权重 = 总权重 × 分项权重，降水和积雪按 master 缩放；没有实际覆写时为全零快照，旧渲染分支不变。编辑器草稿的 inactive 温湿默认值不代表 GPU 收到活跃天气。

## Renderer contract

- Wind：混合控制方向、速度、gust 后进入现有积分器，继续使用 previous/current 相位。清除时保留连续相位，不写回 `WindGlobalComponent`。
- Cloud：Environment runtime 提取阶段将基础 scalar coverage 与目标 coverage 按有效 cloud weight 混合；不修改原 `CloudRegion`、字段反射或已绘制地图。Texture/Paint mode 的覆写保留为后续扩展（不强制改贴图或重解释覆盖率）。
- Fog：`VolumetricFog` 在录制时混合局部 base density 和 Hybrid primary 参数，不写回 RenderFeature 属性。原功能启用状态/分布及大气不由天气选择器暗中重置。
- `SceneRenderPreparation` 将 runtime snapshot 复制给 per-scene render data，在 CBufferPerSceneData (`b2`) 的既有字段之后追加 `_WeatherPrecipitation`（有效降水/雪比例/有效积雪/master）和 `_WeatherEnvironment`（目标云覆盖/目标雾密度/温度/湿度）；CPU 末尾 padding 使 CBV size 仍为 256B 对齐。需同步 Engine/Res/ProjTemplate 两个 ShaderInterop 副本。没有额外 GPU Weather Pass；M1–M3 不实现飘雪/GBuffer 积雪。

## Editor and extensibility

`WeatherEditor`（Menu→Window→Weather）驱动 runtime controller，支持 preset、过渡、实时预览暂停、覆写、恢复基准、资产另存，主题沿用 UI design system。Base WeatherPreset 通过 Environment Inspector 设置（场景编辑/Undo），runtime 调整不产生场景 dirty。资产另存只创建新的 URI，不覆盖旧资产。

后续雪/雨等模块应以 `WeatherRuntimeSnapshot` / b2 和既有 VFX producer 为输入，独立承担渲染与空间遮蔽的生命周期；不要在 WeatherController 加 GPU dispatch 或扩展 Scene/Environment 大型头文件依赖。当前天气是全局控制，没有局地微气候、世界格子、雪厚度 atlas、空气密度物理求解或独立风场。空间天气图和积雪持久化须独立定契约。

## Source index / checks

- `Engine/Inc/Weather/{WeatherTypes,WeatherRuntimeSnapshot,WeatherPreset,WeatherController,WeatherBindings}.h`；`Engine/Src/Weather/` 对应实现。
- `Engine/Src/Scene/Scene.cpp`: `GetWeatherController`, `GetWeatherSnapshot`, `RefreshWindField`；`Engine/Inc/Scene/Scene.h`: `WeatherSceneState`。
- `Engine/Inc/Scene/Components/EnvironmentComponents.h`，`Engine/Inc/Assets/Documents/SceneDocuments.h`，`Engine/Src/Scene/{EntitySerializer,PrefabSystem}.cpp`，`Engine/Src/Assets/{AssetHandlers,AssetReferences,PrefabAsset}.cpp`。
- `Engine/Src/Render/{Environment,SceneRenderPreparation}.cpp`，`Engine/Src/Render/Features/VolumetricFog.cpp`；`Engine/Inc/Render/{RenderingData,ShaderInterop}.h`。
- `Editor/Src/Widgets/WeatherEditor.cpp`，`Editor/Src/Inspector/ComponentEditors/EnvironmentComponentEditor.cpp`。
- `Test/WeatherSystemSmoke.cpp`、`Test/WindFieldSmoke.cpp` 检查 CPU 契约、旧场景、风相位、序列化；实际独立 Editor 运行时 A/B 和双主题面板验证见 weather ExecPlan。
## Falling snow / precipitation exposure (after M1–M3)

The snowfall consumer now uses the effective weather snapshot and existing wind snapshot to drive the shared GPU VFX world-cell path. Weather does not own a second particle pool or dispatch graph. Stable world-space cells are generated once per prepared scene/domain, with nearby views sharing a domain; at most four distant domains. View rendering uses the retained world-cell data and per-view fade. Zero effective snowfall skips new resources and generation/draw. The existing weather panel precipitation, snow fraction and wind controls drive the consumer; runtime test preset automation does not save authored scene changes.

`SnowPrecipitationExposure` is a 256x256 R32F world-Y field plus depth raster, 64m XZ extent with 8m snapped world anchor, using opaque static mesh geometry. Empty/outside is open, point lookup rejects particles below highest surface and fades contact. The cache signature compares actual intersecting opaque mesh identity/revision and world matrix, not per-frame edit versions. Ordinary wind/weather change does not force rerasterization. This is vertical visibility, not trajectory collision, inclined entry into overhangs, multi-level accumulation, or skinned/transparent material collision. Accumulated snow remains a separate future consumer.


### Snowfall appearance (world-cell renderer)

WeatherState/preset owns density multiplier (default 1, 0..16), flake size in metres
(default .022, .005..06), terminal fall speed m/s (default 1.2, .1..5), and flutter
amplitude in metres (default .12, 0..0.5). Weather bindings sanitize, interpolate and
copy these values to the scene snapshot; existing preset JSON missing the fields
keeps the initialized defaults. The snapshot already applied master weight to
precipitation. Target layers = effective precipitation * snow fraction * multiplier;
nominal density = target layers * 32 / 27 particles/m³, before visibility and occlusion.
WeatherEditor exposes size/flutter in mm/cm without changing stored SI units.
Saving a new preset includes these reflected fields.

Immutable 32-slot layers preserve the world ID/hash when density changes. Dispatch
ceil(target) layers; a partial layer fades continuously while lower full layers remain
unchanged. Buffers retain high-water capacity. Weather-specific domains have a
524288 candidate quota, at most four domains; generic world-cell VFX retains 65536.
Single-view fade remains 12m; shared domain caps 17m for <=256 slots and 13m for >256.
The scene clock integrates vertical terminal displacement in double precision at
fixed ticks; speed edits affect future motion instead of jumping existing world
positions. Generic world-cell constant-speed tick*speed remains unchanged. Global
wind translation is unchanged; optional 3D flake tumbling (default off) uses the
WeatherState/Snapshot flag and dedicated snow kernel/atlas draw pass. Same
80-byte transient world-cell buffer is explicitly interpreted as snow-only
orientation data: q.xyz in age/lifetime/angular velocity slots, canonical
nonnegative q.w reconstructed; old billboard roll and stable seed/serial/slot
are unchanged. Generic VFX/WorldCell paths retain their original ABI meanings.
The compute writes true world orientation from stable cell/slot IDs and periodic
scene time. Mean wind speed is translation only; existing scene advection/fall
remain authoritative. Scene-local critically damped envelope smooths authored
flutter, gust strength and turbulence, shared gust phase drives a fixed periodic
lattice-space disturbance. Analytic velocity matches its displacement derivative.
This bounded perturbation is not a full fluid/aerodynamic solution. Its amplitude
does not exceed existing culling bounds. For <=2px nominal projected diameter
use exact camera-facing billboard, >=8px real world-space double-sided Quad;
between, smooth convex vertex morph, no alpha compensation or frame randomness.
Mode changes discretely at preset completion; panel toggle is explicit.
No persistent per-particle or per-view state. Natural 1024x1024 16-style Atlas
and nine authored mips retain stable seed selection in both modes. Appearance
does not modify accumulation rates.

### Snowflake lighting (default enabled)

WeatherState and WeatherRuntimeSnapshot own reflected bool _snowflake_lighting (default true, including old preset JSON).
Transitions keep the source discrete lighting mode until completion, like tumbling.
WeatherEditor / Snowfall Appearance / Snowflake lighting edits the draft and runtime override; saved preset
contains the setting. weather.get_state reports the resolved flag for diagnostics.

Only scene snowfall's natural-atlas drawable opts into independent light scattering. Its center evaluates
the actual directional, point and spot lights, range/cone attenuation, existing shadow maps, global SH9
and designated solar transmittance. The normalized dual HG (.85 HG(.7)+.15 HG(-.35)) is an
approximation, not a measured snow crystal phase. The sky SH cosine convolution is undone per band before
applying the phase moments; local spatial ambient occlusion is not available and is not fabricated.
Current height-fog local light attenuation and planar upward sun attenuation are included; planetary medium
to sun and per-flake shadow certification remain future validation. The reserved VFX material scalar
carries lit-only resource capability flags, with no particle ABI change. No separate render pass or RT.

Disabling Snowflake lighting retains atlas/alpha, motion and view-medium composition; no direct/shadow/SH
resource reads are declared by its snow draw. Both quality paths select the actual view medium:
M4 needs atmosphere L/T, legacy fog needs fog accumulation, clear needs neither. The premultiplied
result is alpha * (flakeRGB*T + L) * preExposure exactly once. The legacy ordinary VFX path is unchanged:
its all-medium-resources condition and unexposed L composition are separately tracked defects.
No experimental snow veil or snow accumulation renderer is introduced by this setting.
