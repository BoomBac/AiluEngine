# M2 安全与性能诊断报告

日期：2026-12-17（本机 UTC+08:00）

## 1. 环境与范围

- 本地服务：Windows 11，Python 3.14.7，MCP SDK 2.3.0，`Local MCP Test 0.1.0`，协议 `2025-11-25`
- 本地 MCP Endpoint：`http://127.0.0.1:8765/mcp`（仅 127.0.0.1）
- 公网隧道：Cloudflare Quick Tunnel，cloudflared `2026.12.1`，`--protocol http2`，30 分钟 auto-stop
- 服务配置：Bearer Token 认证覆盖所有 MCP HTTP 方法；`json_response=True`、`stateless_http=True`；64 KiB 请求体限制；并发上限 8；请求超时 30 秒
- 安全约束：普通用户权限；不开放入站端口；Token 用 `secrets.token_urlsafe(32)` 每次启动生成、`hmac.compare_digest` 恒定时间比较、仅通过运行时环境变量传给服务、ACL 仅当前用户；测试结束隧道已关闭、Token 已撤销
- 未实现可选的批量 benchmark 工具，保持四个无副作用测试工具；Dot 端无凭据持久化

## 2. 安全验证结果

### 本地

报告：`reports/m2-local-security.json`（命令：`.\.venv\Scripts\python.exe tests\m2_security_test.py --live-timeout`）

- POST/GET/DELETE 缺失、错误、畸形 Token：全部 HTTP 401；`logs/server.log` 行数不变，未进入工具执行
- 正确 Token：`initialize` HTTP 200，`Content-Type: application/json`，无 `mcp-session-id`（无状态）
- 70 KiB 请求：HTTP 413（服务端限制 64 KiB）
- 现场占满 8 个未完成请求后，第 9 个请求返回 HTTP 503；释放后恢复 HTTP 200
- 现场慢请求：HTTP 504，耗时 30.00 秒
- 非法 `echo` 参数未把 payload 写入日志；日志中未发现 Token
- Token 轮换：旧 Token HTTP 401 且无工具执行日志，新 Token HTTP 200
- `start.ps1` 在 8765 端口被无关监听进程占用时拒绝启动且未杀该进程；`stop.ps1` 遇到伪造的无关 watchdog PID 时跳过并保留该进程，同时停止本项目服务、删除状态和 Token 文件
- 重复 `stop.ps1` 为安全 no-op；30 分钟 auto-stop 仅对匹配 `run_id` 生效
- Token 文件 ACL：仅当前用户 1 条 ACE，无继承

### 公网

报告：`reports/m2-public-security.json`、`reports/m2-public-revoked-token.json`；Dot 私有结果的脱敏性复核未发现 Token/Authorization/Bearer 字符串。

- 公网 Endpoint：`https://wires-alike-firefox-sentence.trycloudflare.com/mcp`（HTTPS Quick Tunnel）
- 缺失/错误/畸形 Token 的 POST/GET/DELETE：全部 HTTP 401，工具日志无新增，未执行工具
- 70 KiB 请求：HTTP 413；正确 Token：HTTP 200 JSON 无状态 `initialize`（协议 2025-11-25）及四工具正向测试、10/10 连续调用通过
- 公网 Token 轮换（同一个公网 Endpoint）：`reports/m2-public-revoked-token.json` 记录旧 Token 轮换前 200、轮换后旧 Token 调用 `tools/call ping` 返回 401 且 `server.log` 行数不变（1322 -> 1322），新 Token 200；Token 文件 ACL 仍仅当前用户
- 网络说明：本机路由器 DNS 对新建 Quick Tunnel 的 A 记录出现 NXDOMAIN 负缓存，因此 Windows 侧公网 benchmark/检查临时使用仅监听回环的 CONNECT 代理直接连接 Cloudflare edge IP（TLS 仍为端到端）；`start.ps1` 已改为先用 DoH 确认 A 记录再探测本机 DNS。`m2-public-security.json` 中 `dns_addresses`/TLS 字段因该本机 DNS 限制为空/错误，不代表远端 HTTPS 失败；随后所有公网 HTTP/MCP 请求均经 HTTPS 验证通过。
- 最终状态：旧隧道已关闭，`runtime\state.json` 与 `runtime\auth_token.txt` 删除，8765 端口关闭，无本项目遗留进程，Token 已撤销

