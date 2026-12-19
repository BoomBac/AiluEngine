# Progress

## Current Milestone
M0–M8 全部完成验收（2026-12-19）。M6/M7/M8 均已完成本地真实 Editor 验收与 Dot 云端独立复测，报告、分析、安全清理与场景 SHA-256 校验全部通过；本 ExecPlan 归档至 `Doc/exec-plans/completed/dot-mcp-execplan/`。

## Progress
- [x] M0：用户报告官方 MCP 调用通过。
- [x] M1：用户报告 Windows 远程调用 10/10。
- [x] M2：认证负向与性能分层测试（2026-12-17 完成，本地/公网/Dot 独立复测通过）。
- [x] M3：通用 CLI（2026-12-17 完成，本地与 Dot 云端真实运行全部命令通过）。
- [x] M4：跨任务复用（用户 2026-12-17 接受已知限制放行：同一 Dot 会话/云电脑内 Library 显式恢复与新进程四工具调用通过；独立新 Dot 任务/自动挂载/子智能体鉴权安全注入记录为 Known Follow-up，原阻塞证据保留）。
- [x] M5：接入 Blender 只读 MCP（2026-12-17 完成，本地 fixture/Woodland 与 Dot 云端只读验证通过）。
- [x] M6：接入 AiluEngine L0/L1/L2 工具与 Undo（2026-12-19 完成，本地与 Dot 云端独立复测 PASS）。
- [x] M7：场景空间感知与视觉反馈（2026-12-19 完成，本地含 PNG 人工视觉复核与 Dot 云端独立复测 PASS）。
- [x] M8：多智能体协作与并发隔离（2026-12-19 完成，本地三独立进程角色/租约/TTL/Undo 守卫/协作/审计 PASS；Dot 单云端客户端三角色 Token 切换 PASS，原生子智能体列 Known Follow-up）。

