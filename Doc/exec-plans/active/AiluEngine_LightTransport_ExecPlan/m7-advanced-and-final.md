# M7 — MNEE and Final Architecture Audit

## Goal

完成已存在的高级 MNEE 光传输算法共享与三端最终验证。M0 若确认 MNEE 不存在/不在当前 checkout，记录证据并将本阶段缩为最终审计，不新增算法。

## Implementation

1. `path_tracer_manifold.hlsli` 现有 manifold triangle/vertex/path、约束求解、Jacobian、light PDF 与 MIS；提取可移植的固定大小数组、矩阵/线性系统、有限值检查和数学。C++/HLSL 矩阵访问、行列约定及 pivot 逻辑必须用独立 fixture 验证；禁止构建通用 shader emulation 层。资源相关的 `LoadPathTriangle`, `TracePathSegment`, light load 使用 adapter，保持 stable triangle ID 与世界位置。
2. 保持 M0 的 MNEE 支持范围、solver limits、seed tracing/visibility、event PDF、介质和 MIS 策略；只迁移不增强。将 M5 的 GPU-only advanced hook 改为共享算法 + profile gating，避免永久复制分支。CPU 若无法支持所需纹理/材质/triangle lookup，明确 blocker，不静默退化或关掉 GPU MNEE。
3. 建立 MNEE 固定输入 solver/constraint/transport numerical tests，使用 M0 既有 glass/caustic 场景作统计回归。检查有限值、退化失败路径、有效路径贡献、MIS 组合与 MNEE 开/关配置。相同场景和 feature 必须三端可重复，而非仅画面看起来类似。
4. 审计共享库：无 Renderer/RDG/RHI 依赖、无重复有效算法、无 GPU binding 进入纯数学、CPU scene 无 GPU 资源/跨帧 mutable 引用；清理临时迁移 wrapper（仅无其他调用者时），保留必要 compatibility wrappers。检查 shader packaging、文件依赖范围、宏泄漏、测试目标与资源释放。
5. 汇总能力矩阵和用户操作文档：CPU headless 单点 trace、CPU Surfel fill、GPU 两后端参考积分、支持场景/材质/光源、失败行为、如何新增共享算法与后端 adapter；包含实际命令、测试 artifacts 和已知 follow-ups。

## Validation / Acceptance Criteria

- [ ] MNEE 现有能力三端同源，数值 solver 测试与三端统计场景通过；若不支持或无法验证，标明 blocker/部分完成，不能称完整 parity。
- [ ] M0 GPU 所有现有 variants 和回归、M1 数学、M2 几何、M3 解析/统计积分、M4 Editor reference fill、M5 三端对比、M6 feature tests 全部通过。每个 Not Run/Fail 均保留并解释，不隐藏。
- [ ] 依赖边界、CPU 无 GPU 运行、资源生命周期、稳定 ID、GPU ABI、实际打包、编译日志和源码唯一性审计通过。
- [ ] 最终 `progress.md` Outcomes 写明 M4 可用交付、三端实际支持能力、验证证据、残余限制、后续研究（不自动创建额外任务）。

## Completion

仅当全部 scope 验收通过或用户明确接受书面范围变更才标 Complete。不要把“静态 opaque 对等”写成“完整 CPU Path Tracer 已支持所有 GPU 特性”。最终 CPU 版本是参考算法基础设施，而非高性能实时 CPU renderer。
