# E2 两个实际 Worktree

## Implementation / Tests

从同一 SHA 创建 verify-a / verify-b；各自配置真实工程，使用 build-debug 编译最小真实 CPU smoke 与 AHT。
检查 CMakeCache、vcxproj 输出及 AHT cache；执行独立测试进程，交叉校验源码、build、bin、config、project、DDC/Cook/Session 哨兵。
同时运行两个不同工作目录的 CPU 测试；竞争同一 GPU/Desktop 锁；验证脏目录拒绝清理和清理预览。
记录旧共享构建及主工作树前后指纹，不覆盖旧文件。

## Acceptance Criteria

两个 Worktree 的源码和所有可写路径不重合，真实编译/CPU 执行成功，错误路径及锁竞争被阻止。
明确区分真实运行验证与缓存/session 路径哨兵；不冒充 GPU/Editor 视觉验收。

## Validation / Outcomes

E2 PASS。实际执行两个独立 configure、build-debug（AHT/反射/CPU target）、CPU 运行及物理路径写入。
隔离套件 41 项 PASS；保护套件 9 项 PASS；另完成两个 MCP Server 的离线构建。
每个 Worktree 的 codemodel 核验 1,140 个配置/target artifact 条目。主工作树与既有构建保护文件 1,728 个、依赖快照文件 2,437 个哈希不变。
安全清理使用额外一次性 Worktree，两个主要 Worktree 保留。详细证据、警告和未执行项见 Scripts/Parallel/VALIDATION.md。
