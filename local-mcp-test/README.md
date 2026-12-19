# Local MCP Test

用于验证 ChatGPT Dot 远程调用本地 MCP Server 的最小测试项目。

- Server Name：`Local MCP Test`
- 监听地址：`127.0.0.1:8765`（仅本机回环）
- Transport：MCP Streamable HTTP
- 响应模式：`json_response=True`、`stateless_http=True`（无状态 JSON，不依赖 SSE）
- Endpoint：`/mcp`
- 本地 Endpoint：`http://127.0.0.1:8765/mcp`
- Python：3.14.7
- MCP Python SDK：`mcp==2.3.0`
- cloudflared：`2026.12.1`（位于 `tools\cloudflared.exe`，不纳入版本控制）

## 安全设计

本项目只提供四个无副作用的测试工具：`ping`、`add`、`get_server_info`、`echo`。

### Bearer Token 认证

- 每个进入 `/mcp` 的 HTTP 请求（POST/GET 等）都必须携带 `Authorization: Bearer <token>`。
- 认证在 HTTP 中间件层完成，未认证或 Token 错误返回 HTTP 401（带 `WWW-Authenticate: Bearer`）。
- Token 使用 Python 标准库 `secrets.token_urlsafe(32)` 生成（256 bit 随机熵），每次 `start.ps1` 重新生成。
- Token 不写入源码、日志、状态文件或版本库，也不会打印到终端。
- Server 通过进程环境变量 `MCP_BEARER_TOKEN` 接收 Token；比较使用 `hmac.compare_digest`。
- `start.ps1` 将 Token 写入 `runtime\auth_token.txt`，并用 NTFS ACL 限制为当前用户独占访问；`stop.ps1` 停止时删除该文件。
- `server.py` 拒绝以管理员权限运行；`start.ps1` 也拒绝在提升的管理员 PowerShell 中启动。

### 请求限制

- 最大请求体：64 KiB（超过返回 HTTP 413）。
- 最大并发请求：8（超过返回 HTTP 503 + `Retry-After`）。
- 请求超时：30 秒（超时返回 HTTP 504）。
- 始终保持 MCP SDK 的 DNS Rebinding Protection 开启，仅为实际公网 Host 增加精确可信 Host；不关闭 Host/Origin 校验。

### 公网注意事项

Cloudflare Quick Tunnel 地址没有身份认证，但本项目额外要求 Bearer Token。拿到 URL 的人没有 Token 也无法调用工具。仍然建议：

- 不要在测试期间暴露任何其他本地服务。
- 不要将 Token 写入日志、代码仓库或公开聊天记录。
- 测试结束后运行 `.\stop.ps1` 立即关闭（或等待 30 分钟自动关闭机制触发）。
- `get_server_info` 只返回操作系统类型、Python 版本、MCP SDK 版本和服务运行时长，不返回主机名、用户名或本地路径。
- Quick Tunnel 地址每次重新启动都会变化。

## 目录结构

