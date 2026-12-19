# Dot 木屋构建提示词（CabinProject）

使用前把下面两个占位符替换为当次运行值（不要把真实 Token 写入仓库文件）：

- `<PUBLIC_MCP_ENDPOINT>`：当次 `start.ps1` 输出的公网 MCP URL（本地测试可为 `http://127.0.0.1:8765/mcp`）
- `<TEMP_TOKEN>`：当次临时 Bearer Token，仅作为 Dot 运行时环境变量注入

Dot 侧需要文件：

- 离线依赖包：`local-mcp-test/dist/dot-cabin-offline-deps-py312-linux-x86_64.zip`（内含 `dot_cabin_build.py`、29 个 Linux Python 3.12 wheels 与 `run_cabin_build_offline.sh`）
- 或单独提供更新版 `local-mcp-test/dot_cabin_build.py`

发送给 Dot 的提示词：

```text
请通过本地 AiluEngine MCP 在专用 CabinProject 场景中搭建预置木屋。

MCP_ENDPOINT=<PUBLIC_MCP_ENDPOINT>
MCP_BEARER_TOKEN=<TEMP_TOKEN>

安全要求：Token 只能在运行时通过环境变量 MCP_BEARER_TOKEN 注入；不要将 Token 写入任何文件、源码、Library、日志或命令行参数，也不要打印/输出 Token。若无法安全注入，请停止并报告“阻塞：无法安全注入运行时 Token”。

请使用我提供的离线依赖包 dot-cabin-offline-deps-py312-linux-x86_64.zip（放置到临时目录并解压；不要修改脚本内容写入 Token）。进入解压后的 dot-cabin-offline-deps 目录，运行时设置上述两个环境变量后执行：

bash run_cabin_build_offline.sh --url "$MCP_ENDPOINT"

该脚本会检查 Python 3.12，在隔离 .venv-dot-cabin 中离线安装 wheels/ 内的 mcp 2.3.0、httpx2 2.18.1 及传递依赖（不访问 PyPI、不污染现有环境），然后运行其中的更新版 dot_cabin_build.py。

说明：
- 脚本在首次写入（包括首次切换相机）之前执行只读预检：校验 Editor 处于 Edit 模式、active scene GUID 为 CabinProject 场景 GUID、场景名为 Main、无未保存编辑、entity_count=0 且实体查询为空、project://Scenes/Main.almap 资产 GUID/类型匹配，以及 project://Materials 恰好匹配 8 个唯一材质 GUID；任一条件不满足即拒绝构建且不修改场景。
- 预检通过后按 6 个 L1 事务阶段构建 113 个实体：草地/石地基/木甲板、墙体与山墙、双坡屋顶与烟囱、门廊立柱/栏杆/台阶、门窗/发光窗格/庭院细节、阳光/天空/暖光/主相机。
- 脚本会设置英雄观察视角并抓取构建前后 PNG，校验 PNG 哈希变化。
- 脚本不会执行 scene.save，构建完成后停在可人工检查和保存状态；不要执行任何保存/删除场景操作。
- 如果脚本返回“scene already contains Cabin_* entities”，立即停止并报告，不要尝试删除或覆盖现有实体。

请把脚本 stdout 的单行完整 JSON 原样返回，确认 status=PASS、final_state.cabin_entity_count >= 113、before_after.before_sha256 与 after_sha256 不同；不要输出或打印 MCP_BEARER_TOKEN。若失败请返回具体错误和 HTTP/协议现象。
```