## Decision Log
- 本轮仅实施 M2–M4，避免过早建设 Gateway；M4 后用户明确接受 Dot 无法新开会话的已知限制，放行进入 M5。
- 性能以真实测量为依据，不将历史 3.83 秒直接归因于 Tunnel。
- 子智能体共享能力属于条件性验证，不假设产品支持。
- 保留四个无副作用测试工具；M2 最小化。
- 公网隧道默认使用 `--protocol http2`；`start.ps1` 先通过 DoH 等待新 Quick Tunnel 域名 A 记录再探测，避免 NXDOMAIN 负缓存。
- M4 可复用包 `local-mcp-reuse 0.1.1` 固定 `socksio==1.0.0`；M4 阻塞项经用户确认按 Known Follow-up 放行，不声称独立新任务/自动挂载已验证。
- M5 只读原则：不修改用户 Blender 进程或任何 `.blend`；通过 `--background --factory-startup --disable-autoexec` 独立 headless worker 打开配置的 `.blend` 快照，仅暴露白名单只读查询工具；通过 `MCP_ENABLE_BLENDER=1` 显式启用，默认不改变现有四测试工具行为。
- M5 工具不依赖 AiluEngine Blender Live Link 写同步插件；读取服务启动时配置的快照文件，不读取运行中 Blender 的未保存状态。用户偏好今后启动隧道后直接在会话中给出当次临时 Token（同时仍保留 runtime\auth_token.txt 供脚本自动读取，stop 时撤销删除）。
- M5 完成验收通过，未提前开始 M6；M6–M8 方向待后续细化。
- M6–M8 复用现有 Automation 底座：M6 通过 Named Pipe 桥接 L0/L1/L2/Undo，M7 增加空间感知与异步视口抓图并强制传输预算，M8 在桥接层实现多角色租约/Revision Fencing/Undo 归属守卫/审计，不修改 C++ Undo 栈为多用户分支。
- 每个 Milestone 验收使用 `F:\AiluEngine\TestArtifacts\dot-mcp-m{6,7,8}\` 下的独立工程副本；每次 Dot 验收重新生成临时副本、临时 Editor、临时 Token 与 Quick Tunnel，结束立即清理并核对场景 SHA-256 不变。
- M8 Dot 按 M4 产品边界仅执行单云端客户端三角色 Token 切换；原生独立子智能体/独立凭据注入不伪造验证，保留 Known Follow-up。

## Surprises & Discoveries
- M2：服务端 ping handler 约 0.23–0.36 ms，主要延迟来自远端 HTTPS RTT、初始化与 `tools/list`；Dot 热会话 ping 中位数 374.625 ms 接近原始 HTTP RTT 中位数 375.091 ms。
- M2：公网首次 QUIC tunnel 超时中断；切换 HTTP/2 后通过；新 Quick Tunnel 域名 A 记录出现本机 DNS NXDOMAIN 负缓存，已用 DoH 等待与回环 CONNECT 代理处理。
- M2：Dot benchmark 首次 `reused-http` 0/30 为脚本双重 `async with` bug，修复后复测全 PASS。
- M3：独立 CLI vs batch（8 操作）：Windows 本地 6198.73 ms/8 握手 vs 828.13 ms/1 握手（7.49x）；Dot 公网 73273.78 ms/8 握手 vs 11148.22 ms/1 握手（6.57x）。
- M4：0.1.0 包在 Dot SOCKS 代理环境缺少 `socksio` 失败，0.1.1 固定 `socksio==1.0.0` 后通过；两次 Dot 均同一对话/云电脑 `new_independent_task=false`，用户确认无法新开会话并接受已知限制放行；自动挂载两次均为 false。
- M5：Blender 5.0.1 后台 worker 读取 `Woodland_Cottage_Astra.blend` 得到 2356 对象（2350 MESH/2 CAMERA/4 LIGHT）、111 材质、6 集合；只读查询未修改源文件（SHA-256 `31b5bd051ad6aef6a84a0fdcd97d7c7ed681e6025147bbad2c0762e32e1ce524` 前后一致），未触碰用户运行中 Blender 进程。
- M5：SDK MCPServer 对非预期异常默认隐藏文本，需在工具中抛出 ToolError 才能向客户端返回明确的 `Object not found` / `Collection not found` 错误；M5 已按此实现。
- M5：Dot 端工具名含 Unicode 符号时，Windows GBK 控制台打印 `ensure_ascii=False` JSON 会 UnicodeEncodeError；客户端脚本已改为输出 ASCII-escaped JSON。
- M6：Editor `--exit-after-frames` 上限为 100000（不是 1000000）；本地测试脚本已修正。
- M6：`editor.apply_transaction` / `game.recipe.apply` 引擎成功载荷不含 `scene_revision`，桥接层统一合并状态摘要返回。
- M6/M7：Named Pipe 每次调用后立即重连存在服务端 pipe 实例重建竞态，`WaitNamedPipeW` 瞬时失败报 `editor_not_connected`；`ailu_pipe_client.py` 改为在连接预算内循环重试。
- M7/M8：`Editor/Inc/EditorApp.h` 中 `Material::s_checker` 原本仅持有 `weak_ptr`，默认材质快照被回收后 `ailu_place_mesh` 会 `editor_not_ready: Mesh material or Editor checker fallback is not ready`；新增 `_checker_material` 强引用并重建 Debug Editor 后稳定。
- M7：Default SceneView 相机不会自动对准原点目标，Dot/本地抓图验证需要临时 `ailu_set_scene_camera` 取景并在 `finally`/结束后恢复；测试网格正确 URI 为 `engine://Meshs/src_res/sphere.alasset`（目录拼写为 `Meshs`）。
- M8：本地多角色协作抓图需 Builder 在持锁期间设置观察相机，否则 Observer 默认视角无法观察目标位移导致 before/after PNG 哈希相同。

