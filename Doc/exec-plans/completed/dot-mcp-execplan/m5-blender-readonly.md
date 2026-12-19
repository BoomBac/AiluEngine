# M5 — 接入 Blender 只读 MCP

## 目标
在不修改用户运行中的 Blender、不保存/改写 `.blend`、不提供任意 Python/文件系统/写操作的前提下，通过同一套本地 MCP 基础设施向 Dot 暴露 Blender 场景只读查询工具。

## 实现步骤
1. 扩展本地 MCP Server（通过显式环境开关启用，默认关闭以保持 M2/M3 四个测试工具与既有测试不变）增加 Blender 只读工具：
   - `blender_scene_info`：场景名、Blender/Python 版本、帧范围、对象/网格/材质/集合/相机/灯光数量、活动相机、世界名（不返回本地路径、主机名或用户名）
   - `blender_list_objects`：按类型/集合/名称子串过滤，offset/limit 分页（limit 上限 100），返回名称、类型、集合、父对象、可见性摘要
   - `blender_inspect_object`：按精确对象名返回变换、尺寸、父/子对象、集合、材质槽、网格统计、修改器/约束名称与类型、相机/灯光只读参数（列表按上限截断）
   - `blender_list_materials`：按名称子串过滤，offset/limit 分页，返回名称、用户数、节点数、use_nodes
   - `blender_list_collections`：集合层级与对象/子集合计数
   所有工具声明输入/输出 Schema、`readOnlyHint=true`、`destructiveHint=false`、`openWorldHint=false`。
2. Blender 数据源采用隔离后台 worker：
   - `blender_worker.py` 由独立 `blender.exe --background --factory-startup --disable-autoexec <blend> --python blender_worker.py` 子进程启动
   - 只接受固定 JSON 只读命令白名单，无 `exec/eval`、无脚本执行、无保存/写文件、无 `bpy.ops` 变更操作
   - 仅通过 stdin/stdout 返回结构化 JSON；stdout 带专用前缀，忽略 Blender 自身启动日志
   - `.blend` 以只读方式打开；工具测试前后校验源文件 SHA-256 与 mtime 不变；不接触用户已运行的 Blender 进程
   - 父进程死亡时 stdin EOF 使 worker 自动退出；不产生常驻系统服务
3. Server 复用现有 127.0.0.1 监听、Bearer Token、64 KiB 请求体、并发 8、30 秒超时、DNS Rebinding Protection、日志脱敏与 30 分钟 auto-stop。通过 `MCP_ENABLE_BLENDER=1`、`MCP_BLENDER_FILE`、可选 `MCP_BLENDER_EXE` 启用；`start.ps1` 增加显式参数传递这些运行时配置（不写入配置/版本库）。
4. 本地验证：
   - 用 headless Blender 生成临时 fixture `.blend`（含对象、父子关系、集合、材质、相机、灯光），校验只读工具结果、Schema、分页、过滤、NOT_FOUND/错误对象、源文件哈希不变
   - 额外对用户提供的 `Woodland_Cottage_Astra.blend` 做只读查询烟测（若可读且不修改；前后哈希一致），不触碰运行中的 Blender 实例
   - 验证 worker 随 server 停止退出，无遗留进程
5. 经用户授权启动临时 Quick Tunnel，Dot 云端通过同一 MCP Endpoint（启用 Blender 工具）+ 运行时 Token 调用只读 Blender 工具；记录结果，结束后关闭隧道、撤销 Token、更新 progress.md 与报告。

## Non-goals
- 不提供任何场景修改、资产保存、渲染触发、任意 Python 执行、脚本导入、文件读写或 shell 能力
- 不修改或控制用户正在运行的 Blender GUI/Editor；不安装 Blender 插件或修改全局 Blender 偏好
- 不实现 Blender Live Link 写同步；仅做当前 `.blend` 文件快照的只读检查

## Acceptance Criteria
- 本地真实 headless Blender + MCP 协议测试通过：initialize、tools/list（原四工具 + 五个只读工具及 Schema/annotation）、各只读工具结果正确、过滤/分页/错误处理正确
- 原始 `.blend` 文件在测试前后 SHA-256/mtime 未变化；用户 Blender 进程未被修改/终止
- worker 在 server 停止后退出，无残留进程；日志与输出不含 Token/本地路径/用户名
- 经授权后 Dot 云端真实调用只读 Blender 工具成功（工具结果与本地快照一致）；隧道关闭、Token 撤销、报告与 progress.md 更新
