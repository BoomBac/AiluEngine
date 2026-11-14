# M5 — 遮挡感知重建与细节保留

## Purpose / Entry

M4 原要求 Passed；2026-11-12 用户明确放行进入 M5，entry gate 为 WAIVED_BY_USER，M4 技术状态仍为 Partial。验证并修复薄墙、相邻表面与拐角漏光，减少用大范围平滑换稳定性的依赖。
几何距离/法线相似不等于点与接收位置之间可见；不能预先把未测试的漏光风险当作已确认结果。

## Relevant Files

surfel_query.hlsli::SampleSurfelCascade / SampleSurfelField、Compute/surfel_gather.hlsl、surfel_visibility*.hlsli / Compute/surfel_visibility_bounds.hlsl、surfel_placement.hlsl::InheritSurfelLighting、surfel_common.hlsli、gi_ray_lighting.hlsli。
按需查看 CommonPasses.cpp 的真实 RG read/bind 声明，保护其中既有无关改动。

## Implementation

1. 建立薄隔墙、平行近邻面、L 形转角、凹槽、不同颜色相邻面与小遮挡板夹具；先量化 source/receiver 的照度误差与 leak 区域。
2. 选择证据支持的最小策略：surface identity/topology 兼容、有限可见性验证、缓存遮挡信息或边缘感知权重。
   不直接给每个 pixel×surfel 增加无限 ray query；先冻结候选和可见性查询预算，并测量开销。
3. 修正查询和继承两个入口，避免照度在 donor 阶段已经穿墙后再由 gather 平滑扩散。
   identity 可用于阻止错误混合，但不能让同一连续表面跨 submesh/实体边界出现不必要的接缝。
4. 将采样置信度与物理可见性分离。低密度不直接变暗；实际不可见不能靠归一化补亮。零支持时应安全退化。
5. 在动态数据有效性与有界查询前提下，逐步减小对固定宽滤波的依赖；调整核/半径必须同时更新 query bounds。
6. 与独立 ray visibility / 高样本参考对照，在 native HDR 中比较，保持曝光与 direct/environment 分量一致。

## Validation / Acceptance Criteria

- 全遮挡接收区：扣除 GI-off 的 direct/environment 基线后，漏光均值 ≤无阻挡控制区对应 GI 均值的 2%，P99 ≤5%。
  控制区必须有有效信号；不能以接近零的分母或暗曝光得到 PASS。
- 间接阴影/颜色边界的对比度达到匹配高样本参考的 ≥80%，边缘宽度与误差曲线一起记录，不能只比较平均亮度。
- 同一连续表面跨实例/submesh 边界无新增可见接缝；薄墙正反面、负缩放和 grazing angle 场景分别验证。
- 有限预算下无 NaN/Inf、无不声明的 RT/RG 访问；把可见性预算耗尽标为降级结果并检查其图像，不隐式绕过判断。
- M0 静态门槛、M1 动态点有效性、M2 响应、M3 预算和 M4 首次暴露仍通过。
- 相关最小验证、shader、Debug 构建、配对 capture 和实际图像检查通过；保留具体未支持材质类型。

## Exit

写明 visibility 表示、继承限制、密度/可见性独立性、成本预算和剩余近似。只有遮挡与细节同时达标才 M5 Passed。

## Current Milestone / Progress

2026-11-14：**Passed，限定冻结gate与有界退化范围**。M4 entry WAIVED_BY_USER；M6 NotStarted。
主证据：`F:/AiluEngine/TestArtifacts/surfel_reliability/m5/repair_20261112_01/`。
原失败：`m5/20261112_01/`；独立诊断：`m5/diagnosis_20261112_01/`，全部保留。

## Implementation outcome / Architecture Constraints

- finite-light source segment修复保留；Surfel/DDGI共用，PathTracer独立实现未改。
- `Surfel Visibility Bounds`从当前GPU indexed Float3位置/transform构造保守二叉bounds。仅完整negative traversal证明clear；每support最多64节点，intersect/work exhausted为unknown。非canonical layout/无效handle/非finite位置不出clear证书。
- compute gather保留全部certified或独立ray验证支持；无top8重建截断。primary/fallback共用每pixel16次RT segment上限；预算耗尽拒绝并计数。RGBAHalf照度/valid资源仅属于当前graph，deferred显式读取；legacy nongraph GI关闭并走原fallback。
- 连续C1局部guide固定世界带宽1.5base；所有certified guide参与，最多8个unknown guide共享上述RT预算且缓存结果。active history1024..4096与effective guide count8..16控制3%范围核（absolute floor0.001）；不对不足的局部信息强行锐化。
- 未成熟宽几何场用纯几何权重；实际retained history512..1024后平滑恢复原非inherited maturity权重，inherited为1。history scalar不贡献照度、不证明visibility；guide selection仅按几何，不做随SPP切换的硬top-k。原空间核/query bounds/梯度拟合与资产参数不变。
- donor最多检查4个owner/generation/normal/plane/history兼容候选，只有segment验证后才继承。其上限是每candidate4次，不是每成功birth4次。
- AS更新在claim前录制且每graphics frame最多一次，scene lifetime切换重置guard。RG声明GPUScene/位置/索引/AS/BLAS或software scene读，临时bounds归graph；统计readback只捕获shared state，不捕获feature裸指针。
- GPU结构仍为geometry96 / lighting80 / candidate72 / hit32 bytes；无reflection/serialization schema变更。私有验证probe不进入生产shader。

