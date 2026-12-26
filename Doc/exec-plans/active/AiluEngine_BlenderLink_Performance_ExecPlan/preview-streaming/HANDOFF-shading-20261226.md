# Blender Link / Shot_01 外观修复交接（2026-12-26）

## Purpose / 当前状态

用户要求整理交接，**当前暂停实现、构建和验证**。本文件记录交接时实际源码与证据，不授权自动执行其中的命令。

待继续的用户目标：修复 The Shed 快速预览整体偏亮和墙面材质差异，分别确认显示变换、光照、UDIM 的影响，保持20s目标，最后用 Shot_01 同投影对照验证。

**结论：前一轮通道/UV/dust小步已验；本轮 Filmic/AO/UDIM/Sun 修复已有源码，但新版本尚无完整专项验收。分因素GPU对照因Automation字段缺失失败，整体外观和当前版本20s仍OPEN。**

## Scope / Non-goals

- 仍在 M4-P2 内，不进入 M5；当前细化计划为 [m2-shading-parity.md](m2-shading-parity.md)。
- 512px预览先可用，原图后台补齐；计时不等待原图。不做R8、通用节点编译、虚拟纹理或整个Blender渲染器。
- 不用降光能、换近似显示变换、关闭全部光照来掩盖源语义。不修改原blend/用户偏好/无关dirty work。

## Architecture Constraints / 工作约束

- 只允许 `cmake --build --preset build-debug`，可指定直接相关target；尽量批量改后集中编译。glTF此前用户已豁免，不重跑。
- 产物全部写 `F:/AiluEngine/TestArtifacts/<新任务目录>`；不要覆盖已有失败或使用checkout的TestArtifacts。
- 无雾来源应通过场景/视图范围表达，不能改全局VolumetricFog默认值影响其他场景；复用Environment帧快照/现有owner。
- 新反射字段正常codegen；不手改generated文件。不修改Engine/Ext。
- 用 `.agents/skills/ailu-blender-link-validation/SKILL.md` 和 `ailu-render-frame-validation/SKILL.md`；只运行自有隔离进程，备份/hash/恢复共享配置。
- 源码、构建、CPU、GPU数值、capture transport、视觉、性能是不同证据层级。不能把旧PASS扩大为新版本PASS。

## Baseline / 交接时版本边界

仓库：`C:/Users/BoomBac/OneDrive/AiluEngine`。

- 交接核对时间：2026-12-26 16:31之后，HEAD `15f8bf0d97edeae5c1370e6776d56f383a545fb9`。
- 本轮启动时HEAD是 `cc73183d`；期间仓库已有其他任务提交，不能把启动快照当当前版本。
- 相关已提交实现：`65516131 feat(blender-link): improve preview material routing and source synchronization`；`cee1be9a feat(postprocess): add reference Blender Filmic tone mapping`。
- 交接时仍有约155项dirty记录。LiveLink的两个dirty文件为 `LiveLinkSession.cpp`、`LiveLinkStaging.cpp`：四处 `FovH` 改 `VerticalFov`，属于当前相机API衔接，**保留，不回退**。其他dirty也保留，不reset/checkout/stash/clean。

当前磁盘二进制（只读核对，不代表本任务专项验收）：

| 文件 | SHA256 |
| --- | --- |
| `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe` | `D7D87A33A8EDB558499E334D5951D2DBBA95E64169755068680104337DAFF17F` |
| 同目录 `Engine_d.dll` | `7B14F251BED9EA9AC411799FE6C7F6CC4A5F667CDFBD8AE6469AF6B2E40C48CE` |
| `Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll` | `A56F862B1066380370939F4F5212BEC0808B651D5D104C8CD9999AEE682529D6` |

三者时间为12月26日15:19左右；本轮没有可关联这些二进制的Filmic/AO/UDIM专项构建与验收日志。不要用时间戳推断PASS。

源：`I:/Downloads/the_shed/the_shed.blend`；本次重新hash仍为
`fe6294a84839e2225f2d9702a05ff5bc4472ff78743daabbcc60a7a95761c6e1`。
Blender：`D:/blender5.0/blender.exe`；Python：`D:/blender5.0/5.0/python/bin/python.exe`。

## Target Outcome / 最后可靠验收基线