```text
local-mcp-test/
    README.md
    requirements.txt      # 固定并验证过的完整依赖版本
    server.py             # 最小 MCP Server（认证/限流/限体/超时中间件；可选 Blender 只读工具）
    blender_bridge.py     # Blender 只读工具注册、输出 Schema 与隔离 worker 管理
    blender_worker.py     # 在 headless Blender 内执行的固定只读查询白名单 worker
    test_client.py        # 基于官方 MCP SDK 的协议测试客户端
    setup.ps1             # 创建虚拟环境并安装依赖
    start.ps1             # 启动本地服务与 Quick Tunnel，输出公网 Endpoint
    stop.ps1              # 按 PID + 命令行校验后停止本项目进程并清理 Token
    auto-stop.ps1         # 30 分钟自动关闭 watchdog
    tunnel_proxy.py       # 仅用于通过本地 HTTP 代理转发 Quick Tunnel 开通请求的回环转发器
    test.ps1              # 执行本地或指定 Endpoint 的 MCP 协议测试
    mcpctl.py             # M3 通用 MCP CLI（servers/health/tools/schema/call/batch）
    servers.example.json  # 非敏感服务器配置示例（支持本地显式 HTTP 测试）
    test_m3.ps1           # M3 一键本地测试
    test_m5.ps1           # M5 Blender 只读 MCP 一键本地测试
    dot_m5_blender_test.py # M5 Dot 侧只读工具验证脚本
    benchmark.py          # Windows 侧分层性能基准（cold/reused-http/reused-session/concurrency/http-probe）
    dot_benchmark.py      # 供 Dot Linux 云电脑独立执行的基准脚本（仅从环境变量读取 Token）
    tests/
        m2_security_test.py # M2 本地安全与边界测试
        m2_public_check.py  # M2 公网安全检查
        m3_cli_test.py      # M3 CLI 本地集成测试（含分页/超时/重定向/缓存/batch 对比）
        mock_mcp_server.py  # M3 测试用 Mock MCP 服务（分页、isError、超时、重定向）
    reports/              # 脱敏验证与 benchmark 报告
    logs/                 # 运行日志（不纳入版本控制）
    runtime/              # state.json、auth_token.txt（不纳入版本控制）
    tools/cloudflared.exe # 官方 Windows 可执行文件（不纳入版本控制）
    .venv/                # Python 虚拟环境（不纳入版本控制）
    .gitignore
```

## 使用

### 1. 初始化环境

```powershell
.\setup.ps1
```

脚本只创建并使用项目目录下的 `.venv`，不会修改系统全局 Python 环境。

### 2. 仅本地启动（不建立公网隧道）

```powershell
.\start.ps1 -NoTunnel
```

脚本会生成随机 Token 并写入 `runtime\auth_token.txt`（仅当前用户可读），启动仅监听 `127.0.0.1:8765` 的 Server，并在本地 MCP `initialize` 成功后返回。

在另一个终端执行本地协议测试：

```powershell
.\test.ps1
```

测试内容包含：

- 无 Token、错误 Token 返回 HTTP 401；正确 Token 返回 HTTP 200 JSON 响应。
- 70 KiB 超限请求返回 HTTP 413。
- MCP `initialize`、`tools/list`（四个工具及输入/输出 Schema、`readOnlyHint`）。
- `ping`、`add`、`echo`（嵌套 JSON）、`get_server_info` 调用校验。
- 连续 10 次工具调用并输出每次耗时与成功率。

停止：

```powershell
.\stop.ps1
```

### 3. 启动服务与公网隧道

> 启动前请确认你已理解公网暴露范围：Quick Tunnel 把本机 8765 端口的 `/mcp` 暴露到临时 HTTPS 地址，但所有 MCP 请求都需要 Bearer Token。Quick Tunnel 仅用于短期测试。

```powershell
.\start.ps1
```

脚本会：

1. 检查当前为普通用户权限、虚拟环境和 `cloudflared` 可用、8765 端口未被占用。
2. 用 `secrets` 生成新的 256 bit Bearer Token 并写入受限文件。
3. 启动仅监听 `127.0.0.1:8765` 的 MCP Server，并通过带认证的真实 MCP `initialize` 探测确认本地就绪。
4. 启动 `cloudflared tunnel --protocol http2 --url http://127.0.0.1:8765` 并解析实际分配的 `https://<随机域名>.trycloudflare.com`；遇到 Cloudflare Quick Tunnel 配额限流（HTTP 429）时会按随机退避自动重试最多 5 次。默认使用 TCP HTTP/2 承载隧道，避免本机网络下 QUIC 长连接超时中断；可通过 `-TunnelProtocol quic|http2|auto` 覆盖。
   - 新分配的 Quick Tunnel 域名 DNS 发布可能需要 1–2 分钟；启动脚本先通过 DoH 确认 A 记录可解析后再进行本机 MCP 探测，避免本机 DNS 过早查询导致 NXDOMAIN 负缓存。
   - 本机直连 `api.trycloudflare.com` 曾返回 Cloudflare error 1015（HTTP 429），而 `cloudflared` 的 Quick Tunnel 开通请求不读取 `HTTPS_PROXY` 环境变量。`start.ps1` 因此会按需在 `127.0.0.1` 的随机临时端口启动 `tunnel_proxy.py`，只把开通请求通过本机 HTTP 代理转发，再通过 `--quick-service` 交给 `cloudflared`；开通完成后转发器立即退出，不记录响应体或凭据。
   - 代理地址优先级：`-ProvisioningProxy` 参数、`$env:HTTPS_PROXY`、`$env:HTTP_PROXY`、本机 `http://127.0.0.1:7890`（若监听中）。无代理时回退为 `cloudflared` 直连。
