# M2 — 安全与性能诊断

## 实现步骤
1. 检查现有认证中间件、Host/Origin 校验、JSON/stateless 配置、请求体限制（目标 64 KiB）、并发限制（目标 8）、超时和自动关闭机制（目标 30 分钟）。仅补齐缺失项。Token 使用 secrets 生成至少 256 bit，恒定时间比较；覆盖 POST/GET/DELETE 等 MCP 路径请求，未认证返回 401，不进入工具执行。避免记录 Header、完整异常请求或 payload。
2. 本地测试无 Token、错误 Token、正确 Token、旧 Token（轮换后）、超大请求、并发上限；确认未认证请求未执行工具。检查启动/停止仅操作本项目进程。
3. 获得用户授权后启动临时隧道，重复认证负向测试与四工具正向测试；Dot 侧独立验证，记录 HTTP 状态和协议结果。结束后关闭并撤销凭据。
4. 编写 benchmark.py，使用 monotonic/perf_counter 计时，分离初始化、工具发现、工具调用及服务端函数耗时。每种模式预热 3 次、正式至少 30 次；同一 payload、同一服务版本，记录网络环境和时间。失败单独统计，不剔除长尾；P95 使用 nearest-rank 并注明算法。

## 性能矩阵
- Windows → localhost MCP：冷启动与复用 session。
- Windows → 公网 MCP：冷启动与复用 session。
- Dot → 公网 HTTPS：可选受认证的轻量诊断路径或等价 HTTP 探测，明确不等同 MCP。
- Dot → 公网 MCP：每次重建 client/session、复用 HTTP client（SDK 支持时）、复用 MCP session。
- Dot 并发 1/2/4/8：仅无副作用工具，记录吞吐及单次延迟；不要超过服务端限制。
- 批量：可增加受限只读 benchmark 工具，比较 N 次 ping 与一次 N 项批量（上限 32），不得引入任意工具执行器；完成后可移除。

记录平均、中位、P95、最大、成功率、吞吐、初始化耗时及服务端执行耗时。分层差值只是估计，不声称精确网络归因。若 SDK 不支持独立复用模式，记录限制而非修改 SDK。

## Acceptance Criteria
- 本地及公网缺失/错误/撤销 Token 均被拒绝，工具未执行；正确 Token 四项通过。
- 请求大小、并发、超时、停止机制有测试证据；无凭据泄漏。
- Dot 真实 MCP 基准至少 30 次串行有效样本，正常模式成功率 100%；若失败先排查并复测，保留原始失败数据。
- 输出可复现 benchmark 报告、原始脱敏数据、瓶颈分析和推荐连接模式；不强制承诺任意延迟下降幅度。
- 隧道关闭、Token 撤销，progress.md 更新后进入 M3。