上一轮有效Engine：`F:/AiluEngine/TestArtifacts/SHP24-a01/s/scene_0`。
旧producer的同投影before：`SHP24-b02/s/scene_0`，由 `SHP24-b01` 原生记录重放。

- 旧版本 Debug、receiver174、表达式117、真实bpy producer38、Sampler GPU及五组数值分析通过。
- Shot_01真实材质/包/连续帧220项通过；大块悬浮白色实体颗粒消除，整体偏亮/墙面仍未通过。
- 当时二进制：Editor `04445FFE...`、Engine `95803EDF...`、Plugin `13D13029...`，**与当前26日版本不同**。
- `SHP24-t01`首次owner preview_ready **20.802427s（门槛FAIL）**；`SHP24-t02` **17.980918s（门槛PASS）**。
  均纹理失败0、待绑定0、原图待378未等待；新进程/installed-addon/gated/visible/timing-only/lightweight/preview-only，OS cache未控制。
- 不能选择性删首轮超时；不能将17.98s用于当前Filmic/AO/UDIM版本或声称稳定20s/最早GPU显示帧。
- 旧完整报告：`F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/visual-report.md`、`verification.json`。

有效Blender Eevee参考：`F:/AiluEngine/TestArtifacts/ShedShot01_Eevee_Resume04/shot01_eevee_engine_projection.png`。
实际1536×768、vertical FOV53.701626°；Engine ReverseProjectionX=true。FILE最大512，16个UDIM图像26tile保留原分辨率，源Filmic保留。
GPU纹理创建错误0、源/副本未保存且SHA不变；04才是有效参考，01/02/03失败全部保留。
相机输入：`F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/shot01-camera.json`。

## Progress / 已确认根因和当前源码

### 1. 显示变换：主要候选，尚未完成GPU贡献量验证

源为Filmic/sRGB/None/EV0/Gamma1。旧receiver拒绝Filmic后撤来源global PP；旧场景查询没有其他PP Volume，resolver返回 **None**，不是ACES。
因此来源HDR缺少正确显示变换，能够解释大量高光压缩/对比差异；但不能据此给出独立贡献比例或归因所有偏亮。

当前源码已具备：

- `EToneMappingMode::kFilmic=4`，保持旧枚举值；`UpsertSceneSettings`接受Filmic。
- `Engine/Res/Shaders/hlsl/PostProcess/filmic_blender.hlsli` 与 `ToneMappingPass`。
- `Engine/Res/Textures/Filmic/`：33³ POINT LUT扁平为1089×33 RGBA32F，四点tetrahedral；4096×2曲线LINEAR。
  log2 shaper/0.66归一化保持OCIO语义；输出encoded sRGB后RemoveSRGB返回display-linear，最终输出只编码一次。
- `Tools/GenerateBlenderFilmic.py`、`Test/Fixtures/Filmic/ocio_oracle.json`、`Test/AnalyzeBlenderFilmic.py`、扩展的ToneMappingSmoke及其analyzer。
- 来源/provenance/license在 `Engine/Res/Textures/Filmic/README.md`、`provenance.json`、`LICENSE.txt`；不需要运行时OCIO DLL。

固定oracle可用不等于GPU通过；继续时先检查测试和实际资产绑定。不要直接重生成LUT或接受新golden。

### 2. 光照与雾：能量未证实错误，Sun半角已改，默认雾待处理

- 源Sun energy50；3个AREA各117.81，normalize/use_shadow为true；World两简单分支均 `goegap_1k.hdr`、strength8、rotation约-4.8。
- SUN→W/m²、AREA→W再按面积换算当前未发现错误证据；**不要随意降能量**。
- 旧SUN导出取shadow_soft_size=.125，而引擎消费度半角；来源全角5°应半角2.5°。当前 `light_sync.SunAngularRadiusDegrees()` 已正确转换并校验范围；专项结果仍需查证/补齐。
- 来源World.Volume未连，源材质无volume；Engine内建VolumetricFog却可默认运行。当时源码density=.1/distance50，需复核当前并独立A/B。
- **来源无雾的场景范围override尚未落地**：交接搜索scene_sync、receiver、EnvironmentComponent/RuntimeData未见use_default_fog契约。不要改全局雾默认值或只在测试中关feature后宣称修复。

### 3. 墙面：砖墙不是UDIM；木板丢颜色乘法；真实多tile在屋顶/木条

