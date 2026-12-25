# M4-P2：Shot_01 显示、光照与墙面一致性

## Purpose / Scope

用户于 2026-12-24 授权继续修整体偏亮及墙面材质差异，分别确认显示变换、光照、UDIM 的影响，保持快速预览 20s 目标，最后用 Shot_01 同投影复验。

## Non-goals

不做 R8、通用节点编译器、虚拟纹理或完整 Blender 渲染器；不修改原 blend、用户偏好或无关 dirty work。不以关闭所有光照、调低能量或更换显示变换近似来掩盖源语义。

## Architecture Constraints

复用现有 Volume/ToneMapping、Environment 帧快照、Material/资产发布及有界纹理准备设施；不增加隐式全局状态。源场景无雾应以场景范围表达，不能改其他场景的全局 feature 默认值。
UDIM 必须有实际 tile/UV 证明，保留原文件与现有 512px 准备/原图后台升级；缺 tile/跨界情况明确报告。新增公共反射字段由正常 build/codegen 生成，保留旧资产默认值与 enum 数值。

## Baseline

- 当前 HEAD cc73183d，已有大量其他 subsystem dirty work。
- 源 I:/Downloads/the_shed/the_shed.blend，SHA fe6294a8 开头。
- 当前有效 Engine 基线 SHP24-a01/s/scene_0，Eevee 参考 ShedShot01_Eevee_Resume04；相机 JSON 在 ShedPreviewFix_20261216_02。
- 实际投影 1536×768、vertical FOV53.701626、ReverseProjectionX=true。
- 最近同条件 owner preview_ready20.802427 /17.980918s，纹理失败0/待绑定0，原图378项未等待。不是稳定20s保证或最早GPU显示帧。

## Target Outcome

用分因素对照确认偏亮、墙面的主因；精确保留受支持的源显示/材质/UDIM语义。原生快速预览不退化为大量 bake 或额外整图物化，重新报告 20s 结果及完整视觉边界。

## Relevant Files

LiveLinkSession/Control/ReuseCache，Blender scene_sync/light_sync/material_sync/mesh_sync，ToneMappingPass/PostprocessSettings、Environment/VolumetricFog、standard_lit_common，既有 native runner/capture driver。

## Milestones / Current Milestone

当前仍为 M4-P2 内一个指定修复小步：先做 attribution 对照，再集中修复/构建，最后独立纯计时与 Shot_01 图像验收。不进入 M5。

## Progress

- [x] 核对当前源码、旧图、源场景与原二进制。
- [x] CPU 源/实际绑定诊断：两砖墙是 FILE，源图/wire/实际纹理一致；真实多 tile 在屋顶/木条。
- [x] 精确 Filmic OCIO oracle 可用；源无 volume，Engine 默认 VolumetricFog 仍可运行，需独立测量。
- [ ] 同投影显示/太阳/环境/雾独立对照。
- [ ] 批量实施与最小充分验证。
- [ ] build-debug、安装副本、原生纯计时与最终同投影对照。

## Decision Log

- 复用本机 Blender 5.0 OCIO 的固定 Filmic 数据及 log/tetrahedral/curve 运算，避免运行时新增 OCIO DLL 或简单套 AgX。
- 木板源 `diffuse * ARM.R` 的颜色乘法确被丢弃；优先运行时复用已有 ARM 采样，不把它替换成只影响间接光的 AO。
- 多 tile 无跨界面可采用 material/submesh alias 直接引用原 tile，先验证缓存/增量契约；不为 FILE 砖墙盲目增加 UDIM atlas。

## Surprises & Discoveries

Filmic unsupported 后并非回退 ACES：当前场景没有全局 PP Volume，resolver 返回 None。源无雾不代表 Engine 内建 VolumetricFog 关闭。
Sun 导出 radius 当前取 shadow_soft_size，而消费的是度半角；源5°全角应为2.5°，不是.125°。能量暂未发现单位映射错误，不随意降能量。

## Validation

源码/CPU、Debug构建、GPU数值、捕获运输、图像分析与实际视觉分别报告。对照一次只变一个因素，记录实际 properties、features、相机/连续帧、原始 HDR 和最终图。
最小测试覆盖精确 Filmic oracle、缺 tile/边界/别名一致性、材质默认与复用/旧资产、无新增大图/bake，以及源/偏好/共享配置恢复。glTF 不重跑。

## Known Follow-ups / Blockers

完整 Blender closure/光传输不保证逐像素一致；稳定20s、首显示像素与完整M4持久化仍需各自证据。当前无用户信息阻塞；GPU由root串行使用，子代理只做CPU。

## Outcomes

执行中；不能将 CPU 节点证明或旧截图当本轮修复验收。

## Resume Protocol

读 preview-streaming README、progress 最后记录及本文件，先确认 agent ownership 和 GPU/进程状态。核对实际二进制/安装模块/SHA，继续未完成 gate，保留全部失败产物与用户 dirty work。
