# 执行状态

## Current Milestone / Progress

M1、M2 已完成。基线为 bb4b8292。两名 gpt-6.1-sol / high 分别实现输入和发布修复，第三名同配置 Agent 准备外部 IRON ROOM fixture 并独立验证标准 Player。

## Decision Log

- Windows 主窗口持有显式请求与实际捕获两种状态，同一原始鼠标不抢占其他已经注册的组件。脚本通过 input:set_relative_mouse_mode(true/false) 操作。输入设备继续使用已有 delta 绑定。
- 原始位移按帧累积；切换模式立即清掉旧位移并重新计算相关动作，保留混合设备输入、显式 override、按钮边沿和被阻断的 context 状态。OS 真实的取消/失焦顺序必须在原生默认窗口过程之前处理。
- 正式包仅在备份、提交、必要回滚的短事务内持目标锁；同卷目录移动不替换外部新目标。临时占用按有界退避处理，永久占用保留旧包和诊断。

## Surprises & Discoveries

- 原版多次 COMMIT_FAILED/exit 3。Restart Manager 在本次机器定位 QQPCRtp 短暂使用 Stage 的 Engine_d.dll，受控复现中 AiluBuild 保持存活，2.257 秒仍拒绝 rename，2.509 秒成功。原一秒等待过短，改为每次 rename 操作四秒墙钟上限。
- 已启用原始输入的首版仍有同帧缓存问题。真实标准 Player 同批菜单 MOVE + Enter 显示 LookX 86→86，视角跳动 0.215 rad。补充同步失效后同值从 87 变为 0。
- 首次跨进程窗口测试发现请求丢失。原生双进程记录实际顺序为 WM_CANCELMODE、WM_CAPTURECHANGED(null)、WM_ACTIVATE(WA_INACTIVE)、WM_ACTIVATEAPP(false)、WM_KILLFOCUS，按此顺序调整后完整复验通过。

## Validation

证据根为 `F:/AiluEngine/TestArtifacts/FPS-P0/20261129-01`。以下路径相对于该目录。

| 层级 | 已验收事实 | 证据 |
|---|---|---|
| 构建与绑定 | 最终完整 Debug 构建、专项目标和官方 package_player 套件成功。AiluHeadTool 生成了三个 Lua 函数和类型提示。 | coordinator/build-debug-focus.log，coordinator/suite-focus.log |
| 原生输入与状态回归 | 窗口方法诊断收到 40,000 个同向 counts；最终 DLL 的模式切换 31 项、键盘边沿 25 项均通过。 | mouse/native-05/report.txt，coordinator/accepted-mouse-state/report.txt，coordinator/accepted-input-edges/report.txt |
| 正式发布 | 3 次普通 AiluBuild 自行发布且每次独立 Verify=0。持续锁住旧目标时 exit 3、旧包字节完整；解锁后重新 build=0。 | publish/official-regression-results.json，publish/final-validation.md |
| 最终代码的发布事务与完整性 | 最终 SDK 通过 PackageBuilderSmoke，包括 2.5 秒暂态、永久锁、同目标竞争、保留旧包、回滚与外部目标抢占；RuntimeSuiteSmoke 34 项、PackageVerificationSmoke 82 项通过。实际最终替换 IRON ROOM 的官方命令和独立 Verify 均返回 0。 | coordinator/accepted-package-transaction/result.json，coordinator/accepted-runtime-suite.log，coordinator/accepted-static-verifier.log，coordinator/p0-98a461b9e9934a68bd94f1c3ed288a9d-result.json |
| 标准 Player 窗口 | 正常启动、23/23 检查。真实 Windows SendInput 累计同向 12,000 counts 全部计入、30 rad 约 4.77 圈；开始与恢复当帧 87→0、视角不跳。Esc 暂停释放、跨进程失焦保留请求且释放、回焦重捕获、重开、普通移动/射击、退出恢复桌面光标均通过。 | player-qa/run-final-03/relative-mouse-report.json，player-qa/run-final-03/probe/captures/ |

独立评审还检查了成功轮的 8 张 Player PNG，确认房间、枪械、HUD、转向前后和暂停画面内容符合预期。逐图哈希与审查结论保存在 `player-qa/run-final-03/visual-review.json`。

## Blockers / Next Step / Outcomes

两个 P0 在本次 Windows Debug 与官方标准 Player 范围通过。最终 runtimeSuiteId 为 `30f47c6619d42b3b23808b7b125536eca97b78ffe57bce7776120e56774468c7`。演示包在 player-qa/fixture-v2/project-v2/Build/IRON_ROOM_P0。

硬件实鼠、Release 及其他平台未单独测。正式窗口由合成系统键鼠驱动，预先记录本机桌面字体/输入法扩展，核验套件核心二进制与运行模块。长时间外部占用仍可产生真实失败。用户原有冻结游戏继续保持原版本；复演步骤见 Test/PlayerRelativeMouseAcceptance.md。
