# M4 实时远距空气光接入（2026-12-22）

## 范围
本地主干 master / cc73183d 工作树增量实现。现有云密度、Shape/Detail、CloudMain、Hero 默认 96/高配 192 步、太阳自阴影与 128² Solar Atlas 保持原状。未合入 D 项 Lambert 地表诊断及提升采样的实验。原项目场景和资产均未修改。

## 使用
Environment → Volumetric Cloud Regions → Cloud Airlight:
- M4 Distant Atmosphere: 默认 Off，按场景开启；仅程序天空、透视相机。
- M4 Air Cloud Shadows: 默认 On，只影响远距大气的太阳直射项。
- M4 Surface Cloud Shadows: 默认 On，独立控制延迟地表云影；不修改近景 Fog 的行为。
- M4 Mie Scale: 6（D 参考值，范围 0–12）。
- M4 Mie SSA: 0.9（范围 0.01–0.99）。
旧 Distance/Density/Height Falloff/Anisotropy 控制近景 Froxel 保持原有语义。

## 实现
- Mie 参数变化重算 Transmittance、MultiScatter、SkyView LUT，匹配远距积分介质；关闭时回到原 Mie 系数。
- 现有 Solar Atlas 128²，光照按世界位置、有效 receiver shell 和图集范围查询；仅 direct scattering 乘太阳可见性。
- 每视口复用 96×54×64 RGBA32F L/T 两张前缀体积（10.125 MiB），125m 近距离积分、64 个远距二次分布采样区间。
- 保留主干近景 Fog Composite，统一合成读取已雾化的背景，按 bg = Lnear + Tnear * B 去掉已积分 Lnear 后应用远距透射。Sky 统一积分到大气边界。Cloud 使用 opacity-weighted 射线距离。发布到原物理颜色附件，不重定向早期生产者。
- 明确 HDRI、不绘制天空、无云、资源未就绪的旧路径回退。现有近景雾、PBR 不被替换。

## 验收
CY017669 GTX1050 DX12 Debug（内置 GPU Profiler ON），完整 Engine/Editor 单次构建通过；10 个 DXC entry point 验证通过（已有 PI 重定义警告）。10,000 个 CPU 合成公式随机 fixture 对照通过。768×432 GameView 与 SceneView 原生抓帧：
- 山谷同一实际相机 M4 Off/On：Off 只走旧 Cloud Compose；On 记录 M4Unified_Compose/Publish；Fog Composite 两者均执行。山谷中心/侧坡显示亮度差约 10.84 → 50.98。
- SharedCloudTransmittance_Backlight M4 On：两视口非黑，M4 pass 执行。
- Backlight 无云：两视口非黑，无 M4 cloud pass，旧 Froxel Fog Composite 正常执行。
- 早先 D 单视口 1.69ms 为诊断版实测；新主干本次 GPU 面板 rolling times 混合视口，不用于单视口耗时比较。
- 真实原始场景 SHA256 验收前后相同；本地未提交、未推远端。

## 仍需验证
运行时面板变化的热切换（嵌套 _clouds 路径未在自动化属性服务暴露，已通过序列化场景 On/Off 测试）、透明物件的远距介质、极端相机高度、低太阳角和自定义程序天空背景图片。当前只接入 D 的物理远距空气传输，不保证复刻 D 的诊断地表或消除原有云采样条纹。