## Decision Log / Surprises & Discoveries

详见progress D088–D108。原prototype完整HDR2.852039%/5.096542% FAIL；CPU同池replay证明硬top8 + 低SPP变化与maturity rank会放大波动，原AB/BA windows又混入120帧时间差。
宽支持v1修复HDR但board28.5178%细节FAIL；8-guide median又在原M0失稳。连续radius-dependent guide、宽拟合残差gate、低history门槛均留下失败证据。
最终v12采用固定世界带宽、连续有效支持/足够active history及场级maturity confidence，未改变任何验收阈值。v9 frozen-GI oracle的2048×24 point records在128 capture中逐bit不变，两路HDR均0%；该控制不能覆盖生产时间窗口的FAIL。

旧PCH导致完整Editor构建失败：F盘build tree中2026-11-06的单个Engine PCH已备份并重建，匹配Editor/Engine/hosts后完整build-debug通过，未改动另一任务UI源码。
最终匹配Engine DLL SHA：`7a0026e88c996336815e292da8cf30c0070e341dad4767a02b79e2eca9f96367`，完整binary/source manifests位于artifact；旧pre-PCH证据不转移。

## Validation

| Gate | Final v12 evidence | Result / scope |
| --- | --- | --- |
| Shader / build | 46 DXC含DDGI两分支；标准build-debug；Engine SHA 7a0026e88c996336... | PASS；匹配cohort，非GBV/Release证明 |
| M0静态/运动 | 三轮768x384、各800连续帧；同位median 0.905383、max 0.970092；motion worst 0.220464 / median RMS 0.076263；dark0 | PASS，原门槛/ROI/曝光 |
| M0同帧细节 | 六姿态12项minimum 99.7133% | PASS，原95%门槛 |
| 遮挡/颜色/退化 | 13 native；parallel/partition/groove/backface steady及揭露前120帧漏光0；color纯红；off/negative为0 | PASS；negative为EXPECTED_DEGRADATION |
| 独立参考 | corner 95.4492%, board 101.3144%, grazing min 81.3817%；512²/1024² convergence≤0.5% | PASS，原≥80%；误差/profile/边缘宽度保留 |
| 连续面/instance/submesh | 对称8pixel条带最大新增jump 0.03622% | PASS，原1% |
| 生产完整HDR双视图 | 0.529842% / 0.335382%，32帧/order/camera | PASS，原1%，不是order-only归因 |
| 冻结顺序控制 | 2048x24点记录128捕获逐bit相同；两路HDR0%；非emissive接收区GI有效 | PASS，私有冻结oracle，非生产pause API |
| M1/M2历史 | M1 13项；1687 opaque anchors / 844 independent room points保留 | PASS；独立probe与实际退出码 |
| M2动态响应 | sun 29 / sky 32 reference ticks达90%；object对重建池参考误差 3.5577%（描述值）；shader恢复完成 | PASS，原≤60tick，非实测60FPS性能 |
| M3预算/M4首次暴露 | updates≤256/rays≤1024；turn 1.9966s=96.2158%；blocker 1.9904s=96.3135% | PASS，wall time，原≥95%/2s；不覆盖M4原120Hz FAIL |
| 图像检查 | 已检查真实PNG/原始HDR/profile/接缝/颜色；corner ROI外有条带降级，计数及contact保留 | 限定检查完成；不宣称全图无伪影 |

## Known Follow-ups / Limits

仅不透明标准材质与现有owned surface约束下的限定夹具。负缩放沿用M1 invalid-owner/GI不可用策略，是EXPECTED_DEGRADATION，不是mirrored quality支持。
自定义/不支持的position布局只走有界unknown fallback；复杂primitive AABB可能使证书保守、耗尽ray预算并丢弃贡献。必须保留计数和实际图像，不等同所有生产mesh已认证。
实际corner图在冻结ROI之外可见条带退化；完整contact、query dropped计数和profile已保留，不能宣称全图无伪影。
GPU费用为Debug/具体resolution与场景测量；bounds build尚未独立计时。不能将ray预算有限或InfoQueue0写成120 Hz性能达标；M4原120 Hz FAIL与user waiver继续保留。

## Blockers / Next Step / Outcomes / Resume Protocol

M5原门槛及指定回归全部闭合，按限定夹具与已检查的有界退化范围Passed。完整证据见progress最终表与artifact report.md / final12-acceptance.json；失败实验不追认。两个隔离项目已恢复production shader，所有任务进程已结束，不保存用户scene/layout。
本轮停在M5 gate；M4技术状态Partial及原120Hz失败保留，M6 NotStarted。后续继续读取README/progress与M6文件，整个计划仍保留active。
