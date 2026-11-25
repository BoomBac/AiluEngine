# E0 路径审计

## Implementation / Relevant Files

| 对象 | 当前 owning source / 实际行为 | 隔离策略 |
|---|---|---|
| presets | CMakePresets.json：F:/AiluEngine/build、artifacts，player-debug 复用 debug | 任务本地 bridge + CMakeUserPresets，保留 build-debug 命令 |
| Engine/Editor/Test/Tools/Player | AiluBuildPath、AILU_PLAYER_ARTIFACT_ROOT 控制主要输出；Engine/post_build_script.bat 消费参数 | 每任务独立 build/artifacts/player |
| AHT | AiluHeadTool/CMakeLists.txt 输出源码树 bin；main.cpp 从 AHT 向上六层定位根 | 每 Worktree 独立 bin、AHT cache 与 generated；不重定位 |
| 插件 | Plugins/*/CMakeLists.txt 输出各自源码树 bin | 独立 Worktree，禁止共享整个 Engine/Ext 或源码树 junction |
| Submodule | .gitmodules 共 8 个；基线 gitlink SHA 为准 | 本地 reference 初始化独立 checkout；不复用可写 checkout |
| SDK | AILU_EXT_PACKAGES_DIR；FBX、DXC、Jolt 必需 | 独立只读共享快照，不更改原 SDK ACL |
| FreeType | Scripts/cmake/FreeType.cmake FetchContent 2.13.3 / SHA256 | 固定本机已解包源码快照，FETCHCONTENT_SOURCE_DIR_AILU_FREETYPE + 禁止下载 |
| 可选 SDK | Engine/CMakeLists.txt Streamline/FSR，根 CMake OIDN GPU 默认关闭 | 显式 OFF，列出已安装 SDK，避免继承旧 cache ON |
| Editor 配置 | EditorApp.cpp 以 GetWorkingPath 作为 EngineConfig/EditorConfig 根 | 每任务独立 cwd，复制配置，清空原项目 scene 路径 |
| 项目 | ProjectDescriptor 字段指定 Assets/Config/Library/Intermediate/Saved/Build | 创建空白独立测试项目，不使用真实 AiluTestProj |
| DDC | DerivedDataCache.cpp：library_root/Artifacts | project/Library/Artifacts |
| Cook | CookPipeline.cpp：intermediate_root/BuildCache | project/Intermediate/BuildCache；其他报告/package 也在任务根 |
| MCP | AutomationSession.cpp：project/.ailu/editor_session.json；pipe server 随机 SessionId | 显式 --project；验证 session project/PID/pipe；不使用向上自动发现 |
| Agent session | Plugins/AiluAgentPlugin：project/.ailu 下 session store | 独立项目 |
| 原生测试 | 共用物理 GPU/Windows 桌面，未托管旧进程可能存在 | 全局文件独占锁 + 检测存活 Editor/Player；禁止自动杀其他进程 |

## Acceptance Criteria / Validation

- [x] 上述路径由当前源码确认。
- [x] 主工作树 dirty changes 与旧构建路径已识别，禁止写入。
- [x] 审计阶段没有修改核心引擎或 S1–S7 功能。

## Outcomes

E0 PASS。进入 E1。
