# M1 · 配套交付 Player 和 Engine DLL（P0）

**前置** M0 通过。**目标** 复用版本/构建身份产出完整运行时套件，在 Stage 前后静态拒绝混配。产品版本相同只是发布标识，不是兼容证明。

## 实施步骤

1. 在独立 run 目录复制 standard_002 失败包和 rebuilt 成功包，记录文件名、架构、配置、SHA-256、Engine 导入/导出差集与现有 Verify 结果；冻结样本只读。复现缺 5 项的事实，不把当前部署代码直接定为历史混配原因。
2. 复用 package_player 和明确的 CMake link target，统一组装 Player、实际链接配套的 Engine、所需运行库与支持文件。追踪仅 Engine 改变的增量构建，处理 Engine post-build 单独覆盖 Player bin 的风险：开发 bin 不作为已封装套件，发布套件目录仅由套件目标更新；保留 Editor/测试既有部署兼容。EXE 未变化但被复用时保留其真实身份，并验证当前链接/依赖组合，不能给旧文件伪造共同构建号。
3. 用 M0 定义的元数据记录组件身份、配置/架构/工具链、所需 Engine、相对路径和链接完成后的 SHA-256。套件元数据由生产端基于受检产物生成，M1 只在静态配套检查通过后封装；消费端不能为任意混合目录生成一份摘要就宣布配套。按正确 Engine DLL 名解析 PE 导入/导出，报出缺失符号；此检查不承诺完整 C++ ABI 兼容，不建立跨构建宽松兼容矩阵。
4. AiluBuild 消费明确套件，保留 --player、--no-build-player 的既有调用能力，但不再根据邻目录 Engine_d.dll 是否存在猜测版本或配置。定义从既有参数定位套件记录的方式；无记录旧输入允许读取/诊断且标为 provenance unknown，正式交付要求经官方目标重建/重新封装获得可信记录，不能静默降级为已验证配套。
5. Stage 后复核最终复制字节、摘要、架构/配置及必需导入；沿现有临时 Stage、提交/回滚和 RuntimeSupportFiles 规则运行。套件摘要与包构建 buildId 分开，必要支持头含 ShaderInterop/ShaderFeatureInterop。失败留诊断且不替换已有成品，全过程不启动 Player。

## Acceptance Criteria

| 用例 | 通过条件 |
|---|---|
| 官方套件 | Debug 干净及仅更新 Engine 的增量构建产出有效套件；组件身份和摘要绑定真实文件，重复打包不引用旧记录。 |
| 错配与替换 | 冻结坏包静态复现缺 5 项；同产品版本的其他 Engine、缺必需 DLL、改文件不改记录、Debug/非 Debug 混放均被准确判定；污染目录仅使用套件明确指定文件。 |
| 生产端可信性 | 已封装目录不被 Engine 单独构建静默污染；只重建/复用部分组件时仍保留真实身份。正确套件可静态通过，单靠重新计算混配文件哈希不能绕过配套检查。 |
| 支持文件与恢复 | 缺必需互操作头可定位路径；失败不替换旧成品，修正后原命令成功，留提交前后摘要与回滚证据。 |
| 兼容与验证 | 旧套件/manifest 可读并报告来源未知，升级路径明确；定向 PackageBuilderSmoke 和 Debug 构建通过。M1 只签收静态套件，不签收启动/首帧。 |

**交接** progress 记录好/坏包、元数据和增量/回滚证据，M2 复用同一套件检查形成统一静态 Verify。

## 实施结果 · 2026-11-28

状态 **Accepted**，完整门槛与原始证据索引见 [progress](progress.md)，生产/消费长期契约见 [build-identity](../../../architecture/build-identity.md)。

- Player 在 Engine 链接后嵌入 `requiredEngine.binarySha256`；产品版本相同、导出齐全或重算目录摘要均不能替代此关系。
- 官方 `package_player` 通过 `AiluRuntimeSuite` 封装/复核八文件 `RuntimeSuite.json`，在配置互斥锁下使用候选/备份/rename 提交，不先删除旧包。
- PackageBuilder 在 Cook 前和复制后校验原记录与实际 PE/文件摘要；新 manifest v1 可选 `runtimeSuiteId` 与 BuildInfo/CLI 报告中的打包 `buildId` 分开。
- 无记录旧输入仍可静态诊断，但正式交付拒绝并提示官方目标重建；配置/Engine 名称来自明确记录和导入，而非邻目录存在性。
- 干净 Debug 重建、34 项静态套件、16 项真实 Engine 增量、PackageBuilder 全树旧包保持/修复恢复、冻结坏包缺五项和五条 CLI 门槛全部通过。
- 实际 Engine 增量负例已逐字节恢复；没有启动受检 Player、运行游戏脚本、捕获首帧或实施 M2。Release 仅验证错配拒绝逻辑，未进行实际 Release 构建。