5. 使用 SDK `TransportSecuritySettings` 将该公网 Host 加入可信 Host/Origin 列表后重启本地 Server（保持 DNS Rebinding Protection 开启，复用同一 Token）。
6. 等待公网 Endpoint 完成带认证的 MCP `initialize`。
7. 启动 30 分钟自动关闭 watchdog（`auto-stop.ps1`），记录 PID 到 `runtime\state.json`，输出实际公网 Endpoint、Token 文件路径和自动关闭时间。

重复执行 `start.ps1` 时，如果检测到本项目实例仍在运行且未到自动关闭时间，会直接输出已有 Endpoint，不会重复启动或重置 30 分钟倒计时。

### 4. 获取 Token 并测试公网 Endpoint

Token 不打印到终端，也不写入日志。请在本地安全读取：

```powershell
Get-Content .\runtime\auth_token.txt
```

或直接复制到剪贴板（避免进入 shell 历史/日志）：

```powershell
Get-Content .\runtime\auth_token.txt | Set-Clipboard
```

公网协议测试（脚本默认读取 `runtime\auth_token.txt`）：

```powershell
.\test.ps1 -Url "https://<实际分配域名>.trycloudflare.com/mcp"
```

### 5. 停止

```powershell
.\stop.ps1
```

`stop.ps1` 只根据 `runtime\state.json` 中的 PID，并校验进程命令行/可执行文件路径确实属于本项目后才停止（包括自动关闭 watchdog、cloudflared 隧道、MCP Server），同时删除状态文件和 Token 文件。重复执行安全。若忘记手动停止，30 分钟后 watchdog 会自动调用 `stop.ps1`。

## 日志

- `logs\server.log`：每次工具调用的 JSON 行日志，包含请求时间、工具名、耗时、状态和异常信息（如有）。不记录请求头、Bearer Token 或完整输入参数。
- `logs\server.stderr.log` / `logs\server.stdout.log`：MCP Server 与 Uvicorn 输出。Uvicorn access log 只记录请求行，不记录 Authorization 请求头。
- `logs\tunnel.stderr.log` / `logs\tunnel.stdout.log`：cloudflared info 级日志（包含 Quick Tunnel URL）。
- `logs\quick_proxy.stdout.log` / `logs\quick_proxy.stderr.log`：临时回环转发器日志（只记录监听端口就绪和上游 HTTP 状态码，不记录请求/响应体）。

## M2 安全与性能验证

详细测试与报告位于 `tests\`、`benchmark.py` 和 `reports\`。

### 本地安全验证

```powershell
.\.venv\Scripts\python.exe tests\m2_security_test.py --live-timeout
```

覆盖：端口占用时拒绝启动且不杀无关进程、Token 文件 ACL、POST/GET/DELETE 无/错误/畸形 Token 返回 401 且不进入工具执行、超大请求 413、无状态 JSON 初始化、非法参数不记录 payload、并发上限 503、30 秒超时 504、Token 轮换后旧 Token 401、停止脚本不误杀无关 PID、重复停止、Token 不进入日志/源码/状态、30 分钟 auto-stop 仅对匹配 `run_id` 生效。

### 分层 benchmark

```powershell
.\start.ps1 -NoTunnel
.\.venv\Scripts\python.exe benchmark.py --label windows-localhost `
    --modes cold,reused-http,reused-session,concurrency,http-probe `
    --warmup 3 --samples 30 --concurrency-levels 1,2,4,8 `
    --json-out reports\m2-benchmark-local.json --md-out reports\m2-benchmark-local.md
.\stop.ps1
```

