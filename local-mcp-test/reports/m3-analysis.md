# M3 通用 MCP CLI 验收报告

日期：2026-12-17

## 1. 实现产物

- `mcpctl.py`：通用 Streamable HTTP MCP CLI
  - 命令：`servers`、`health`、`tools`、`schema`、`call`、`batch`
  - 配置：`servers.example.json`；支持 `--config`、`MCPCTL_CONFIG`、当前/项目 `servers.json`、示例默认
  - 认证：`token_env` 指定环境变量运行时注入；配置拒绝 `token`/`bearer_token`/`token_value`/`authorization`/`password` 字段
  - 安全：非 localhost 强制 HTTPS；localhost HTTP 需显式 `allow_localhost_http=true`；`follow_redirects=False`，SDK 只允许同源重定向；跨源 307 不跟随且不向目标转发凭据
  - Session：每次 CLI 启动建立一次 HTTP client + MCP session；同一次 batch 复用同一 client/session 与一次 initialize
  - 工具发现：自动跟随 `nextCursor` 分页；完整保留 `inputSchema`/`outputSchema`
  - 缓存：`runtime\mcpctl_cache.json`（`--cache-file`/`MCPCTL_CACHE_FILE` 可覆盖），key 包含 endpoint、server name/version、protocol version；TTL 可配（默认 300s）；`tools/schema --refresh` 强制刷新；收到 `notifications/tools/list_changed` 时失效
  - `call`：`--args` JSON 对象或 `--args-file`；按 `inputSchema` 使用 jsonschema 校验；保留 `content`/`structuredContent`/`isError`
  - `batch`：有序 tool/arguments 数组，最多 32 项；默认串行遇错停止并标记剩余 skipped；`--concurrency N`（1–8）仅全部工具 `readOnlyHint=true` 时允许，共享一次 session，不承诺事务回滚
  - 输出与退出码：stdout 单行机器 JSON；stderr 脱敏诊断；`0` 成功、`2` 配置/参数、`3` 连接/协议/HTTP/超时、`4` 工具错误（未知工具/Schema 校验/isError/不允许并发）
  - 错误分类：协议错误（MCPError）、HTTP 错误（含 401/413/3xx，通过客户端响应事件记录状态）、工具错误（isError/校验/未知工具）、超时；无自动重试
- `test_m3.ps1`：一键本地测试
- `tests/m3_cli_test.py`：本地集成测试（含 mock 服务）
- `tests/mock_mcp_server.py`：测试用 Mock MCP 服务（分页、isError、慢响应、非只读工具、跨源重定向）
- `dot_m3_cli_test.py`：Dot Linux 云端验证脚本（仅从环境变量读取 Token，stdout 仅输出 JSON）
- README 更新 M3 使用说明与配置安全说明

## 2. 本地测试结果

报告：`reports/m3-cli-validation-local.json`（`status=PASS`），命令：`.\test_m3.ps1`

覆盖并通过：
- 配置缺失 `config_missing`、坏 JSON `config_invalid_json`、配置内凭据 `credential_in_config`、非本地 HTTP/未显式允许 localhost HTTP `insecure_endpoint`、未知 server `unknown_server`、缺失 Token `missing_token`
- `servers` 非敏感输出、`health` 真实 initialize + tools/list、`tools`/`schema` 缓存命中与 `--refresh`
- 缓存 key 隔离字段、TTL 过期、`tools/list_changed` 失效
- Mock 两页分页（5 工具，pages=2）
- 四工具 `call`（ping/add/echo/get_server_info）及 `--args-file`
- 未知工具、Schema 校验失败、非法 args、错误 Token HTTP 401、超时、工具 isError 结果保留、跨源重定向未跟随且目标零请求
- batch 串行顺序、遇错停止/remaining skipped、batch 工具 isError 停止、只读并发 `--concurrency 3`、非只读工具拒绝并发、最大 32 项、缺失 batch 文件
- 无凭据泄漏到 CLI 输出或 cache 文件

## 3. Dot 云端真实验证

报告：`reports/m3-cli-validation-dot.json`（`status=PASS`，Linux Python 3.12.16，MCP SDK 2.3.0，协议 2025-11-25）

Dot 真实运行通过的全部命令/断言：`servers`、`health`、`tools_and_cache`、`schema`（含 refresh）、四工具 `call`、错误分类（Schema/unknown/HTTP 401）、`batch` 串行顺序、`batch` 失败停止语义、只读并发、独立 CLI vs batch 对比、无凭据泄漏。

## 4. 独立 CLI 调用 vs batch 对比

同等操作数：8 次 `ping`；每组 3 轮；缓存已预热；独立调用每轮 8 个进程/8 次 initialize，batch 每轮 1 个进程/1 次 initialize/session。

| 环境 | 独立 CLI 平均总耗时 | 独立握手数/轮 | batch 平均总耗时 | batch 握手数/轮 | 平均倍率 |
|---|---:|---:|---:|---:|---:|
| Windows 本地 | 6198.73 ms | 8 | 828.13 ms | 1 | 7.49x |
| Dot 公网 | 73273.78 ms | 8 | 11148.22 ms | 1 | 6.57x |

原始数据：
- 本地：`reports/m3-cli-compare-local.json`
- Dot：`reports/m3-cli-validation-dot.json` 的 `comparison` 字段

收益原因（实测观察，不虚构归因）：独立调用每项都包含 Python 进程启动、HTTP client/session 创建与一次 `initialize` 握手；batch 在单进程内复用连接、session 与一次初始化，因此同时减少了进程启动和握手次数。Dot 公网三轮存在波动（独立 66.8–84.5 s，batch 8.8–14.2 s），batch 仍稳定减少为 1 次握手；该对比不是纯网络优化声明，CLI 进程启动也占独立调用的显著部分。相同操作数量下 batch 在本地和公网均明显优于独立调用，未观察到倒退。

## 5. 安全与收尾

- 本地配置与输出未发现凭据泄漏；Dot 返回 JSON 无 Token/Bearer/Authorization 内容；脚本与 cache 未写入 Token
- 公共临时隧道已关闭，`runtime\state.json` 与 `runtime\auth_token.txt` 已删除，`127.0.0.1:8765` 关闭，无本项目遗留进程
- 依赖沿用 M2 已固定的 `requirements.txt`（无新增依赖）
- 已知边界：无自动重试副作用操作；批量并发在单个 session 内执行且仅限 readOnlyHint；缓存只缓存工具目录/Schema，不缓存工具结果；不提供常驻进程或跨进程 session pool
