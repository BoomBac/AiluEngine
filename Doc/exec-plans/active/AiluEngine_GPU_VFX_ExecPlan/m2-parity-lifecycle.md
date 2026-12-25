# M2 — Same-Asset Parity & Lifecycle

> 状态：Pending。前置：[M1](m1-minimal-gpu-emitter.md) Gate 通过。

## Objective

补齐常用 VFX 模块与完整运行时生命周期，让同资产在 `local`/`world`、多形状、曲线/渐变、多视口与编辑/热更/重载场景下具备可靠语义和异步诊断能力。

## Deliverables

1. **模拟模块补齐**：
   - `local` / `world` 空间：Local 下 state 保留局部，draw 时变换到世界并把 `LossyScale()` 传入 draw constant，遵循 `VfxSimulator.cpp:986–988`（`width *= max(|sx|, |sz|)`、`height *= |sy|`）。
   - Shapes：补充 `sphere`、`circle`、`cone`（样本统计分布验证，而非仅目测）。
   - 曲线与颜色：线性 `size_over_lifetime`、`color_over_lifetime` gradient 经 structured buffer / LUT 下发（不塞入 1024B compute CB）。
   - 参数 snapshot（typed public parameters 的 GPU 常量化与提交时机）。
   - Seed override（Component 级覆盖）。
2. **Renderer 扩展**：
   - `stretched_billboard`（与 CPU `kVfxStretchSeconds`/`kVfxMaxStretchExtension` 约定一致）。
   - `flipbook`（normalized age、row-major、half-texel inset 与 `vfx_particle.hlsl` 一致）。
3. **视图与生命周期覆盖**：
   - `SceneView` / `GameView` / `Preview` / `Capture` 全通路验证。
   - Asset / Scene clone、Undo/Redo、streaming、热更（asset revision/hot reload 冻结旧 native snapshot 直到 fence；StopAndClear/Restart/capacity change/reload 生成新 epoch）。
   - Device removal 清理 GPU 资源并从 seed/tick plan 重建（不承诺恢复全部历史）。
   - CPU-only headless 环境仍可加载/验证 GPU 资产但不分配资源。
4. **异步统计、Drain 与诊断 UI**：
   - 低频小 readback staging + 真实 fence（例如每 30/60 ticks，debug 或 drain 时主动），**禁止在 Update/Inspector 每帧 WaitGPU**。
   - StopEmitting finish 以 no-emission + completed `aliveCount == 0` 判定，stale generation 丢弃。
   - Telemetry：每 emitter scene/generation、requested/scheduled/submitted/completed tick/stale age、capacity/alive/free/spawnRequest/accepted/drop/death/invalid、visible/args count per view、bytes+resident、CPU submit/upload、GPU pass ms、fallback reason、asset/shader revisions、lifecycle events；RenderGraph debugger 标记 pass。
5. **编辑器模板与 schema 正式更新**：
   - 同步更新支持模块表、模板、提示与 Automation `vfx.describe`/`vfx.validate`。

## Gate

- 旧 CPU 包 roundtrip 不变 + 新 GPU capability 矩阵完整。
- 确定性/重播 query 的 `tick == completed`。
- 30/60/120 FPS（未触发 max-step drop）与双 view 一致；相机移动、FOV、分辨率互不改变粒子位置/生存。
- Asset hot reload 与场景卸载（含 `ReleaseSceneGpuVfx`）无 stale GPU resource、无显存泄漏（fence 完成后回落）。
- M1 性能不出现超出噪声范围的退化。