- `cold`：每次新建 HTTP client、MCP session 并重新 initialize/tools/list/ping。
- `reused-http`：每次新建 MCP session，复用 HTTP client。
- `reused-session`：复用 HTTP client、MCP session，测量连续 ping。
- `concurrency`：并发 1/2/4/8 的无副作用 ping，记录每个 level 的 30 次样本与吞吐。
- `http-probe`：带认证的原始 HTTP POST JSON-RPC 探测，仅作 HTTPS RTT 参考，不等同完整 MCP 会话。
- 计时使用 `time.perf_counter()`；P95 使用 nearest-rank；失败单独统计，不剔除长尾；服务端耗时来自 `logs\server.log` 的 middleware `duration_ms`。

## M3 通用 MCP CLI（mcpctl.py）

`mcpctl.py` 复用官方 MCP SDK 封装配置加载、Bearer 运行时注入、Streamable HTTP 会话生命周期、分页工具发现、Schema 校验、结果序列化与错误分类。每次 CLI 调用建立一次会话；`batch` 在一次调用内复用同一 HTTP client/session。仅支持 Streamable HTTP；不提供常驻进程或跨进程 session pool。

### 配置

默认查找顺序：`--config`、`MCPCTL_CONFIG`、当前目录 `servers.json`、项目 `servers.json`、`servers.example.json`。示例：

```json
{
  "servers": {
    "local": {
      "endpoint": "http://127.0.0.1:8765/mcp",
      "token_env": "MCP_BEARER_TOKEN",
      "timeout_seconds": 30,
      "allow_localhost_http": true,
      "cache_ttl_seconds": 300
    }
  }
}
```

- Token 只能通过 `token_env` 指定的环境变量在运行时注入，配置中禁止 `token`/`authorization`/`password` 等字段。
- 非 localhost 必须使用 HTTPS（证书校验默认开启）；localhost HTTP 必须显式 `allow_localhost_http=true`。
- 仅允许 SDK 同源重定向；跨源重定向不会被跟随，也不会向目标转发凭据。
- 工具 Schema 缓存默认写入 `runtime\mcpctl_cache.json`（可用 `--cache-file` 或 `MCPCTL_CACHE_FILE` 覆盖），以 endpoint、server name/version、protocol version 隔离，TTL 可配；`tools/schema --refresh` 强制刷新；收到 `notifications/tools/list_changed` 时失效。

### 命令

```powershell
$env:MCP_BEARER_TOKEN = Get-Content .\runtime\auth_token.txt -Raw
.\.venv\Scripts\python.exe mcpctl.py servers
.\.venv\Scripts\python.exe mcpctl.py health local
.\.venv\Scripts\python.exe mcpctl.py tools local
.\.venv\Scripts\python.exe mcpctl.py tools local --refresh
.\.venv\Scripts\python.exe mcpctl.py schema local ping
.\.venv\Scripts\python.exe mcpctl.py call local ping --args '{"message":"hello"}'
.\.venv\Scripts\python.exe mcpctl.py call local ping --args-file .\args.json
.\.venv\Scripts\python.exe mcpctl.py batch local .\operations.json
.\.venv\Scripts\python.exe mcpctl.py batch local .\operations.json --concurrency 3
```

Windows PowerShell 5.1 直接传递含双引号的 `--args '{"message":"hello"}'` 时可能剥离内层引号；本地可用 `--args-file` 或使用 Python/CMD 方式传递原始 JSON。

- `health`：真实 `initialize` + `tools/list`（不分页漏项），输出协议版本、服务器身份、工具数量。
- `tools` / `schema`：自动跟随 `nextCursor` 分页并保留完整输入/输出 Schema；`--refresh` 绕过并刷新缓存。
- `call`：`--args` 必须是 JSON 对象，按工具 `inputSchema` 进行 JSON Schema 校验；保留 `content`、`structuredContent`、`isError`；区分协议错误、HTTP 错误、工具错误、超时。
- `batch`：有序 `[{"tool":"...","arguments":{...}}]`，默认串行、遇错停止并跳过剩余项，最多 32 项；`--concurrency N`（1–8）仅在全部工具 `readOnlyHint=true` 时允许且共享一次初始化/session；不承诺事务回滚。
- 输出：stdout 为机器可读 JSON；stderr 为脱敏诊断。退出码：`0` 成功，`2` 配置/参数错误，`3` 连接/协议/HTTP/超时错误，`4` 工具错误（未知工具、Schema 校验失败、`isError`、不允许的并发）。
- 无自动重试副作用操作。

