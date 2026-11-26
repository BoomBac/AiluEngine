# S7 集成请求

当前独立 Python CLI 无共享注册修改、无 CMake glue、无 Engine/Editor 依赖；无需集成 patch 即可使用 M0/M1。

可选 S1 调度入口：调用 `Tools/DiagnosticsDashboard/Validate.ps1 -milestone <阶段> -output <全新目录>`，
既有 suite wrapper 持有任务执行锁并将 cwd 设为 private runtime；不要绕过 wrapper 运行测试或采集。
S1 只转发本任务 exit/report，不解释或重写 Benchmark 性能判定。

风险：CompareBenchmark 动态依赖同仓库冻结版本；仓库升级后应重跑兼容回归。回滚：移除 CLI 调度登记和对应 S7 commits；无持续 runtime 状态。
最终 Editor/GPU/原生输入验收尚未执行，不由独立 CLI PASS 代替。

## IR-S7-002：隔离 SDK 的 RhiValidation include 搜索路径

冻结基线构建错误：`Test/RhiBindingLibraryValidation.h:5` 包含 `Packages/dxc/inc/dxcapi.h`，
但私有 worktree 不复制 Engine/Ext/Packages；只读依赖位于 suite/deps/Packages。RhiValidation target 缺少其父目录 include search。
本次已批准的验证方式：在 Build wrapper 本次进程设置
`CL=/I"F:\AiluEngine\Parallel\ai-peripheral-wave2-b1fc386c\deps"`，`try/finally` 恢复原 CL，
执行 `-action Build -task s7 -targets @('RhiValidation')`，仍为 build-debug。首次 C1083 保留，补充后 PASS，只编译该 target。
没有修改公共文件、SDK、project preset 或 generated project。

建议由集成者单独修正 Test/CMakeLists.txt 的 RhiValidation include：
`target_include_directories(RhiValidation PRIVATE "${AILU_EXT_PACKAGES_DIR}/..")`，或者由原 header owner 将引用改成与已配置 DXC include 根一致。
具体方案需集成者核查全 target 的 include 兼容性后决定。此处仅请求，不提交共享 patch。
回滚：取消本次 CL 即可；未形成长期全局状态。

## IR-S7-003：最终计划归档

S7 写入范围仅允许本 active/S7-diagnostics 目录；独立交付通过后由维护者在 suite 最终集成时归档计划并更新共享 integration-status/architecture 索引。
本任务不擅自移动到 allowlist 外的 completed 目录，不修改其他任务的 progress。长期机制为离线消费工具，无 Engine 架构或采样契约变化。
