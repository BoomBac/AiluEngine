# M4 跨任务复用与能力边界验收记录

日期：2026-12-17

## 1. 状态结论

**M4 核心验收未完成（阻塞）**：两次 Dot 执行均明确报告 `new_independent_task=false`，属于同一 Dot 对话/同一 Linux 云电脑，仅新建工作目录与 Python 进程；用户确认当前无法新开真正独立的 Dot 任务/新云环境。按 ExecPlan 验收标准“若无法启动独立 Dot 任务或安全注入凭据，M4 核心验收保持未完成，不宣称跨任务通过”，本轮不将 M4 标记完成。

已验证通过的部分：
- 可复用非敏感包 `local-mcp-reuse 0.1.1` 已构建并记录 SHA-256
- 本地离线包恢复校验、临时 venv 重建、依赖安装、四工具调用、过期配置和撤销 Token 失败行为全部通过
- Dot 同一云电脑新进程下：自动挂载检查（未自动挂载）、Library 显式恢复并校验 SHA-256、重建隔离 venv、四工具真实调用全部通过；无凭据泄漏
- 原生子智能体：第一次执行报告两个子智能体可独立恢复包并调用只读 ping（`tested_pass`），第二次执行报告子智能体独立 Python 执行成功但无法确认凭据输入不进入工具日志，未用真实凭据完成鉴权调用（`unverified`）；作为条件性/未完全验证的 Known Follow-up 记录，不阻塞单智能体核心验收

## 2. 可复用包

- 目录：`reuse-package/`
- 压缩包：`dist\local-mcp-reuse-0.1.1.zip`（同时复制到 `I:\Downloads\local-mcp-reuse-0.1.1.zip`）
- SHA-256：`c4f597d698a3a7986ed2ea3478825c6f324f0c6bda89c95478b37f8078576385`
- 版本：`local-mcp-reuse 0.1.1`，MCP SDK `2.3.0`，协议 `2025-11-25`，`python_min 3.10`
- 内容：`mcpctl.py`、`requirements.txt`（锁定版本，含 `socksio==1.0.0` 以兼容 Dot SOCKS 代理、`pywin32` 带 Windows marker）、`servers.example.json`、`README.md`、`verify_reuse.py`、`manifest.json`
- 不包含：Token、真实临时配置、日志、`runtime/`、`.venv`
- 构建与摘要记录：`build_reuse_package.py`、`reports/m4-package-manifest.json`
- 旧版 `local-mcp-reuse-0.1.0.zip` 保留用于历史失败尝试记录；最新应使用 0.1.1

## 3. 本地验证结果

- `reports/m4-local-norebuild.json`（PASS）：manifest 5 文件摘要校验 1.15 ms；health 804.3 ms、tools 911.1 ms、四工具 CLI 调用约 757.9–834.0 ms；总校验 4957.5 ms；无凭据泄漏
- `reports/m4-local-rebuild.json`（PASS）：临时隔离 venv 构建 3094.42 ms，`pip install -r requirements.txt` 安装 14995.94 ms；venv Python 3.14.7 / MCP SDK 2.3.0；四工具调用通过；总校验 23830.7 ms（本机安装通过本地 HTTPS 代理；Dot 端由 Dot 环境执行）
- `reports/m4-local-failure-modes.json`（PASS）：从 ZIP 解压恢复并校验 5 文件 3.91 ms；restored package health 成功；过期配置指向已关闭本地 Endpoint 返回 exit 3 `connection_error`；Token 轮换后旧 Token 返回 exit 3 `http_error` / HTTP 401；新 Token 恢复成功
- `tests/m4_local_test.py`：上述失败模式与包恢复验证脚本

## 4. Dot 执行记录

### 第一次（0.1.0，同一 Dot 对话/云电脑）

原始记录：`reports/m4-reuse-dot-attempt1.json`