## Validation
M2/M3/M4 验证与报告保留在 `C:\Users\BoomBac\OneDrive\AiluEngine\local-mcp-test\reports\`：M2 全部安全/benchmark 报告与 `m2-analysis.md`；M3 本地/Dot 验证与对比报告及 `m3-analysis.md`；M4 包 manifest、本地恢复/失败语义报告、Dot 两次尝试原始记录与 `m4-analysis.md`（含用户放行说明）。M4 已知限制：独立新 Dot 任务/自动挂载/子智能体鉴权注入未验证，按用户确认放行并保留为 Known Follow-up。

M5 验证（2026-12-17）：

- **本地**（`.\test_m5.ps1`，`reports/m5-blender-local.json` PASS）：9 工具 Schema/readOnlyHint；fixture 与 Woodland 只读查询、过滤/分页/未知对象/未知集合错误、源文件 SHA-256/mtime 不变、worker 按需启动且 stop 后无残留；Woodland 2356 对象/111 材质/6 集合；用户 Blender 进程保持原样。
- **Dot 云端**（`reports/m5-blender-dot.json` PASS，Linux Python 3.12.16 / MCP SDK 2.3.0，协议 2025-11-25）：initialize/tools/list 9 工具；scene_info 416ms、list_objects 945ms、inspect_object 377ms、list_materials 350ms、list_collections 631ms、MESH 过滤 929ms、未知对象错误 342ms；输出与本地快照一致（2356/111/6）；无凭据/本地路径泄漏；总耗时 12852ms。
- **收尾**（`reports/m5-analysis.md`）：隧道关闭，`runtime\state.json` 与 `runtime\auth_token.txt` 删除，8765 端口关闭，无 MCP Server/worker/隧道/watchdog 残留；Woodland 源文件 SHA-256 再次核对未变化；当前 Token 未出现在日志/报告/源码。

M6 验收（2026-12-19）：

- **本地**（`.\test_m6.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`，`reports/m6-ailu-local.json` PASS）：42 工具（含 M7/M8 扩展）；写门禁；L0 undo x3/redo；L1 `$temp_id` 单步 Undo；L1 中途失败回滚（`failed_operation_index=1`/`state_restored=true`）；过期 revision/错误 scene GUID 拒绝；L2 recipe preview/apply/undo；场景 SHA-256 不变；日志/报告零泄漏。
- **Dot 云端**（`reports/m6-ailu-dot.json` PASS，Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25，总耗时 16279.763 ms）：42 工具；`ailu_get_state` revision=1；`ailu_preview_transaction` 4 操作 dry-run；`ailu_apply_transaction` revision=2；query/inspect 含 CCamera 等 5 组件；过期 revision `scene_revision_conflict`；`ailu_undo` revision=4 实体清除；无凭据/路径泄漏。
- **收尾**（`reports/m6-analysis.md`）：隧道关闭，Editor PID 36568 停止，runtime 文件删除，场景 SHA-256 仍为 `11e011e2...`。

M7 验收（2026-12-19）：

- **本地**（`.\test_m7.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`，`reports/m7-visual-local.json` PASS）：抓图门禁；尺寸/`max_bytes`/`camera_guid` 边界；observe/render_stats/视锥；PNG 契约；before 39314B `a00421...` / after 38521B `eee271...`，`pixel_mean_abs_diff=0.2109`；cancel/step capture/`capture_too_large`；相机恢复；场景 SHA-256 不变。人工查看 `F:\AiluEngine\TestArtifacts\dot-mcp-m7\m7-7e907001\before.png`/`after.png` 确认画面由空网格变为可见黑色球体。
- **Dot 云端**（`reports/m7-visual-dot.json` PASS，Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25，总耗时 17113.471 ms）：42 工具；get_scene_camera 518ms；camera framing 401.769ms；observe 385.853ms；render_stats 440.738ms；before 39314B `a00421...` -> after 38289B `9f0491...`；undo_ok；过期 revision 拒绝；分步抓图 `capture_view` 383.071ms / read 426.6ms / 15715B PNG `41f5df...`；camera_restored；无凭据/路径泄漏；证据分层明确 transport 完成、不替代人工视觉质量结论。
- **收尾**（`reports/m7-analysis.md`）：隧道关闭，Editor PID 48492 停止，runtime 清理，场景 SHA-256 仍为 `11e011e2...`。

M8 验收（2026-12-19）：

- **本地**（`.\test_m8.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`，`reports/m8-multi-agent-local.json` PASS）：三独立进程 observer 越权拒绝；builder-2 `lock_held`/`lock_required`/伪造 lease `lock_held`；锁状态不含 lease_id；TTL 5s 接管与旧 lease `lock_expired`；跨租约 Undo `undo_ownership_conflict` 且 builder-1 实体保留；Builder→Observer 抓图→Builder 修正→Observer 复抓哈希变化；audit 44 条 schema/零泄漏；runtime 清理与场景 SHA-256 不变。
- **Dot 云端**（`reports/m8-collab-dot.json` PASS，Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25，总耗时 122405.315 ms）：单 Dot 客户端三角色 Token 切换；observer lock/write `permission_denied`；builder-2 `lock_held`/`lock_required`；lock status 无 lease_id；builder-1 创建实体并 Undo/释放锁成功；`native_subagents_verified=false`，`evidence_scope=single Dot cloud client switching three role tokens`；原生子智能体按 M4 记录 Known Follow-up。
- **收尾**（`reports/m8-analysis.md`）：隧道关闭，Editor PID 51564 停止，`runtime\state.json`/`auth_token.txt`/`agent_tokens.json` 删除，8765 端口无监听，场景 SHA-256 仍为 `11e011e2...`。

回归：最终代码上 `test_m3.ps1` 与 `test_m5.ps1 -BlenderExe D:\blender5.0\blender.exe` 均 PASS；Editor Debug 通过 `cmake --build --preset build-debug --target Editor` 重新构建。

## Blockers
无。M4 Known Follow-ups（独立新 Dot 任务/自动挂载/子智能体鉴权安全注入）与 M8 Dot 原生独立子智能体协作保留为产品能力限制；不计入本轮验收失败。

## Next Step
本轮 M0–M8 验收完成，ExecPlan 已归档至 `Doc/exec-plans/completed/dot-mcp-execplan/`。后续如需推进 Known Follow-ups（Dot 原生子智能体安全 Token 注入、自动挂载、固定域名/长期认证/审计归档/资产传输）应另行立项。

## Outcomes
- M2 交付：日志脱敏 server、benchmark.py/dot_benchmark.py、M2 安全测试与 10 份脱敏报告、`reports/m2-analysis.md`。
- M3 交付：mcpctl.py、servers.example.json、test_m3.ps1、M3 集成/mock 测试、dot_m3_cli_test.py、`reports/m3-analysis.md` 与本地/Dot 报告。
- M4 交付：`reuse-package/local-mcp-reuse 0.1.1`、`dist/local-mcp-reuse-0.1.1.zip`、`build_reuse_package.py`、`tests/m4_local_test.py`、本地报告与 Dot 两次原始尝试记录、`reports/m4-analysis.md`；按已知限制放行。
- M5 交付：`blender_worker.py`、`blender_bridge.py`、`server.py` 可选只读工具接入、`start.ps1`/`stop.ps1` Blender 启停支持、`test_m5.ps1`、`tests/m5_blender_test.py`、`dot_m5_blender_test.py`、`reports/m5-blender-local.json`、`reports/m5-blender-dot.json`、`reports/m5-dot-script-local-dryrun.json`、`reports/m5-dot-prompt.md`、`reports/m5-analysis.md`。
- M6 交付：`ailu_pipe_client.py`、`ailu_bridge.py`（23 个 M6 工具与门禁/脱敏）、`server.py`/`start.ps1` Ailu 开关接入、`tests/m6_ailu_test.py`、`test_m6.ps1`、`dot_m6_ailu_test.py`、`reports/m6-ailu-local.json`、`reports/m6-ailu-dot.json`、`reports/m6-dot-prompt.md`、`reports/m6-analysis.md`。
- M7 交付：`ailu_bridge.py` M7 空间感知/抓图工具与预算钳制、`ViewCaptureService` 桥接、`tests/m7_visual_test.py`、`test_m7.ps1`、`dot_m7_visual_test.py`、`reports/m7-visual-local.json`、`reports/m7-visual-dot.json`、`reports/m7-dot-prompt.md`、`reports/m7-analysis.md`、`F:\AiluEngine\TestArtifacts\dot-mcp-m7\m7-7e907001\before.png`/`after.png`。
- M8 交付：`lease_manager.py`、多角色 Token 鉴权与上下文、`ailu_bridge.py` 租约/Revision Fencing/Undo 归属守卫/`logs/audit.jsonl`、`start.ps1`/`stop.ps1` 多角色启停清理、`tests/m8_multi_agent_test.py`、`test_m8.ps1`、`dot_m8_collab_test.py`、`reports/m8-multi-agent-local.json`、`reports/m8-collab-dot.json`、`reports/m8-dot-prompt.md`、`reports/m8-analysis.md`。
- 验收期间修复并纳入交付：测试脚本 `--exit-after-frames` 上限修正、M6 工具集断言同步、网格 URI 修正、相机恢复容差、`apply_transaction`/`recipe_apply` 返回 `scene_revision`、Named Pipe 重连重试、M7/M8 抓图前相机取景与 M8 协作目标可见性、`EditorApp` 持有 checker 材质强引用（并重建 Debug Editor）。
- 剩余风险与限制：Quick Tunnel 无 SLA；公网长尾波动；本机 QUIC/DNS 需 HTTP/2 + DoH 缓解；Dot 自动挂载未证实、无法新开独立任务；原生子智能体鉴权安全注入未稳定复现；Blender 只读快照工具不读取未保存修改、兼容性主要验证 Blender 5.0.1；M8 租约生命周期绑定当前 MCP Server 进程，非跨重启持久化。