## 3. 性能基准结果

原始脱敏数据与报告：
- 本地：`reports/m2-benchmark-local.json` / `reports/m2-benchmark-local.md`
- Windows 公网：`reports/m2-benchmark-public.json` / `reports/m2-benchmark-public.md`
- Dot 公网：`reports/m2-benchmark-dot.json` / `reports/m2-benchmark-dot.md`
- 保留的失败原始数据：`reports/m2-benchmark-public-failed-run.json`、`reports/m2-benchmark-public-failed-run.md`、`reports/m2-benchmark-dot-failed-run.json`

计时全部使用客户端 `time.perf_counter()`；每种模式预热 3 次、正式 30 次；P95 为 nearest-rank `sorted[ceil(0.95*n)-1]`；失败计数不剔除；服务端耗时来自 `logs\server.log` 的 middleware `duration_ms`（含 SDK 调度与工具处理）。

### Windows → localhost

| 模式 | 成功 | 总耗时均值/中位/P95 (ms) | 关键阶段均值 (ms) | 服务端 ping 均值 (ms) |
|---|---:|---|---|---:|
| cold | 30/30 | 10.246 / 10.102 / 10.770 | init 3.343, discovery 3.652, call 2.957 | 0.310 |
| reused-http | 30/30 | 9.276 / 9.222 / 10.711 | init 2.114, discovery 3.922, call 3.036 | 0.326 |
| reused-session | 30/30 | 1.933 / 1.886 / 2.441 (call) | 一次性 setup：initialize 3.336, discovery 3.912 | 0.229 |
| http-probe | 30/30 | 1.384 / 1.319 / 1.791 | - | - |
| concurrency 1/2/4/8 | 全部 30/30 | 见 `m2-benchmark-local.md`；吞吐约 489–690 req/s | - | 0.23–1.65 |

### Windows → 公网（HTTP/2 Quick Tunnel）

| 模式 | 成功 | 总耗时均值/中位/P95 (ms) | 关键阶段均值 (ms) | 服务端 ping 均值 (ms) |
|---|---:|---|---|---:|
| cold | 30/30 | 5723.121 / 5648.416 / 8609.588 | init 1821.445, discovery 3009.180, call 892.075 | 0.359 |
| reused-session | 30/30 | 882.483 / 643.809 / 1960.933 (call) | 一次性 setup：initialize 2040.275, discovery 2857.895 | 0.361 |

### Dot → 公网（复测通过）

| 模式 | 成功 | 总耗时/调用耗时均值/中位/P95 (ms) | 关键阶段均值 (ms) |
|---|---:|---|---|
| cold | 30/30 | 8604.875 / 8196.129 / 20394.106 | init 3840.215, discovery 3769.624, call 991.901 |
| reused-http | 30/30 | 5489.536 / 5118.894 / 6458.792 | init 653.539, discovery 4164.508, call 670.970 |
| reused-session | 30/30 | 634.252 / 374.625 / 1345.084 | 一次性 setup：initialize 3106.020, discovery 4768.259 |
| http-probe（非完整 MCP） | 30/30 | 711.366 / 375.091 / 2155.872 | - |
| concurrency 1 | 30/30 | 512.796 / 370.009 / 1007.321；吞吐 1.95 req/s | - |
| concurrency 2 | 30/30 | 857.331 / 620.835 / 1778.879；吞吐 2.06 req/s | - |
| concurrency 4 | 30/30 | 1833.297 / 609.250 / 12691.919；吞吐 1.80 req/s | - |
| concurrency 8 | 30/30 | 1845.932 / 779.820 / 5828.374；吞吐 3.70 req/s | - |

## 4. 失败排查与复测记录

