# S6 Integration Request

## IR-001：已有 CPU smoke runtime DLL staging（可选维护修复，不阻塞独立 runner）

- 源码：`Test/CMakeLists.txt` 的 BuildCliSmoke/PackageBuilderSmoke 和 `Tools/CMakeLists.txt` 的 AiluBuild；当前只 staging Engine DLL。
- 证据：S6 `m0-cpu-01`，AiluBuild 子进程未能加载；当前 `dumpbin /dependents Engine_d.dll` 明确导入 WinPixEventRuntime、dxcompiler、libfbxsdk。
- 最小 glue：为这些已有 target 添加 POST_BUILD copy_if_different：当前 `AILU_EXT_PACKAGES_DIR` 的 FBX debug/release DLL、DXC x64 dxcompiler/dxil，当前 `ENGINE_ROOT_PATH/Ext/pix/WinPixEventRuntime.dll`。
- 调用方向/ownership：纯构建 staging，无新 runtime API/lifetime/threading 变化；维护者独占共享 CMake，S6 未修改。
- 独立替代：`Test/ReleaseTools/InvokeBaseline.ps1 -packages <suite deps/Packages>` 已实现仅复制已审计依赖并校验 hash。
- 验证：在全新独立 binary 目录构建 AiluBuild/BuildCliSmoke/PackageBuilderSmoke，再运行本 runner；若无该 glue 仍由 runner补齐。
- 回滚：移除这些 target 的新增 POST_BUILD glue；不会影响生产 schema。冲突风险：共享 Test/Tools CMake 与 S1 注册可能冲突，串行集成。