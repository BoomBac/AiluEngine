# M2　集成验证

先用 `cmake --build --preset build-debug` 检查完整 Debug 构建，再用同一 preset 的正式 package_player 目标生成验证用套件。用官方 AiluBuild 在隔离项目副本生成并重复发布包；检查退出码、最终目录、Stage 事务、独立 Verify 及保留旧包的负例。真实启动新包，普通系统输入测试同向连续多圈、菜单、恢复、焦点与退出。按调试结果复查源代码和生成代码，报告每个尚未验证的情况。

验收条件：更新后的配套 DLL 与 Player 通过官方身份/哈希检查；正常包无需手动移动 Stage；标准 Player 上有原生窗口和可复查数据，能区分 Lua 请求状态与 OS 实际捕获。
