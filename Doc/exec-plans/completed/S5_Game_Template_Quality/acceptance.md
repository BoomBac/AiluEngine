# 七款 S5 模板的标准 Player 验收

2026-11-29，Windows x64 Debug。七款模板从 Launcher 共用的创建入口生成新工程，分别完成严格 Cook、官方 Verify 和脱离源项目的普通键鼠流程。空工程另由创建测试覆盖。模板基线为 `d2d86802`。

| 模板 | 已在发布包中走通的操作 | 验收检查 | PNG |
| --- | --- | ---: | ---: |
| Reactor 07 · FirstPerson | 相对鼠标转向、暂停释放、场景碰撞、开关、侧翼坡道、两种武器、击毁三波共六台无人机、胜利与重开 | 24 | 14 |
| Lanternfall · Platformer | 二段跳、两处检查点、荆棘死亡与复活，收齐 13 枚光晶，抵达信标并重开 | 41 | 8 |
| Willowmere · RPG | 村落与桥梁通行、NPC 对话、主线遗物、药师支线、背包、交付与任务完成后的探索 | 7 | 16 |
| Ion Drift · Space Shooter | 穿过两组敌阵、攻击第三波无畏舰、施放 Nova、胜利并重开 | 7 | 9 |
| Reactor Lockdown · Top Down | 在机组掩体间移动、独立瞄准与开火、炸弹、三波战斗、胜利与重开 | 6 | 9 |
| Aurel Material Pavilion · Rendering | 切换六个机位、观察雕塑、五档粗糙度和五档金属度，检查反射特写及环绕机位 | 3 | 9 |
| Periapsis · UI | 三个目标切换、鼠标与键盘操作原生菜单、扫描归档、清除和返回 | 8 | 9 |

计数表示测试驱动记录的检查组及保留截图。一组可包含连续多项操作。全部七个进程正常退出；运行日志中的 `[ERROR]` 条目为零。运行期间临时隔离生成工程的 Assets、Library 和 Config，并核对发布包字节与来源文件。七款共核对 374 份源文件。套件指纹为 `4adf6894548a9cae3a8adb9ebb519fa14ea6f4466039b4497098431fc7850b36`。

## 原始证据与复核

证据目录为 `F:/AiluEngine/TestArtifacts/S5Quality/20261129-01`。其中 `index.html` 可切换旧版与本轮实机截图，也可直接打开工程、Player 和逐模板记录；`FINAL-ACCEPTANCE.json` 记录每个发布包的完整路径、文件清单摘要、通过项与截图路径，独立视觉评审保存在 `REVIEW.md`。

- FirstPerson、RPG、两款射击与 UI 使用 `qa/delivery-seven` 的包和 `qa/delivery-play` 的记录。
- Platformer 使用同一批次的包及 `qa/delivery-lantern` 的记录。此前驱动在胜利后等待移动而超时，保留原始失败报告。
- Rendering 使用最后调整反射机位后发布的 `qa/gallery-ship` 和 `qa/gallery-ship-play` 的记录。较早的三组摄影棚光照与陶器视角保留作迭代对照。
- 创建测试、静态内容检查、GameUI 运行时回归、Debug 目标及全量构建日志见 `qa/final-eight.log`、`qa/final-content-check.json`、`qa/final-sprite-ui.log`、`qa/final-tools-03.log` 与 `qa/final-debug.log`。

## 品质参照与边界

评审参照 Epic 官方基础模板的可辨玩法、可编辑场景、引导和反馈，将实际画面与旧模板逐项比较。独立评审确认最终粗糙度、金属度和抛光／缎面反射差异可读，七款均达到基础示例模板的展示门槛，本轮视觉范围内无遗留 P1。保留四项 P2：Ion Drift 弹丸偶尔进入 HUD 区域，Reactor Lockdown 自机对比偏弱，Willowmere 主角在密集背景中辨识度偏低，材质展馆局部反射过亮且装饰暗部偏重。[Epic 游戏模板变体](https://dev.epicgames.com/documentation/en-us/unreal-engine/variants-in-game-templates)

实际输入来自目标窗口的 Win32 键鼠事件；画面来自标准 Player。此轮没有真人手感评分、跨 DPI 检查、长期运行或 Release 性能数据。画面评审和运行测试的结论分别记录。
