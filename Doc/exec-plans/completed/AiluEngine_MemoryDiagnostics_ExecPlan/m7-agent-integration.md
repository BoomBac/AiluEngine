# M7 — Agent Workflow, Automation & Delivery

## Purpose / Scope

将已验证的能力交付为长期可用工具，使新的 Agent 不依赖原分析 Agent 的对话上下文。CLI 是唯一必需的全功能入口；通过现有 Editor Automation 提供低开销只读状态与按需业务清单。复杂 Memory Profiler GUI 非本期门禁，若确有需求仅做薄视图。

## Implementation

### T7.1 Agent-first documentation

在 `Tools/MemoryDiagnostics/README.md` 写实际经过验证的命令，不保留计划中未经实现的伪 CLI。说明首次环境检查、目标进程身份、普通采集、独立深度 run、历史 import、diff/top/reconcile/growth/report、benchmark、输出路径、权限、超时、工具版本、符号/离线使用、失败恢复。可提供一个短 `docs/agent-playbook.md`，控制在几屏内；若仓库已有 AGENTS.md 工具索引，只添加指向该指南的短链接，不重复长文档。

建议最终 Agent workflow：

1. `doctor --json` 确认能力；从用户授权的 PID/case 选择目标。
2. 先 L0/L1，读 `summary.md` 和 `memory.json`；不要默认升级到 L2/L3。
3. 选择主指标（驻留/提交/GPU）与最大 unknown，依据 rules 决定后续命令；若有相同证据，优先离线重算或 diff。
4. 明确征得授权后才执行影响目标进程/系统的深度采集；附实际采集模式及扰动，分开存档。
5. 输出归因、证据、置信度、限制、可选验证及优化建议。不得自行修改业务模块。需要修复则另立任务。

### T7.2 Editor Automation methods

复用 `EditorAutomationRegistry` 的 schema/version/read-only permissions 和 `EditorAutomationService` 主线程调度；不要新增 HTTP/RPC/MCP server 或绕开权限校验。建议以下最小方法（名称按仓库既有命名约定调整并记录）：

| 方法 | 内容 |
|---|---|
| `memory.status` | 低频 CPU/Allocator/GPU/pool summary，返回 freshness、scope、availability |
| `memory.inventory` | 按 domain/owner/type 分页，有限 limit，或导出受控诊断目录的文件索引 |
| `memory.snapshot` | 在 owner 安全点采集只读 DTO，返回 snapshot ID、采样区间、可用状态；不得在 handler 同步执行外部重型捕获 |

- 只读方法不能隐式启用 tracking、freeze、GPU idle 等改变行为的动作；需要文件写入时按现有权限策略限制路径到明确的 artifact root，拒绝任意路径穿越或覆盖用户文件。
- 长清单用分页/导出并注明 snapshot identity；不要每次请求重新生成不同样本的下一页。明确超时/取消/expired 处理，不保存无界快照。线程和 Fence 安全沿用 M4。
- L2/L3 命令仍由外部 CLI 按授权执行，Editor 不负责运行系统级命令；正常 Automation 缺失/禁用时，外部工具照常工作。

### T7.3 Optional thin UI（非门禁）

若现有 AllocatorDebugPanel 可容纳进程级 summary，允许新增只读 tab/链接或最小 Memory overview，直接消费同一份 DTO：Private Commit/WS、Allocator Requested/Reserved、DXGI local/non-local、Pool Used/Capacity、Top resource 和导出命令。现有 AllocatorDebugPanel 保留低层 Bin/Page 功能；不得引入第二套 sampling/analysis/ownership，不在 UI 中实现深度 ETW 或符号化。若实现需要大规模 UI 工作，记录 Known Follow-ups，直接省略。

### T7.4 Final delivery / cold-agent handoff

- 生成短 `VALIDATION.md` 或最终报告：支持矩阵、实际命令、M0–M6 验收索引、开销、已知限制、示例报告、未支持能力、故障恢复、配置/符号注意事项。所有功能按实际 PASS/FAIL/BLOCKED/NOT_RUN 区分。
- 用一个不依赖原始聊天的 clean Agent/test runner，从 README 出发运行 `doctor` → L1 capture/import → L2 heap（受支持且已授权）或现有证据 → diff/report。再对一个不同 case 完成诊断建议。以命令日志和 artifacts 证明，不以“Agent 应该会用”验收。
- 检查历史 evidence 索引仍可定位；若原 F: 路径不在新机器，导入说明明确如何传入自己的路径。所有本机硬编码移除（测试 fixture 例外必须为数据而非工具逻辑）。
- 最终源码变更限制在诊断工具及必要接口/测试；检查无临时抓取脚本污染根目录、无大 raw 入 Git、无隐藏默认配置变化。列出独立优化 follow-ups，不做实施。

## Validation / Acceptance Criteria

- [x] 使用实际 README，从干净环境/独立目录完成 L0/L1 与离线报告；工具缺失给出可行动错误，Agent 不依赖旧聊天或临时脚本绝对路径。
- [x] Automation 方法可 discover、schema 正确，返回机器可读数据并可定位 evidence；只读权限、参数校验、分页/容量/超时、路径安全、禁用/断连等负例通过。
- [x] 外部工具不依赖 Automation，Engine 不依赖 CLI；无重度诊断默认启用，既有 Editor Automation 与 allocator panel 回归通过。
- [x] 至少一个不同场景的端到端 Agent workflow 完成；输出可复算、可信度和下一步命令准确，未自动改引擎业务代码。
- [x] 全部必需 M0–M7 门禁通过，真实证据与最终报告对齐；optional UI 若未做不阻塞；仍有必需 BLOCKED/FAIL 不得宣称完成。

交付：稳定工具 README/agent playbook、Automation 接入、最终验证报告和示例；`progress.md` 的 Current Milestone 更新为 COMPLETE 仅在所有必需门禁通过后。记录真实未解决事项与建议后续优化任务。
