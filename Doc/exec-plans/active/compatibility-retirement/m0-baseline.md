# M0　补齐行为基线

**目标**：先证明已合并到工作树的 Camera 和 Player 改动满足各自的契约，建立后续兼容硬切的对照组。这个阶段可以独立验收。

## 实施与验证

1. 记录当前提交、未提交差异和 fixture 版本。沿用 `build-debug`，显式构建 `InspectorMultiEditSmoke`、`GameUIM4AcceptanceSmoke` 以及用于真实 Player 启动验证的目标。每次验证分配 `F:/AiluEngine/TestArtifacts/CompatibilityRetirement/<run>/` 下的新目录。
2. 运行 [InspectorMultiEditSmoke](../../../../Test/InspectorMultiEditSmoke.cpp)。要求 `PASS group=camera_inspector_undo` 和进程退出 0。核对单选近裁面连续输入只形成一笔编辑、多选各自还原原值、Undo/Redo 投影类型和启用位、正交 Size 与透视 FOV 按模式出现。若还需验收两套主题的实际交互，按 [Editor 验证说明](../../../editor-theme-visual-validation.md)另记结果。
3. 运行 [GameUIM4AcceptanceSmoke](../../../../Test/GameUIM4AcceptanceSmoke.cpp)，指定新的用例子目录。它的 package 阶段会清空目标目录，默认编排会依次启动 package 和 verify。核对已严格校验的快照配合不可重开的路径仍能注册资源并打开启动场景。使用 `--no-image-capture` 时只记录非图像结果。
4. 上一项直接初始化 Application。另用有效的 strict cooked 包驱动 [ShaderPackageGpuAcceptance](../../../../Test/ShaderPackageGpuAcceptance.cpp) 的 `PlayerApp::Initialize`，检查启动日志只有一次 manifest JSON 读取，随后是 ResourceMgr 注册，记录最终帧与退出码。在包副本中损坏非可选 payload，确认严格校验失败且未加载启动场景。单独核对缺失 manifest 的报错。两条路径的证据分别登记。
5. 对 repo 内容、Player fixture、仍维护的外部工程和发布包登记路径、格式版本／缺失版本、使用方和处置方式。至少覆盖旧 Scene 层级、Prefab 实例与 override、Surfel 数据、纹理格式和 mip 链。对可重建的包和缓存标记其源工程；对有价值的原件保存只读基线。核实工作树中并行 Surfel 改动的字段所有者。

## Acceptance Criteria

- Camera 与 Player 的正向、反向观察匹配上面的预期；有退出码和可复查日志。专项 smoke 失败先修复并复测，单次成功编译不能替代这一项。
- 已登记每类输入的处理决定：**迁移并继续使用、从源重建、明确退役**。未知外部内容单列，报告只对已盘点范围作结论。
- 把结果写入 [progress.md](progress.md)，列出 M1 可安全淘汰的字段候选及仍有消费者的字段。