- `auto_mounted=false`；`restore_mode=manual_library`；恢复耗时 8666 ms
- `process_evidence.new_independent_task=false`：同一 Dot 云电脑与对话，不是新云环境
- 原包首次 `verify_reuse.py --rebuild-venv` 失败：`ImportError: Using SOCKS proxy, but the 'socksio' package is not installed.`（HTTP 请求未发出，CLI 分类为 protocol_error）
- Dot 保留原包并用 `PIP_REQUIREMENT` 额外安装 `socksio==1.0.0` 后复测：PASS；venv 构建 2207.25 ms，依赖安装 10796.59 ms；health 5495.64 ms、tools 5632.99 ms；ping/add/echo/get_server_info 调用 6.0–7.6 s；4 工具结果正确
- 修复动作：将 `socksio==1.0.0` 固定加入 requirements 并升级包为 0.1.1；本地重新验证通过

### 第二次（0.1.1，同一 Dot 对话/云电脑）

原始记录：`reports/m4-reuse-dot-attempt2.json`

- `auto_mounted=false`；`restore_mode=manual_library`；Library 显式恢复耗时 21615 ms；ZIP SHA-256 `c4f597...` 匹配；ZIP 安全校验拒绝绝对路径/父目录穿越/符号链接
- `process_evidence.new_independent_task=false`：仍为同一 Dot 对话、同一 Linux 云电脑，仍能看到上一轮 `m4_reuse_*` 目录
- `current_mcp_sdk_version=1.29.0`（平台全局）但重建隔离 venv 后 `runner_mcp_sdk_version=2.3.0`，符合锁定依赖
- `verify_reuse.py --rebuild-venv` 未使用 `PIP_REQUIREMENT`，exit 0，`status=PASS`：manifest 校验 0.518 ms，venv 构建 2213.16 ms，依赖安装 28863.39 ms，health 16304.44 ms，tools 11539.17 ms；ping/add/echo/get_server_info 调用 8.1–13.6 s（call_ms 4468–8122 ms）；四工具结果正确；无凭据泄漏
- 过期配置/撤销 Token：Dot 两次均未直接测试；本地 `m4-local-failure-modes.json` 已覆盖

## 5. 子智能体能力

- 第一次 Dot 报告 `subagent_capability=tested_pass`：两个原生 Dot 子智能体各自从 Library 恢复包到独立目录并核对相同 ZIP SHA-256，各自使用独立终端与 Python 进程，独立注入运行时凭据；两次只读 ping 均退出 0，回显 `m4-worker-1` / `m4-worker-2`，服务器均为 Local MCP Test，各报告 1 次握手；两者使用同一云电脑，未单独报告协议版本
- 第二次 Dot 报告 `subagent_capability=unverified`：实际启动两个原生子智能体，各自独立恢复包/校验 ZIP/重建 venv（Python 3.12.16、MCP 2.3.0），子智能体 2 用非秘密占位凭据收到 HTTP 401；但两者均未能独立确认凭据输入不会进入工具日志，因此未注入真实凭据、未完成鉴权调用
- 结论：Dot 存在原生子智能体独立 Python 执行能力，但“凭据独立安全注入且不通过共享文件/日志”的完整子智能体调用尚未稳定复现；作为 Known Follow-up / 条件性未完全验证记录，不委托外部智能体，也不以主智能体并发冒充子智能体

## 6. 阻塞与后续建议

- **M4 核心阻塞**：无法新开真正独立的 Dot 任务/新云环境。需要在可新建独立 Dot 任务或新云环境时：
  1. 将 `I:\Downloads\local-mcp-reuse-0.1.1.zip` 保存到 Dot Library
  2. 重新授权临时隧道并启动，更新 `reports\m4-dot-prompt.md` 中 Endpoint
  3. 在全新独立 Dot 任务中运行 `verify_reuse.py`，确认 `new_independent_task=true`、记录自动挂载结果/显式恢复耗时/依赖安装耗时/四工具调用，再完成验收
- 自动挂载两次均为 false（检查范围覆盖工作目录、HOME、Downloads、/workspace/shared、/mnt/data、/tmp；/workspace/shared 不存在、/tmp 有受限目录）；目前确认需 Library 显式恢复，不能宣称自动挂载
- 过期配置与撤销 Token 的明确失败行为已通过本地 CLI 测试（exit 3 connection_error / HTTP 401）；Dot 端待独立任务验证时可按需补测
- 最终清理：本轮隧道已关闭、`runtime\state.json` 与 `runtime\auth_token.txt` 已删除、8765 端口关闭、无遗留项目进程；当前 Token 未出现在日志/报告/包内