1. **公网首次 benchmark 失败（已保留）**：QUIC 传输在约 12:30:51 出现 `failed to accept QUIC stream: timeout: no recent network activity`，随后重连失败；`reused-http` 27/30 成功、`reused-session` 初始化抛 TaskGroup 异常。根因归类为本机网络下 QUIC 长连接不稳定，不是服务端工具函数失败（服务端错误日志 0）。处理：cloudflared 改为 `--protocol http2`；补齐 benchmark 在模式初始化异常时的失败统计；保留原始失败报告并重跑。公网复测 `cold` 与 `reused-session` 均 30/30、100%。
2. **新 Quick Tunnel 域名本机 DNS NXDOMAIN**：URL 发布后立即本机解析会命中 A 记录 NXDOMAIN 负缓存（DoH/1.1.1.1 可查到 A 记录，路由器 DNS 返回 NXDOMAIN）。处理：`start.ps1` 先通过 DoH 确认 A 记录再清缓存并探测；Windows 侧公网 benchmark 使用回环 CONNECT 代理直接连 Cloudflare edge IP（TLS 端到端）；Dot 云电脑直接解析成功。
3. **Dot 首次 benchmark `reused-http` 0/30（已保留）**：`reports/m2-benchmark-dot-failed-run.json` 显示错误 `RuntimeError: Cannot open a client instance more than once.`，原因仅为 `dot_benchmark.py` 对复用的 `httpx2.AsyncClient` 重复进入 `async with`；服务端 `cold`/`reused-session`/`http-probe`/并发均 30/30。修复脚本（复用的 HTTP client 由外层模式打开一次）并本地验证后，授权启动新临时隧道完成 Dot 复测：全部模式 30/30、`status=PASS`。

## 5. 瓶颈分析与推荐连接模式

- **服务端函数开销可忽略**：本地/公网 `ping` handler 均值约 0.23–0.36 ms，占公网单次调用不到 0.1%。本地 reused-session 端到端均值 1.93 ms，说明本机 SDK/协议调度仍是毫秒级。
- **session 复用是最大收益点**：Dot 公网冷启动均值 8604.875 ms、`reused-http`（仅复用 HTTP client、重建 session）5489.536 ms、`reused-session` 634.252 ms；相对 cold，复用 session 均值下降约 92.6%、中位由 8196.129 ms 降至 374.625 ms（约 -95.4%）。冷启动与每次重建 session 的主要成本在 `initialize`（Dot 均值 3.84 s / reused-http 0.65 s）和 `tools/list`（3.77 s / 4.16 s），远端 HTTPS RTT 与 Cloudflare 边缘路径占主导；这是数值对比，不做精确网络归因。
- **热会话下协议开销接近裸 HTTPS RTT**：Dot `http-probe` 中位 375.091 ms，`reused-session` `ping` 中位 374.625 ms；说明复用连接后 MCP JSON-RPC/JSON 响应开销远小于公网 RTT。Windows 公网复测中位 643.809 ms，受本机网络路径与 Cloudflare 边缘影响，高于 Dot 云网络路径。
- **并发**：Dot 1→8 全部成功；吞吐从 1.95 提升到 8 并发的 3.70 req/s，但 4 并发出现约 12.7 s 的单次长尾（P95 12.69 s），表明公网链路抖动明显；服务端上限 8 不应超过。
- **推荐模式**：
  1. 默认使用**单次长连接 + 复用 MCP session**（`reused-session`），启动时执行一次 `initialize` 与 `tools/list` 并缓存工具 Schema；不要每次工具调用重建 client/session/tools-list。
  2. 必须新建 session 时，如 SDK 支持复用外层 HTTP client（`reused-http`），但不要重复 `tools/list`；仍应尽量避免在热路径创建 session。
  3. Dot 端交互式调用使用并发 1–2；需要批量无副作用调用时可用 2–4，8 仅在可接受长尾的吞吐测试中使用，并处理 503。
  4. 保持 HTTP/2 承载 tunnel、JSON/stateless 响应、Bearer 运行时注入与 30 分钟自动关闭；任何凭据不进入脚本/Library/日志。
  5. `http-probe` 仅用于 HTTPS RTT 诊断，不等同完整 MCP；本地约 1.3 ms，公网/ Dot 约 0.4–0.7 s 级。
