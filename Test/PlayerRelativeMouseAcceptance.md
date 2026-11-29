# 标准 Player 相对鼠标回归

`PlayerRelativeMouseAcceptance.py` 依赖外部冻结 IRON ROOM fixture；它不生成游戏，也不把 Editor 或固定步结果算作 Player 验收。
输入默认位于 `F:/AiluEngine/TestArtifacts/LuaRoomFPS/20261129-001/project`。跨机器复演需保留该目录中
`PreparePlayerRelativeMouseFixture.py` 的 `kInputs` 列出的 15 个文件，或用 `--fixture` 指定这些文件的独立副本。
准备脚本逐文件核对 SHA256，拒绝多出或缺失的 Assets/Config 文件；冻结目录只读。游戏不复制到仓库。

## 准备与正式打包

使用 Windows x64 Python。`$qa_root` 必须是 F 盘 TestArtifacts 下的全新目录。
运行下述脚本只准备副本，不启动 Editor/Player；Lua 输入 SHA 为
`765ab2908f67b3787e397fd42a9140519995d415b1d4414ebd77719f57247470`，适配后为
`5e6c0fac3ea76114ecfcb79773d41fa523f2f1713ba10656f7a72f1e909e13cb`（v2，包含同帧启用观察）。

```powershell
$repo_path='C:/Users/BoomBac/OneDrive/AiluEngine'
$qa_root='F:/AiluEngine/TestArtifacts/FPS-P0/replay-YYYYMMDD-NN'
py -3 -B "$repo_path/Test/PreparePlayerRelativeMouseFixture.py" --output $qa_root
$project="$qa_root/project/Room.ailuproject"
$build_tool='<本轮 build-debug 的 AiluBuild.exe 绝对路径>'
$engine_root='<与本轮套件匹配的 Engine/Res 绝对路径>'
$suite='<本轮正式 Player packaging 生成的完整 runtime suite 目录>'
$package="$qa_root/package"
& $build_tool build --project $project --profile development --engine-root $engine_root `
    --player "$suite/Player.exe" --engine-config "$suite/EngineConfig.json" --output $package `
    --report "$qa_root/build-report.json" --build-id relative-mouse-qa --no-build-player
if($LASTEXITCODE -ne 0) { throw 'Official AiluBuild failed; preserve the report and resolve before runtime acceptance' }
```

正式套件必须来自本轮 Debug 构建及 packaging target，保留 RuntimeSuite/component identity 和依赖清单；不得手工拼接或替换 DLL。
副本只复制项目输入及 AssetDatabase，不复制旧 Build、Intermediate、Saved、shader cache 或旧运行结果；严格 profile 由正常 Cook 生成依赖。
新包入口是 `project://Scenes/Room.almap`，原生窗口参数来自原项目配置，验收脚本不缩放窗口。

## Lua 适配和观察契约

准备脚本唯一修改 `Room.lua`：Enter 开始/恢复调用 `input:set_relative_mouse_mode(true)`；Esc 暂停、R 重开、离开 playing、销毁时设为 false。
删除旧样例跳过前 3 帧 look 的补偿，让引擎的激活帧抑制直接接受验证。游戏地图、血量、速度、射击和胜负逻辑保持输入 fixture 的值。
普通 Lua 每帧经 `gameplay.emit_event('room_qa', payload)` 发出观察数据，生产 `PlayerRunProbe` 只读记录到 `events.jsonl`：

```text
ROOM_QA frame=123 state=playing active=true requested=true mx=120.00000 my=0.00000 yaw=0.30000000 pitch=0.00000000 x=0.0000 z=-9.0000
```

`frame` 是 Lua 更新序号；`state` 为 ready/playing/paused/won/lost；`active` 和 `requested` 是新 Lua getter 的真实返回；
`mx/my` 是 LookX/LookY action 读取值，相对模式中为本帧累计 raw counts；`yaw/pitch` 是实际用于相机的弧度；`x/z` 为普通移动结果。
失焦时 `active=false`、请求保留 true；回焦可重捕获。该事件不改游戏状态，脚本不调用 gameplay.step 或动作覆盖 API。

v2 在自然 Enter 分支额外发出 `room_relative_transition`，所有值来自该次 Lua 更新内真实 API 调用：

```text
ROOM_RELATIVE_TRANSITION from=paused frame=123 before_x=40.00000 before_y=0.00000 after_x=0.00000 after_y=0.00000 ok=true active=true requested=true
```

runner 在 ready 和 paused 两种菜单用单个 SendInput 数组发送相对 MOVE(40,0)+Enter-down，要求 Lua 启用前至少一轴非零、
setter 返回 true、启用后两轴为零，并检查该更新用于相机的 yaw/pitch 未跳变。若调度把输入分到不同应用帧，只用普通 R/Esc
重回相应菜单，最多 6 次；没有非零启用前样本则失败，不能将未触发边界算通过。Enter-up 受同一释放清理保护。
本轮现成项目为 `F:/AiluEngine/TestArtifacts/FPS-P0/20261129-01/player-qa/fixture-v2/project-v2/Room.ailuproject`；
可用准备命令追加 `--project-name project-v2` 生成同名目录，旧 v1 项目保留但不用于最终回归。

## 执行与结果

桌面/GPU 验收串行运行。Player 使用 PID/HWND 绑定和逐次前台检查，输入为普通 Win32 SendInput，属于合成原生输入；不代表物理鼠标或人工视觉验收。
焦点切换只使用脚本自建、无业务副作用的 Tk 空白窗口；未知前台或 `$qa_root/STOP` 文件立即停止后续输入，不主动抢回前台。
停止和异常清理只为本脚本已按住的键/按钮发送释放事件，不发送新的按下、移动或其他业务动作；前台变化也不跳过释放。
进入任何源目录隐藏或写入前，runner 拒绝已有输出目录，并校验 15 个项目输入（Lua 使用适配后 SHA）；失败重跑必须换新的输出目录。

```powershell
py -3 -B "$repo_path/Test/PlayerRelativeMouseAcceptance.py" --package $package --output "$qa_root/run-01" `
    --verify-tool $build_tool --source-project "$qa_root/project"
```

Runner 先完成只读输入预检，临时隐藏副本 Assets/Library/Config，再复制并静态 Verify 包、绑定包内 Lua 与源副本 SHA；finally 恢复且核对字节 inventory。
生产 Player 在独立日志、probe、用户数据和 cache 下运行。程序结束只清理自己创建的 Popen 实例，不停止其他 Player/Editor。
若环境需要允许额外桌面 DLL，可显式重复 `--desktop-module <absolute-path>`，报告记录其 SHA；不能用它替换 suite 声明的组件。

`run-01/relative-mouse-report.json` 分项保存静态验证、模块身份、Lua 字节、多圈同向 yaw、无桌面边缘停滞、逐帧 raw counts 守恒、
垂直输入、Esc 光标释放、菜单视角冻结、恢复首帧、失焦释放/回焦、重开、普通 D 键移动/左键开火，以及活跃捕获下正常退出后的桌面光标。
生产捕获位于 run 的 probe 子目录，需另行打开实际 PNG 核对渲染；`visual_review=PENDING`、`physical_mouse_tested=false` 不得改写为人工或物理输入通过。
报告中的 source_restored、原始包 inventory 不变和 normal_exit 必须成功；运行失败保留该轮证据，修复后选择新的 run 输出目录。
