# M6 — Material, Lighting and Environment Feature Parity

## Goal

扩大 CPU profile 至 M0 记录的现有非 MNEE GPU 功能，确保资源访问层差异不会改变共享算法的物理结果。按下列子门禁逐项迁移，上一子项不通过不进入下一项；不增加现有 GPU 没有的高级材质模型。

## Implementation and sub-gates

### A. Material / texture

- 使用 CPU-readable asset snapshot/小型显式缓存，检查实际纹理 CPU backing、mip/格式、sampler address/filter、颜色空间、normal/roughness/metallic/transmission/emission 语义。共享 `CreatePathMaterial`/材质求值，`SamplePathTexture2D` 由 adapter 实现。GPU bindless handle 映射为 CPU asset reference/ID，不读取 GPU descriptor。
- 按 M0 GPU baseline 的实际 LOD/bias、sRGB decode、缺省 texture handle 语义进行比对。压缩格式若缺少解码能力，复用已有工具/asset loader；若不能获取数据，标不支持并阻塞完整 parity，不自动 GPU readback 或全局常驻。
- Gate A: 2x2/4x4 纹理 fixture + 实际基础材质，同 UV/LOD/sampler 得到符合预先数值容差的 linear samples；纹理/无纹理 emission、材质 parameters、缺资源拒绝，GPU 回归通过。

#### Gate A implementation checkpoint (2026-11-26)

- `CpuTextureSnapshot.h`：CPU自有linear RGBA mip数组、显式LOD采样、point/bilinear/trilinear及repeat/clamp/mirror/border；
  native anisotropic和任意sRGB border精度未通过GPU门禁，profile明确拒绝；max anisotropy=1按既有normalization归一tri。
- `CpuTextureSnapshotAdapter.h/.cpp`：owner-thread读取真实上传backing，DirectXTex解码普通/BC颜色格式；按resolved format解码sRGB RGB，alpha保持线性。
  `Texture2D::TryGetCpuMipData`只暴露完整且已填充的只读mip span。缺mip、未知格式及非有限值事务失败，无GPU readback或全局缓存。
- `material_eval.hlsli`：单源`EvaluatePathMaterialSamples`，GPU `CreatePathMaterial`只负责资源采样与逻辑参数映射。
  CPU trace scene拥有全部texture数据；`EvaluateMaterial`在restored UV求值，接入path/irradiance表面散射和未登记表面的终止emission。
  GPU已登记triangle-light采用常量×贴图，表面材质采用贴图替代常量，两者不可混用。非零常量+emission贴图的CPU灯光登记在Gate A明确拒绝，
  留给Gate B迁移真实emitter lookup及其既有筛选；零常量+贴图保持未登记surface emission，与生产GPU的分类一致。
- `CpuTraceSceneProfile::kTexturedOpaque`为显式C++ opt-in；默认M2/M4提取入口保持原严格profile，不宣称Editor reference UI已经开放扩展能力。
  albedo/roughness/metallic/emission为实际GPU path消费的slots；normal/specular纹理在现有生产path未求值，本次不为CPU新增不同效果。
- 实际shader采样LOD为zero + manual view bias，再由hardware叠加native sampler MipLODBias；560项扩展探针已确认文档正确、旧oracle需修正。
- 预设容差（执行前固定）：CPU采样独立oracle `2e-5`，CPU材质 `4e-5`；GPU采样 `0.002`，GPU材质 `0.004`，均逐通道abs且必须finite。
  原生产HDR比较沿用现有脚本阈值，不因本阶段修改。byte-identical DXIL比较仅为编译程序证据，不能替代不同二进制时的实际GPU数值/图像验证。
- 新测试：`LightTransportMaterialSmoke`、`LightTransportTextureSnapshotSmoke`、`LightTransportMaterialGpuSmoke` / `LightTransportMaterialProbe.hlsl`。
  M1–M5八组CPU回归、完整Debug构建、21shader/consumer、strict package、29值Compute数学及三端896固定点样本已通过。
  实际GPU采样为369项支持范围通过、191项unsupported诊断，整体仍Fail；A未通过，B/C未开始。详见[m6-a-results.md](m6-a-results.md)。
- 独立证据根：`F:/AiluEngine/TestArtifacts/LightTransport_M6_20261126_01/`；基线为本轮开始的Git HEAD shader归档。

### B. Unified lights / environment

当前实施与验收细节：[m6-b-lighting-environment.md](m6-b-lighting-environment.md)。D35已明确放行Gate A的两项已知限制，不改写其原数值结果。

- 补齐 M0 确认的光源类型与 emissive geometry lookup，保持 `UnifiedLightData` / sampling table 语义、alias PMF、analytic hit vs surface emission、selection PMF、area-solid-angle Jacobian。CPU light cache 与 scene snapshot 同 revision。提取公共数学，CPU/GPU resource access 独立。
- `path_tracer_environment.hlsli` 中方向/face/UV/Jacobian/CDF/PDF/rotation/intensity 共享纯算法；GPU environment CDF kernel 保留调度，CPU 构建/读取同语义的 distribution。明确采样密度和分布归一化，不用 `PdfEnvironment` 的另一份公式。按 GPU texture convention 比对方向与环境 texel 采样。
- Gate B: 每类光源解析或数值 fixture、PMF 总和/选择频率、sample/eval PDF、finite light/emissive hit、环境常量/旋转/CDF 归一化、NEE on/off 无能量偏差；三端及原 GPU baseline 通过。

### C. BSDF / opacity / transmission / medium

当前实现与验收细节：[m6-c-bsdf-medium.md](m6-c-bsdf-medium.md)。D38已明确放行Gate B，LT-L003–005与原始失败/NotSupported保留。
本机实现与可运行验证已完成，结果见[m6-c-results.md](m6-c-results.md)；用户按D42放行C，LT-L006及DXR/完整场景验收作为已知限制保留。
M7按D43修订范围执行，不要求高级玻璃/MNEE的CPU支持；原测试事实不改为Pass。

- 迁移剩余已有 GPU 的 rough/smooth dielectric、玻璃 lobe sampling、Fresnel/refraction、sigma_a/Beer-Lambert、alpha coverage null event、shading normal 规则到共享算法；不另写 CPU 玻璃实现。alpha null 不计真实 scattering depth，保留原 MIS 状态；透明 shadow/双面规则与 GPU 当前支持一致，明确不属于增强任务。
- 对 CPU adapter 增加正确的 alpha/transparent query 或 hit continuation 语义（只需 M0 的现有行为）；不改 CPU BVH 核心来模拟资源特性。光线 origin offset 与介质衰减顺序保持现有契约。
- Gate C: 固定 sample 输入下 reflection/refraction/TIR、rough/delta PDF、Beer-Lambert 解析测试、coverage/null event、背面/法线、深度与 emissive/environment 终止测试；现有 Glass/ShadingNormal acceptance 和三端同场景 linear HDR 统计验收通过。

## Validation / Acceptance Criteria

- [ ] A、B、C 子门禁逐项通过并记录实际支持矩阵；非 MNEE 的 M0 现有功能在 CPU/DXR/Software GPU 同源实现中具备一致语义。
- [ ] 不支持的 texture/geometry/feature 明确错误；不可静默 fallback。若动态几何是 M0 GPU 能力，CPU 本计划仍为静态快照，功能矩阵清楚标出动态 scene 更新不在范围。
- [ ] M0 原 GPU features/variants 全部回归通过；M3/M4/M5 基础参考流程通过。

## Handoff

只有实际缺口记录清楚才进入 M7；高级 MNEE 不应为了易迁移而被禁用或删掉。