### 一键测试

```powershell
.\test_m3.ps1
```

测试覆盖：配置缺失/坏 JSON/凭据写入配置/不安全 HTTP/未知 server/缺 Token、未知工具、Schema 校验失败、错误 Token HTTP 401、工具 `isError`、超时、跨源重定向、分页、缓存 TTL/刷新/`list_changed` 失效、batch 顺序与遇错停止、只读并发限制、32 项上限，以及独立 CLI 调用与 batch 的总耗时/握手次数对比。

## M5 Blender 只读 MCP（按需启用）

通过 `start.ps1 -EnableBlender` 显式启用；默认关闭，保持原四测试工具与既有测试不变。启用后同一 MCP Endpoint 额外提供五个只读工具（全部 `readOnlyHint=true`、`destructiveHint=false`、`openWorldHint=false`）：

- `blender_scene_info`：Blender/Python 版本、场景名、帧范围、对象/网格/材质/集合/相机/灯光数量、活动相机、世界名（不返回本地路径/主机名/用户名）
- `blender_list_objects`：按 `object_type`/`collection`/`name_contains` 过滤，`offset/limit`（1–100）分页
- `blender_inspect_object`：按精确对象名返回变换、尺寸、父子关系、集合、材质槽、网格统计、修改器/约束、相机/灯光只读参数
- `blender_list_materials`：按名称子串过滤并分页（1–100）
- `blender_list_collections`：集合列表与直接对象/子集合计数（分页 1–200）

数据源为隔离的后台 Blender worker：

```powershell
.\start.ps1 -EnableBlender -BlenderFile "I:\Downloads\Woodland_Cottage_Astra.blend" -BlenderExe "D:\blender5.0\blender.exe"
```

- Worker 以 `blender --background --factory-startup --disable-autoexec <blend> --python blender_worker.py` 启动，只处理固定 JSON 只读命令白名单，无 `exec/eval`、无脚本执行、无保存/写文件、无 `bpy.ops` 变更操作。
- 只读打开 `.blend` 快照；不接触用户运行中的 Blender GUI 进程；测试验证源文件 SHA-256/mtime 不变。
- Worker 首次调用 Blender 工具时按需启动，随 server 停止/父进程 stdin EOF 退出；`stop.ps1` 额外清理本项目 `blender_worker.py` 进程（不会误杀其他 Blender）。
- 启用环境变量：`MCP_ENABLE_BLENDER=1`、`MCP_BLENDER_FILE`、可选 `MCP_BLENDER_EXE`；`start.ps1` 参数会以子进程环境传入并在结束后恢复，不写入配置/版本库。
- 一键本地测试：

```powershell
.\test_m5.ps1
```

测试覆盖临时 fixture `.blend` 与 `Woodland_Cottage_Astra.blend` 只读快照、Schema/annotation、四工具不变、过滤/分页/错误处理、源文件哈希/mtime 不变、worker 按需启动与停止清理。

## 云端 Blender glTF/GLB 资产上传与导入（按需启用）

通过 `start.ps1 -AllowAiluAssetWrite`（环境变量 `MCP_AILU_ALLOW_ASSET_WRITE=1`）显式启用 5 个额外工具；默认关闭时工具集保持 42 个不变。

启用后同一 MCP Endpoint 增加：

