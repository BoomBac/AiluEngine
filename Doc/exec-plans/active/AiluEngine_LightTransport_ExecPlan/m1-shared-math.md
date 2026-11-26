# M1 — Shared C++ / HLSL Math

## Goal

建立单一源码的数学与采样层，切断其对 GPU 资源声明的依赖；现有 GPU 路径保持原行为。不引入 CPU 场景求交或新 Feature。

## Implementation

### File boundaries

以 M0 的构建结果为准，建议最小逻辑分组 `TransportCompat.h`, `TransportTypes.h`, `Sampling.h`, `BSDF.h`, `LightMath.h`，可合并小文件。不要将算法加进 `ShaderInterop.h`。共享文件只保存可移植类型/算法，GPU 入口和已有 `.hlsli` 以 include/薄 wrapper 使用；C++ 同一物理文件。若包装 include 需要在打包阶段复制文件，复制是构建产物，禁止维护两份源文件。

- 首先迁移 `RandomCtx` 中与屏幕无关的 RNG state/update、PCG、ONB、cosine hemisphere、基础 PDF、PowerHeuristic；保持原 GPU `InitSeed(pixel,frame,bounce)` wrapper 的行为。新 Surfel 使用显式 `(stable_id, sample_index, seed)`，不依赖像素。确认 uint32 wrap、随机浮点区间；如旧行为偶尔产生 1，单独记录，不在迁移中静默改 RNG。
- 迁移 GGX/VNDF、Fresnel、BSDF evaluate/sample 及必要的 `brdf.hlsli` 纯函数。若高级玻璃公式与其他资源耦合，保持原 GPU 实现并标待 M6；迁移已覆盖部分不能保留平行公式。
- `rt_common.hlsli` 拆出算法 `Material`, `TraceContext`, `LightSample` 等必要值类型；debug/cbuffer/ShaderFeatureInterop 保留在 GPU 端。`path_tracer_common.hlsli` 解除纯类型对 `path_tracer_bindings.hlsli` 的隐式依赖。逐个迁移 include，避免破坏其他消费者。
- 共享数学中使用显式构造、分量语义明确的运算，必要时 `LT_INOUT(T)`, `LT_OUT(T)`, `LT_INLINE` 和有限的 intrinsic 适配；C++ `namespace` 内部使用类型别名，私有宏在 include 链结束后清理。GPU-only annotation 留在 wrapper。不要依赖 HLSL swizzle 或 `(T)0` C++ 等价性；初始化每个必要字段。
- 将光源纯数学（距离/角度衰减、PDF、area/solid-angle 变换）与 Buffer/Texture access 分开。光源资源访问/完整 path loop 暂留现有 GPU 后端，后续 M3/M5 迁移；不进行 Shader binding 改造。

### Unit-test contract

固定输入用例写成独立 fixture，而不是从同一算法自动生成全部期望值。RNG 整数完全一致；半球样本单位长度与法线点积合法；解析 PDF（如 cosine/π）、Fresnel、MIS 互补性、有限/零边界检查。BSDF 随机输入固定，核对 direction、pdf、weight 与 lobes。对离散分支阈值附近单独分类，不将浮点容差放大掩盖问题。

初始数值容差建议 `abs <= 1e-6 + 1e-4 * max(abs(ref), abs(actual))`，方向可比较 dot/角度，奇异极值另设明确阈值；在 M0/M1 根据数据类型与既有 baseline 固定。不能为了某个错误结果提高容差。

## Validation / Acceptance Criteria

- [x] C++ 与 HLSL 编译同一物理算法文件，纯数学不包含 GPU binding、RHI/RDG；确认实际 shader package 能找到共享头。
- [x] CPU/Compute 数值 harness 通过 RNG、ONB、cosine/PDF、MIS、已迁移 BSDF/光源数学测试，包含 grazing 与零/极值案例。
- [x] DXR 与 Compute 既有 variants 和其他消费者离线编译 21/21 通过；GPU 图像/硬件 DXR 按用户 D12 明确豁免，未验证。
- [x] 列出已迁移及待迁移函数、旧 wrapper、依赖变化、CPU/HLSL 构建日志。不存在同一能力的双份有效数学实现。

2026-11-26 独立验收：Passed with explicit waiver。实现清单、未迁移范围、初次失败与最终命令见 [m1-results.md](m1-results.md)。

## Handoff

提交共享数学模块的入口、feature 支持范围、测试命令；M2 使用其 types/math 但不反向依赖 GPU 文件。
