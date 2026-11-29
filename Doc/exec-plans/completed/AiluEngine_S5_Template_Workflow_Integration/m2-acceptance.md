# M2　构建与实际交付

集中 build-debug；创建模板项目、复核独立 GUID、引用、startup scene 与 no-overwrite；用本轮默认选择器及正式 Player 套件实际打包试玩，重点验证 FirstPerson 相对输入、移动、墙交互、重置/退出。分别验证 Editor 会话隔离、原生消费者、临时资源、HUD 与 Widget 样式，记录运行层级与缺测。本地提交仅包含本任务变更。

证据根目录为 `F:/AiluEngine/TestArtifacts/S5Integration/20261129-01/`。以下路径相对此目录。

| 验收 | 证据与结果 |
| --- | --- |
| 模板创建与内容 | `templates/create-smoke-02.log`、`templates/final-content-check.json`。七份资产清单、正常创建、同名描述文件、现有设置、损坏输入与回滚通过。 |
| 真实 Launcher | `coordinator/launcher-light-01/` 与 `coordinator/launcher-final/`。两种主题实际展开八项菜单。在最终深色会话按 First Person → Create Project → Open Project 进入 S5FirstPerson，场景含七个对象和 SampleHUD，正常退出。 |
| Editor 写入 | `isolation/state-02/result.json` 及目录内前后清单。A/B/A 三次真实进程各自保存配置、Dock 布局和 Widget，退出码均为 0，另一配置目录和 918 个源文件的字节、大小及修改时间均未变。默认用户目录用源码契约检查，运行时使用显式隔离目录。 |
| Widget/HUD | `hud/validation-frozen.log` 和 `hud/runtime-frozen.log`。50 项文档检查通过，场景 HUD、脚本重载和销毁、两种主题下实例样式克隆和重新打开通过。样式检查比较运行时解析值。 |
| SDK 与临时资源 | `sdk/run-20261129-193828-723/result.json` 及其中六份用例日志。独立消费者仅从 Engine/Inc 编译，CPU、真实 miniaudio 三维播放和离屏场景成功；动态注册、并发读取、冲突与重开释放通过。错误服务和管线初始化顺序有调用点诊断。 |
| 崩溃定位 | 同一套件的 handled exception 保留尾日志和函数、源文件、行号。致命断言以预期 Windows breakpoint 码退出，首次栈可定位至模块 + RVA，独立复跑取得源码行。即时符号解析仍受 PDB 与 DbgHelp 可用性影响。 |
| 冻结构建 | `coordinator/targets-frozen.log` 与 `coordinator/build-frozen.log` 均完成。标准 Debug Player 套件 ID 为 `65b6d5171e2a5568e1d3006faac96d91cd5050bdccbd49cd1bd901816cd951bc`。 |

首次独立运行模板 CPU smoke 时工作目录位于 checkout，已有空文件 `FileAppender_log.txt` 的修改时间被刷新，内容仍为 Git 记录的 0 字节。正式重跑在 F 盘专用目录进行。Editor A/B/A 清单针对 Editor 进程自身的读写行为。

### 七个模板的标准 Player

`templates/matrix-prepare-01/matrix-preparation.json` 记录七个成功发布的独立工程。每包单独调用 AiluBuild Verify。FirstPerson 的 descriptor、Assets、Config、Library/AssetDatabase.json 从 Launcher 创建的 S5FirstPerson 校验哈希后复制到验收工程。下表记录在独立包里观察到的输入和输出。

| 模板 | Cook 资产 / 包文件 | 普通输入与画面 |
| --- | ---: | --- |
| Space Shooter | 105 / 458 | D 移动飞船，Space 发射，捕获画面可见飞船和弹体。 |
| Top Down Shooter | 106 / 459 | 自然受伤和死亡后，R 重开、D 移动、Space 发射。HUD 显示生命和分数。 |
| Platformer | 104 / 456 | D 移动、Space 跳跃、R 重开。截图中角色离地，可见平台和终点。 |
| First Person | 95 / 443 | 双轴相对鼠标与键盘转向，Esc/Enter、重置与墙体碰撞。向地面按 E 不触发，向墙按 E 后指示器升高，HUD 显示 Wall switch ON。 |
| Rendering Showcase | 96 / 442 | Space 在三处相机机位间切换；画面可见反射球、彩色几何体、地面及当前机位名称。 |
| RPG | 101 / 451 | E 对话、Enter 领取物品、I 打开物品栏、交还信物并完成任务。 |
| UI Showcase | 94 / 441 | M 打开菜单、Enter 激活、Tab 切换焦点、Esc 关闭。Apply 后进度条显示 75%。 |

截图为标准 Player 的生产捕获，键鼠来自前台绑定的 Win32 SendInput。FirstPerson 保留 S5 原有的行走与射线机关范围。包使用 Debug/x64，Release、硬件键鼠手测和帧率基准不在本轮覆盖内。

最终统一结果位于 `templates/matrix-play-05-final/matrix-player-report.json`。七个包按表中顺序单独启动，所有操作检查通过，七个 Player 的 normal_exit 均为 true、exit_code 均为 0。每个项目的 `probe/captures/` 下包含原始 PNG；汇总中的视觉观测来自对实际 PNG 的另行查看。

首轮 Top Down 因准备窗口时角色已自然死亡，后续用正常 R 重开后再执行移动测试。FirstPerson 首次退出的桌面剪裁已恢复，但当前桌面窗口报告不显示指针。受控复验 `templates/matrix-play-04-first-person/first-person/template-player-report.json` 使用同一个普通箭头窗口，在 Player 启动前和正常退出后得到相同 HWND、前台窗口、可见标志与桌面剪裁。该次 12,000 个 raw counts 对应 1,440°，墙前止步于 z=-0.55。

六个 Lua 输入文件沿用已实际 Cook、执行和绑定哈希的字节，文件末尾有空白行；Git 的默认 whitespace 检查会提示这六处，其他空白检查通过。