- `ailu_upload_begin(files)`：声明一次上传的文件清单：恰好一个 `.gltf` + 其 `.bin`/贴图/清单等外部依赖，或一个自包含 `.glb`；返回 `upload_id`、`source_path`、`max_chunk_bytes`；Staging 位于 `project://Staging/<upload_id>/`。
- `ailu_upload_chunk(upload_id, path, offset, data_base64)`：按声明顺序分块上传；单块解码后不超过 `max_chunk_bytes`（上限 192 KiB，且按 `MCP_MAX_BODY_BYTES` 自适应）。
- `ailu_upload_finish(upload_id)`：校验全部文件大小与声明的 SHA-256 后返回 `source_path` 与文件清单。
- `ailu_upload_cleanup(upload_id)`：清理 `project://Staging/<upload_id>/`，不触碰其他目录。
- `ailu_asset_import_gltf(source_path, destination_dir)`：把已完成的 `project://Staging/<id>/.../*.gltf` 或 `*.glb` 通过现有 Editor Automation `asset.import_mesh` 导入到新的 `project://` 目录（自动创建缺失的父目录，拒绝覆盖已有目录），返回实际注册的 Mesh/Material/Texture2D 输出 GUID 与路径。

限制与安全边界：

- 上传路径必须为相对 POSIX 路径，拒绝 `..`、绝对路径、反斜杠、Windows 保留设备名、重复文件名（大小写不敏感）；允许扩展名 `.gltf`、`.glb`、`.bin`、`.png`、`.jpg`、`.jpeg`、`.json`。
- 预算与引擎导入器对齐：最多 80 个文件，总大小 ≤128 MiB，单文件 ≤64 MiB，`.gltf` ≤16 MiB，`.glb` ≤64 MiB（`MCP_MAX_BODY_BYTES` 应设为 `524288` 以获得 192 KiB 分块；较小的请求体限制会自动降低分块大小）。
- 底层 `asset.import_mesh` 支持 glTF 2.0 `.gltf` 与 `.glb`（引擎 `GltfParser`/cgltf）：要求 `extensionsUsed`/`extensionsRequired` 为空；`.gltf` 依赖必须为项目内相对路径、文件名唯一，贴图使用外部图片文件；`.glb` 单文件内嵌 buffer 与材质，单文件预算内校验 GLB 容器头与 JSON chunk；最大 64 个依赖、64 材质/网格、4096 节点、16384 accessor/bufferView。
- 现有 `GltfParser` 对 GLB 内嵌 `image.bufferView` 贴图仅记录警告、暂不导出为独立 Texture 资产；需要完整外部贴图链路（Mesh + Material + Texture2D）时使用 glTF Separate 导出外部 PNG/JPG。
- 上传/导入受多智能体角色校验（observer 被拒绝），审计记录归入 write；错误与返回只暴露 `project://` URI，不泄露本机绝对路径或 Token。
- 导入不会执行 `scene.save`；场景编辑仍使用 M6/M7 工具，完成后按现有约定人工保存。

本地验收：

```powershell
.\test_m9.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe -BlenderExe D:\blender5.0\blender.exe
```

测试用本地 Blender 5.0.1 headless 生成真实 glTF Separate（带材质与外部 PNG 贴图）与自包含 GLB（带材质基础色）夹具，覆盖：门禁关闭时 42 工具不变；路径/大小/重复名/SHA-256/偏移/双模型清单负向校验；分块上传与清理；glTF 导入生成 Mesh/Material/Texture2D，GLB 导入生成 Mesh/Material；两个导入网格同时放置与抓图；重复目的目录拒绝；场景文件与凭据零泄漏。报告：`reports\m9-blender-asset-local.json`。

## 关于 MCP SDK 2.x API

`mcp==2.3.0` 已移除旧版 `mcp.server.fastmcp.FastMCP`，本项目使用新版入口：

- `from mcp.server.mcpserver import MCPServer`
- `server.streamable_http_app(..., json_response=True, stateless_http=True, max_request_body_size=65536)`
- `from mcp.server.transport_security import TransportSecuritySettings`
- 客户端使用 `mcp.client.streamable_http.streamable_http_client` + `mcp.ClientSession`

## 关于 cloudflared

本机原先未安装 `cloudflared`。已从 Cloudflare 官方 GitHub Release 下载 `cloudflared-windows-amd64.exe`（版本 `2026.12.1`）到 `tools\cloudflared.exe`，并验证：

- SHA256：`A2D069C637A199E208A83FC38247AE7CCCD128D90D2335ED74F31224CB83DB3B`（与官方 Release 资产 digest 一致）
- Authenticode 签名：`Valid`，签名者 `Cloudflare, Inc.`

未注册系统服务或开机自启动。
