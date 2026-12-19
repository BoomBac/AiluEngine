# M3 — 通用 MCP CLI

## 实现设计
复用官方 SDK，封装配置加载、认证注入、会话生命周期、工具发现、结果序列化及错误分类。先支持 Streamable HTTP，不做常驻守护进程或跨进程 session pool。每次 CLI 启动建立会话；同一次 batch 内复用连接和 session，按 M2 实测选择模式。

配置示例：servers.example.json 包含 server alias、endpoint、token_env（环境变量名称）、timeout_seconds；真实临时 URL 不必持久化，Token 不得进入配置。HTTPS 默认开启证书校验；仅显式允许 localhost HTTP 测试。配置不可信时不向任意域名转发凭据，校验目标 host 与配置绑定，避免跨域重定向泄露。

## CLI 契约
```text
mcpctl servers
mcpctl health local
mcpctl tools local
mcpctl schema local ping
mcpctl call local ping --args '{"message":"hello"}'
mcpctl batch local operations.json
```
- servers 输出非敏感配置；health 真实 initialize/list，不以 GET 成功替代。
- tools/schema 支持分页，保留输入输出 Schema；缓存以 endpoint、server identity、协议版本隔离，设置 TTL，提供 refresh，收到 list_changed 时失效（支持通知时）。
- call 接受 JSON 对象，按工具 Schema 校验；保留 structuredContent、content、isError，区分协议错误、HTTP 错误、工具错误、超时。
- batch 文件为有序 tool/arguments 数组，默认串行、遇错停止，最多 32 项；只读并发可选，默认关闭；输出逐项结果，不承诺事务回滚。
- stdout 机器可读 JSON，stderr 脱敏诊断；退出码 0 成功，非零区分配置、连接、工具失败。无自动重试副作用操作。
- 依赖锁定实际版本，提供 README 与一键测试；不得将真实凭据写入 Library。

## Tests / Acceptance Criteria
- 配置缺失、错误 JSON、未知工具、错误 Token、超时、工具 isError、分页和缓存刷新均有测试。
- 本地及 Dot 云端真实运行全部命令；四工具功能保持正确，batch 顺序和失败语义符合约定。
- 以同等操作数量对比独立 CLI 调用与 batch 的总耗时、握手次数；记录收益或未改善原因，不虚构优化数据。
- 输出不泄露凭据；测试结束关闭隧道并撤销 Token；更新 progress.md 后进入 M4。
