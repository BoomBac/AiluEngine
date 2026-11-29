# M0 · 统一版本与构建身份（P0）

**前置** 无。**目标** 建立一个产品版本源，区分组件身份、配套关系和格式兼容，为 M1 提供可静态读取的元数据。本阶段不宣称已解决运行时混配。

## 实施步骤

1. **产品版本源与规则**：根构建层维护 major/minor/patch 和预发布标记，Engine、Editor、Player、AiluBuild 共用。初始基线承接现有 0.1.0 语义并明确开发标记；文档示例 0.2.0 不是已发布版本。记录功能、修复发布和 0.x 破坏性变更的更新规则，产品版本不承诺 C++ ABI 兼容。构建生成只读版本值/API，无运行时 singleton，无 Engine→Editor 依赖。
2. **组件身份与增量**：各组件记录名称、产品版本、源码 revision/dirty、架构、配置、编译器/工具链及影响 ABI 的构建选项。定义组件构建标识的生成时机与产物绑定：仅重新配置、打包或重建一个组件时，不给其他未重建组件冒充新身份。revision/dirty/time 只是来源线索，最终摘要在 M1 链接完成后生成，不把文件自身 SHA 嵌回文件。生成文件仅内容变化才写入，避免时间戳公共头导致反复全量重编。无 Git 的源码归档可构建，来源明确为 unknown，不伪造 revision。
3. **输出一致性**：为 Engine DLL、Editor.exe、Player.exe、AiluBuild.exe 生成 Windows VERSIONINFO 和可静态读取的身份元数据；复用 RC 图标，定义数字文件版本与预发布产品字符串的映射。CLI 提供版本查询及机器可读输出，启动日志、Editor 既有版本展示位置和自动化 session 消费统一来源。区分组件编译时所需与实际加载的 Engine，不以查询 DLL 代替 EXE 自身身份。确定字段/schema 和读取路径供 M1 复用；包 BuildInfo 的打包 buildId 保持独立。
4. **项目来源记录**：核对 ProjectDescriptor._engine_version 与 ProjectTemplate，优先复用字段并定义其含义。必要时添加最小可选字段区分创建与最后保存时的引擎版本；旧值含义不明时不反推创建历史。缺失/空值为 unknown，旧项目可打开；只读打开不改历史，实际成功保存才更新保存来源。版本差异通过既有诊断/项目 UI 提示，不因产品版本不同自动升级、拒开或重存全部资产。反射字段走正常 codegen，定义缺失字段与往返保存语义。
5. **保留局部契约**：列出 Plugin API、Shader ABI、Project/Scene/Asset format、Cook importer/artifact 版本，不统一改号。产品版本/Git 变化本身不清空全部缓存，不替代格式迁移判断。同步查询、来源未知排障与版本更新短说明；如增加 UI，遵循总览 UI 契约。

## Acceptance Criteria

| 用例 | 通过条件 |
|---|---|
| 单一来源 | 单处修改后，重新构建的四类组件、文件属性、CLI、日志/会话输出一致；Engine/Player/AiluBuild 不依赖 Editor 运行。 |
| 真实身份 | 同版本不同配置/来源可区分；复用旧组件仍报告其真实旧身份，revision/dirty 相同不证明配套。无 Git 归档报告 unknown 且可构建。 |
| 增量行为 | 无变化重建不因身份时间戳触发公共代码全量重编；仅 Engine 变化不静默刷新旧 Player 身份。元数据绑定受检文件，M1 再生成最终摘要。 |
| 项目兼容 | 新项目来自统一源；旧项目空值/旧 0.1.0 可读取。仅打开不写盘，成功保存更新来源，创建历史不被覆盖或猜测；格式检查与 round-trip 回归通过。 |
| 最小验证 | 版本生成、元数据读取和项目缺字段/保存语义定向检查后集中执行 build-debug，RC/CLI 编译链接通过；读取二进制身份不需启动图形应用。 |

**交接** progress 记录最终字段/schema、更新规则、组件读取路径、项目兼容语义及验证索引。M1 复用定义生产套件，仍检查摘要与导入，不只比较产品版本。

## 实施结果 · 2026-11-28

状态 **Accepted**。实际 API/schema、更新规则和兼容语义见 [build-identity](../../../architecture/build-identity.md)，逐项证据见 [progress](progress.md)。
产品线为 `0.1.0-dev`；四组件私有生成 CPP/RC，PE 命名 RCDATA 绑定到受检文件，`requiredEngine` 是编译约束而不是套件配对证据。
生成器及无 Git 模块 26 项、实际增量 9 项、静态 PE/CLI 和三个独立 smoke 均通过。实际版本负例已恢复，不修改局部格式号。
较宽 Test 安全套件的退出崩溃如实留档；M0 采用正常退出的独立 Session API smoke，不将断言通过等同于整个测试进程通过。
本阶段没有图形运行/首帧/普通输入验收，也没有最终二进制配套摘要；后者从 M1 开始。