- `ph_shed_brick`、`brick_wall_001.001` 使用普通FILE，diffuse/rough/normal源→stage SHA一致；active/render都是UVMap，wire/实际UV均 `[1.5,2,0,-1]`。
- 旧actual Albedo共用有效sRGB纹理、GPU ready/current snapshot、无checker fallback，源稀疏样本没有黑色。**砖墙大黑块/灰色的完整GPU成因仍未定位，不能归咎首tile。**
- `shed_boards_wood` 源BaseColor=`diffuse * ARM.R`，旧preview只保留diff。当前源码已有严格 `base_color_multiply_roughness_r`、能力握手和shader `_AlbedoMultiplyRoughnessR`，复用roughness原采样R乘RGB，不改alpha，不当成仅影响间接光的AO。
- 新flag追加在标准CB末尾，D3D对齐预计由256变512。**当前SamplerSmoke仍有uv_block/channel_block==256断言，需审查并更新有意义的布局/default/GPU测试；不要只跳过失败。** 专项AO/旧peer/畸形wire等测试尚未找到完整新证据。
- 真实多tile为roof_metal和planks_wood；CPU所查面均未跨整数tile边界。roof1002有500/2040面，planks1002/1003合1722/2137面。
- 当前 `preview_udim.py` + mesh_sync/object_sync/dirty_tracker 已有分tile material/submesh alias：原tile路径、UV整数偏移、稳定UUID、单1001保留原GUID/slot；生成prototype/static merge也有hook。
  不拼atlas/PNG、不烘焙；跨界/缺tile等应明确拒绝。**真实alias导出、缓存/增量/退回Full及新增tile文件的耗时尚未充分验收；诊断预计约9个新增使用源，最终以原生导出计数为准。**

## Validation / 明确保留的失败

独立对照尝试：`F:/AiluEngine/TestArtifacts/SHD24-d01/s/scene_0`，总状态 **FAIL**。

```text
Capture driver exited 1
Diagnostic property is not inspectable:
Ailu.ECS.PostprocessVolumeComponent._is_global
```

`capture/shading_result.json` 的stages为空，未取得None/ACES/AgX、Sun/IBL/Fog独立变更的有效结果。
原geometry/final有捕获文件，但不能把它们算作上述因果A/B完成。`restored=true`，runner共享恢复失败0，owned_processes_exited=true，Editor exit0/NodeCapture exit1。

现有 `Test/BlenderLinkValidation/shed_shading_variants.mjs` 经主capture driver的
`AILU_BLENDER_SHADING_VARIANTS=1` hook调用。它尝试创建临时最高priority PP Volume、逐项切换、Undo和feature恢复；
`ComponentDescriptorAdapter`只公开显式字段，当前PP `_is_global`/priority/tone字段缺相应可检查接口。
**先完善正确的typed Automation字段或受控诊断接口，再继续；不要放宽检查、硬写未知属性或吞掉异常。**

## Relevant Files / 证据索引

- `F:/AiluEngine/TestArtifacts/ShedDisplayLighting_20261224_01/`：source_probe.json、world_branches.json、OCIO原始导出/数值oracle/provenance。CPU源检查未渲染、源SHA不变。
- `F:/AiluEngine/TestArtifacts/ShedUdimDiagnosis_20261224_01/`：diagnosis.md、source-udim.json、evaluated-udim.json、tile-content-samples.json及只读诊断脚本。
- `F:/AiluEngine/TestArtifacts/ShedShading_20261224_01/diagnostic-run.log`：失败启动命令外层结果。
- `F:/AiluEngine/TestArtifacts/SHD24-d01/s/scene_0/`：完整失败、shading_initial/shading_result、相机恢复、实际特性/源灯属性。
- [性能工程笔记](../../../../performance/2026/2026-12-24-blender-preview-material-routing.md)：旧轮收益与后续机制/待验证项分开保留。

## Decision Log / 部署边界

当前发行ZIP仍为旧版：`Tools/Blender/dist/ailu_live_link.zip`，SHA
`e22e503f61df90310b389c8e92c75b46074df1cea83803807234a3bcf07bf278`。

