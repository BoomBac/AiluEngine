# AiluEngine RHI 全面重构 — Progress / Resume State

> **状态**：PLANNED（仅方案，尚未实施） · **源码基线**：2026-10-31 上传快照 · **当前阶段**：M0

## Current Milestone

- Milestone：`M0 — Baseline + P0 Pool Correctness`。
- Current Subtask：`T0.1`，先在实际仓库验证构建、测试及变更基线；随后复现 `Hasher<BufferDesc>`/Pool 问题。
- Current HEAD/Branch：未取得实时工作树，执行者填写。
- Status：`TODO`。无 Windows DX12 环境时编译/运行状态设为 `BLOCKED`。

## Progress

| Milestone | Status | Gate / 证据 | Commit |
|---|---|---|---|
| M0 Baseline + Hash/Pool | TODO | `BASE-*`、常量碰撞测试 | — |
| M1 Descriptor lifetime | TODO | `DESC-*` | — |
| M2 Barrier correctness | TODO | `ST*` | — |
| M3 State lifetime / submit | TODO | `LIFE-*` | — |
| M4 Packet safety | TODO | `CMD-*` | — |
| M5 Common types / format | TODO | `FMT-*` | — |
| M6 Sampler | TODO | `SMP-*` | — |
| M7 Texture | TODO | `TEX-*` | — |
| M8 Buffer | TODO | `BUF-*` | — |
| M9 View | TODO | `VIEW-*` | — |
| M10 Binding | TODO | `BIND-*` | — |
| M11 Pipeline | TODO | `PSO-*` | — |
| M12 Commands / sync | TODO | `SYNC-*` | — |
| M13 Device / context | TODO | `DEV-*` / 原 `BND-*` | — |
| M14 RG & assets | TODO | `RG-*` | — |
| M15 Closure | TODO | `FINAL-*` | — |

## Current Milestone Checklist

- [ ] 确认 HEAD、Windows SDK、DXC、编译配置和启动命令。
- [ ] 选取 DX12 Validation、RenderGraph/Compute/Editor Golden Scene，采集基线。
- [ ] 对 `BufferDesc` Hash 失败先行测试。
- [ ] 对资源池强制 Hash 冲突补二次 Key Equality。
- [ ] Buffer/Texture 不同资源规格池复用验证。
- [ ] 编译+运行+最小测试证据完整，方可设置 M0 PASSED。

## Decision Log

| ID | 日期 | 决策 | 原因 |
|---|---|---|---|
| D001 | 2026-10-31 | 按 16 个顺序 Milestone 拆分，旧 M0–M4 安全前置 | 大规模修改下仍需阶段可回归 |
| D002 | 2026-10-31 | 公共 `Ailu::RHI` 类型平台无关，DX12 映射在后端 | 防止新接口重演 DX12 倾向 |
| D003 | 2026-10-31 | 当前只是静态检查，不声称测试通过 | 缺少执行环境证据 |

## Surprises & Discoveries

- `Render/AlgFormat.h` 包含 DXGI 并定义转换；DX12 后端之外不得继承此布局。
- `SamplerDesc` 在 `Texture.h` 而非独立类型文件；Material、DescriptorManager、反射文件受影响。
- `Render::ETextureUsage` 已被 Material 使用，`RHI::ETextureUsage` 应有独立语义，不可全局文本替换。

## Validation

| 日期/阶段 | 命令/机器 | 结果 | Log/截图/CSV | 判定 |
|---|---|---|---|---|
| 未执行 | 未运行 | — | — | PENDING |

## Blockers

- 尚未在用户 Windows 开发机执行源代码编译、D3D12 Debug Layer 或 GPU 压测。

## Next Step

读取 `m0-baseline-tests.md`，落实 P0 补充 Gate。**不要提前启动 M5**。

## Known Follow-ups

- Vulkan 后端、完全通用的内存绑定/别名、Enhanced Barrier 优化目前都不阻塞本轮。

## Outcomes

尚无完成记录。运行后的每阶段填写具体构建结果、测试失败与修复、性能变化、代码减少量、未解决事项。

## Resume Protocol

每次只读 `README.md`、`progress.md`、当前里程碑和其链接的契约文件；按 Current Subtask 的下一条执行。阶段未 PASS 不进入下一阶段。更新当前 HEAD、变更文件、测试命令及结果、Next Step，不重复审阅其他阶段。
