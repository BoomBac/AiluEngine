# M6 — Material, Lighting and Environment Feature Parity

## Goal

扩大 CPU profile 至 M0 记录的现有非 MNEE GPU 功能，确保资源访问层差异不会改变共享算法的物理结果。按下列子门禁逐项迁移，上一子项不通过不进入下一项；不增加现有 GPU 没有的高级材质模型。

## Implementation and sub-gates

### A. Material / texture

- 使用 CPU-readable asset snapshot/小型显式缓存，检查实际纹理 CPU backing、mip/格式、sampler address/filter、颜色空间、normal/roughness/metallic/transmission/emission 语义。共享 `CreatePathMaterial`/材质求值，`SamplePathTexture2D` 由 adapter 实现。GPU bindless handle 映射为 CPU asset reference/ID，不读取 GPU descriptor。
- 按 M0 GPU baseline 的实际 LOD/bias、sRGB decode、缺省 texture handle 语义进行比对。压缩格式若缺少解码能力，复用已有工具/asset loader；若不能获取数据，标不支持并阻塞完整 parity，不自动 GPU readback 或全局常驻。
- Gate A: 2x2/4x4 纹理 fixture + 实际基础材质，同 UV/LOD/sampler 得到符合预先数值容差的 linear samples；纹理/无纹理 emission、材质 parameters、缺资源拒绝，GPU 回归通过。

### B. Unified lights / environment

- 补齐 M0 确认的光源类型与 emissive geometry lookup，保持 `UnifiedLightData` / sampling table 语义、alias PMF、analytic hit vs surface emission、selection PMF、area-solid-angle Jacobian。CPU light cache 与 scene snapshot 同 revision。提取公共数学，CPU/GPU resource access 独立。
- `path_tracer_environment.hlsli` 中方向/face/UV/Jacobian/CDF/PDF/rotation/intensity 共享纯算法；GPU environment CDF kernel 保留调度，CPU 构建/读取同语义的 distribution。明确采样密度和分布归一化，不用 `PdfEnvironment` 的另一份公式。按 GPU texture convention 比对方向与环境 texel 采样。
- Gate B: 每类光源解析或数值 fixture、PMF 总和/选择频率、sample/eval PDF、finite light/emissive hit、环境常量/旋转/CDF 归一化、NEE on/off 无能量偏差；三端及原 GPU baseline 通过。

### C. BSDF / opacity / transmission / medium

- 迁移剩余已有 GPU 的 rough/smooth dielectric、玻璃 lobe sampling、Fresnel/refraction、sigma_a/Beer-Lambert、alpha coverage null event、shading normal 规则到共享算法；不另写 CPU 玻璃实现。alpha null 不计真实 scattering depth，保留原 MIS 状态；透明 shadow/双面规则与 GPU 当前支持一致，明确不属于增强任务。
- 对 CPU adapter 增加正确的 alpha/transparent query 或 hit continuation 语义（只需 M0 的现有行为）；不改 CPU BVH 核心来模拟资源特性。光线 origin offset 与介质衰减顺序保持现有契约。
- Gate C: 固定 sample 输入下 reflection/refraction/TIR、rough/delta PDF、Beer-Lambert 解析测试、coverage/null event、背面/法线、深度与 emissive/environment 终止测试；现有 Glass/ShadingNormal acceptance 和三端同场景 linear HDR 统计验收通过。

## Validation / Acceptance Criteria

- [ ] A、B、C 子门禁逐项通过并记录实际支持矩阵；非 MNEE 的 M0 现有功能在 CPU/DXR/Software GPU 同源实现中具备一致语义。
- [ ] 不支持的 texture/geometry/feature 明确错误；不可静默 fallback。若动态几何是 M0 GPU 能力，CPU 本计划仍为静态快照，功能矩阵清楚标出动态 scene 更新不在范围。
- [ ] M0 原 GPU features/variants 全部回归通过；M3/M4/M5 基础参考流程通过。

## Handoff

只有实际缺口记录清楚才进入 M7；高级 MNEE 不应为了易迁移而被禁用或删掉。