安装目录：`C:/Users/BoomBac/AppData/Roaming/Blender Foundation/Blender/5.0/scripts/addons/ailu_live_link`。
源码26个.py、安装25个.py；当前差异：connection、dirty_tracker、light_sync、material_sync、mesh_sync、object_sync、protocol不同，preview_udim.py缺失。
**继续时验证新源码后，需重新打包/备份/更新安装副本；只重编DLL不会更新用户Blender插件。** 不修改偏好；核对source/ZIP/installed逐文件SHA。
旧安装完整备份在 `F:/AiluEngine/TestArtifacts/ShedPreviewFix_20261216_02/installed-addon-before.zip`，不要覆盖。

## Current Milestone / Next Step

恢复后按顺序收尾，不重新大范围探索：

1. 核对最新HEAD/dirty/实际进程/二进制；当前无活跃子代理，旧agent名称不能当ownership锁。交接时未发现Editor/Blender/SamplerSmoke进程；以后必须重新检查，不能据此关闭用户进程。
2. 先修Automation PP可检查字段，取得显示/光照/默认雾独立A/B；明确当前effective PP与feature，而非只看源设置。
3. 审查/补完现有Filmic、AO、UDIM、Sun实现及必要回归；尤其CB断言、别名slot与prototype/merge一致、dirty/cache/源tile变化。为无雾来源落正确场景范围设置。
4. 集中build-debug，直接相关目标为Editor、AiluBlenderLiveLink、ToneMappingSmoke、SamplerSmoke、BlenderLiveLinkReuseSmoke。
   先最小CPU检查再GPU smoke；`ToneMappingSmoke.exe <fresh F目录>` 后用 `Test/AnalyzeToneMappingSmoke.py <目录>`，CPU固定LUT检查为 `Test/AnalyzeBlenderFilmic.py`。
5. 部署新ZIP/安装副本，保留偏好/source/hash和版本能力错误；不省略installed-addon验证。
6. 当前版本独立timing-only/lightweight/preview-only测试；另一次完整原生录制+Shot_01 GBuffer/Final对照。不混入捕获/依赖复制IO计时，不等后台原图；新tile源数应实报，不要求仍恰好378。
7. 三图报告包含有效Eevee、Engine GBuffer base color、Engine final；每组至少3实际连续帧，验证投影/尺寸/selector/session/restore。
   当前Camera已有VerticalFov迁移，确认fov参数仍为垂直含义；普通SceneView需要ReverseProjectionX=true。不能机械复用旧Horizontal描述或将镜像图当同视角。
8. 更新本小步、progress和性能笔记，分别报告完成、失败、未验证；完整M4/稳定20s/持久化不自动放行。

## Known Follow-ups / Blockers / Outcomes

- 技术阻塞：PP诊断字段缺失；砖墙黑块完整GPU路径未明；无雾来源override未实现；当前部署落后源码；现有专项测试/证据不足。
- 子代理此前因额度耗尽未完成收尾，交接时已无可管理的活跃agent。恢复可按AGENTS.md允许重新分工；共享GPU/桌面串行、CPU任务可并行，统一root构建。
- 用户当前只要求文档；本轮未执行新构建、修复、部署或测试，未修改原源/用户偏好，未保存测试场景。

## Resume Protocol / 可复制继续提示词

只查看交接状态（不执行）：

```text
阅读 Doc/exec-plans/active/AiluEngine_BlenderLink_Performance_ExecPlan/preview-streaming/HANDOFF-shading-20261226.md，
核对当前源码/部署/证据差异，只汇报状态，不改代码、不构建、不启动Editor或Blender。
```

明确授权继续原任务：

```text
阅读 Doc/exec-plans/active/AiluEngine_BlenderLink_Performance_ExecPlan/preview-streaming/HANDOFF-shading-20261226.md，
以及该目录README、progress最后记录和m2-shading-parity.md，继续修复The Shed快速预览整体偏亮和墙面差异。
先收尾PP诊断接口并分离显示变换、光照/雾、UDIM影响；审查已落地Filmic/AO/UDIM/Sun代码与当前Camera API，
保留所有dirty work和失败证据，集中build-debug，不重跑glTF、不做R8。
验证后更新Blender已安装插件，保持场景和偏好；独立测20s预览，原图后台补齐，最后用Shot_01同投影重新对照。
分别报告构建/CPU/GPU/视觉/性能，未通过不扩成完整M4 PASS。可以开子代理，但GPU和构建由主代理统一协调。
```
