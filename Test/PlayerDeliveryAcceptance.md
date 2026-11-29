# Player 交付最短复演

本说明对应 M5 的 Neon Survivor 公共创作与普通 Player 输入验收。各层分别保留结果，不以静态 Verify 或 Editor 动作代替实际 Player。
当前 M5 因用户指出 UI 未铺满窗口而重新验收，历史功能通过记录保留；本页最终结果随当前分层索引更新。

## 环境与证据目录

使用独立 player-delivery 分支、Windows x64 Python、Pillow 和当前 Debug 产物。构建遵循现有隔离工作区配置，仅使用
`cmake --build --preset build-debug`；本文不创建新 preset。GPU/桌面验收串行执行，原生输入期间保持 Player 前台，失去前台立即停止。

以下 PowerShell 变量需指向本轮实际产物；`$run_root` 必须全新，测试输出均在 F 盘，不复用旧截图、日志或 ready 文件。

```powershell
$repo_path='F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647/worktrees/player-delivery'
$artifact_root='F:/AiluEngine/Parallel/ai-peripheral-wave3-edab2647/artifacts/player-delivery'
$run_root='F:/AiluEngine/TestArtifacts/player-delivery-authoring/m5/replay-YYYYMMDD-NN'
$fixture_tool="$artifact_root/out/test/bin/x64/debug/PlayerDeliveryFixture.exe"
$editor_tool="$artifact_root/out/editor/bin/x64/debug/Editor.exe"
$build_tool='<本轮 AiluBuild.exe 的绝对路径>'
$player_tool="$artifact_root/player/out/player/package/x64/debug/Player.exe"
$fixture_root='F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/project'
New-Item -ItemType Directory -Path "$run_root/projects" -ErrorAction Stop
& $build_tool --version-json > "$run_root/ailubuild-version.json"
```

`$player_tool` 使用正式 Player 打包目标生成的完整 runtime suite；保留其 suite/component identity、依赖清单及哈希。
不能用手工拼接的 DLL 集合、自定义宿主或换过组件的目录代替。Editor session 中的 `editor_version`、`componentIdentity`、
`engineIdentity` 由作者报告记录；Player 初始化与独立进程模块检查还会核对包内版本、路径和 SHA。

## 四个 Empty 项目及公共创作

`PlayerDeliveryFixture` 是已入库的轻量 API 工具，仅调用 `CreateProjectFromTemplate`。创建四个不同目录：

```powershell
foreach($project_name in @('NeonNormal','NeonCreateLoop','NeonUpdateLoop','NeonDestroyLoop')) {
    & $fixture_tool "$repo_path/Engine/Res/ProjTemplate" "$run_root/projects" $project_name
    if($LASTEXITCODE -ne 0) { throw 'Empty creation failed' }
}
```

逐个用真实 Editor 打开对应 `.ailuproject`，指定 `--scene project://Scenes/Main.almap --automation-grant=all`。
等待该项目 `.ailu/editor_session.json` 的 PID 等于本次 Editor PID；不能借用另一个项目或旧 session。
Editor 启动所需依赖 PATH、独立 dock/config、退出与配置恢复参照文末证据 runner；不要直接复制旧项目、资产数据库或 Profile。

每个项目执行以下作者命令，分别替换名称及 `normal/create-loop/update-loop/destroy-loop`：

```powershell
$project_dir="$run_root/projects/NeonNormal"
$project_file="$project_dir/NeonNormal.ailuproject"
$session_path="$project_dir/.ailu/editor_session.json"
python -u "$repo_path/Test/PlayerDeliveryAuthoring.py" --project $project_file --session $session_path `
    --fixture-root $fixture_root --output "$run_root/authoring-normal" --variant normal
python -u "$repo_path/Test/PlayerDeliveryAuthoring.py" --project $project_file --session $session_path `
    --fixture-root $fixture_root --output "$run_root/editor-actions" --validate-actions `
    --authoring-report "$run_root/authoring-normal/authoring-report.json"
```

作者链路只允许六张 PNG 作为初始输入复制，资产使用公开 `asset.create`、recipe preview/apply、脚本写入和 `scene.save`。
五个 Widget、Input、纹理、Sprite、Lua 和 Scene 从新目录登记；不手改 DB/Profile。
normal 适配六个 typed 资源引用及公开 UI 画布配置：`scale_with_screen_size`、1280×720 reference、match=0.5。
保留 Widget 几何、冻结 28 文件、seed 7019、平衡与 90 秒规则，记录原始/适配 SHA 及逐字可逆差异证明。
三个受控项目同样完整创作游戏，再追加对应生命周期死循环；分别记录变体 SHA，不宣称其与正常源码可逆一致。

动作层先验先检查普通 Editor Play 就绪和菜单，再以公开固定步动作验证移动、Dash、暂停冻结、升级冻结及选择恢复。
它是 Editor 动作证据，不能算普通 Player 输入。结束停止测试运行、恢复场景，不保存测试 clone；关闭本次 Editor 后再打包。
Empty 模板自带 `windows_development`，严格动态引用策略、Main 启动场景和空 `additionalAssets`；作者报告必须证明附加根为空。

## 已有项目的 UI 布局更新与复验

冻结 Lua 原先显式 `constant_pixel_size`，1280×720 控件在1600×900窗口内保持原像素。引擎语义不变，示例通过公开缩放和设计分辨率 API 适配。
已有项目用新的当前 Editor session 调用以下命令；必须指向该项目之前成功的公开作者报告，不创建替代资产、直接改 Lua 或重写数据库/Profile：

```powershell
python -u "$repo_path/Test/PlayerDeliveryAuthoring.py" --project $project_file --session $session_path `
    --fixture-root $fixture_root --output "$run_root/viewport-update-normal" --update-viewport-layout `
    --authoring-report '<该项目原公开作者报告绝对路径>'
```

更新前按旧 Lua SHA 和允许适配逐字核验，通过 `asset.write_script` 与 `scene.save` 更新，记录旧报告摘要、新 Lua 摘要和全部原资产 GUID。
三个超时反例保留其受控 callback；四项目均需重新走正式 Build。重新执行 Editor 动作先验时绑定新的作者报告。

```powershell
python -u "$repo_path/Test/PlayerDeliveryLayout.py" --package $package_dir --output "$run_root/layout-normal" `
    --verify-tool $build_tool --authoring-report '<新的作者报告绝对路径>' --source-project $project_dir
```

布局driver的 `--legacy-menu` 可显式指向本轮保留的旧1600×900原生截图（固定SHA反例）；默认路径位于上文证据根的e2e-normal-06。跨机器复演需同时提供该冻结PNG，不能用人工resize图片替代。

布局复验使用生产 Player 捕获，分别检查1280×720、1600×900、1920×1080的实际 HUD、菜单居中和底部提示，再恢复1600×900，
用真实鼠标点击缩放后的开始按钮并确认新 run_start/playing。尺寸矩阵是显式 resize 测试；普通配置 smoke/E2E 保持原窗口尺寸另报。
本示例签收范围为上述16:9尺寸，不作任意宽高比布局认证。桌面扩展参数同下面 Smoke/E2E，原生失去前台立即停止。

## 正式 Build 与独立静态 Verify

对四个项目分别执行，使用唯一 build ID、报告及输出文件名。以下以 normal 为例：

```powershell
& $build_tool build --project $project_file --profile windows_development --engine-root "$repo_path/Engine/Res" `
    --no-build-player --player $player_tool --build-id replay-normal-01 --report "$run_root/build-normal.json"
if($LASTEXITCODE -ne 0) { throw 'Public package build failed' }
$package_dir="$project_dir/Build/Windows-x64/windows_development"
& $build_tool verify --package $package_dir --report "$run_root/verify-normal.json"
if($LASTEXITCODE -ne 0) { throw 'Independent static Verify failed' }
```

Verify 必须读取已提交的包并返回成功，静态报告中的 runtime 保持 `not_run`。
历史 M5 的 Windows 暂时性 `COMMIT_FAILED / Access denied` 没有记录占用者。后续 IRON ROOM 复现中，
Restart Manager 定位到实时扫描服务暂时占用 Stage 内的 `Engine_d.dll`，约 2.51 秒后释放。当前发布使用有界退避；
持续占用仍可导致真实发布失败。发布锁、诊断和回滚契约见[构建身份与套件](../Doc/architecture/build-identity.md)。
失败时不发布候选，保留失败报告，使用新 build ID 重新走公开 Build；禁止手动 rename 失败 stage 冒充成功包。

## 通用 Smoke 与三个超时负例

正常 Smoke 私有复制同一包、重新独立静态 Verify，再检查 loading/init/首个有效生产帧/正常退出：

```powershell
python -u "$repo_path/Test/PlayerDeliverySmoke.py" --package $package_dir --output "$run_root/smoke-normal" `
    --verify-tool $build_tool --expected-scene project://Scenes/Main.almap `
    --expected-script-log 'NEON_READY: menu, native UI, input and sprite simulation initialized'
```

三个受控包分别用相同 CLI 换包和全新 output，追加：

| 受控源码 | 参数 | 预期 |
| --- | --- | --- |
| `on_create` 死循环 | `--negative init --init-timeout 10` | init 超时，不能进入成功首帧 |
| `on_update(dt > 0)` 死循环 | `--negative first-frame --first-frame-timeout 10` | Init Tick 0 可过，首帧超时 |
| `on_destroy` 死循环 | `--negative exit --exit-timeout 10` | 正常菜单首帧可过，退出超时 |

检查 `result.json` 的准确 phase、`reason=timeout`、受控进程清理及包字节未改；负例 CLI 成功表示观察到了预期失败，不表示游戏运行通过。
最早 GPU frame 0 的黑图保留为拒绝证据。默认 60 秒首帧期限内可继续请求后续生产 PNG，必须同 PID/run/session、Present 已完成，
非黑比例至少 `0.005`、亮度空间方差至少 `0.5` 才是 first-valid；这仍需父级对已知场景做视觉审查，不能只凭阈值宣布视觉通过。

## 普通 Player E2E 与源码隔离

```powershell
python -u "$repo_path/Test/PlayerDeliveryE2E.py" --package $package_dir --output "$run_root/e2e-normal" `
    --verify-tool $build_tool --authoring-report "$run_root/authoring-normal/authoring-report.json" --source-project $project_dir
```

`HiddenSources` 只移动显式指定的、本任务 F 盘私有项目的 `Assets/Library/Config`，在 finally 恢复并比较全树字节。
不能对主工作区或冻结输入执行隐藏操作。运行期间源码不可用；实际包 manifest、Script sidecar SHA、Scene/Script/实体 GUID 都须绑定作者报告。
使用包中普通配置、真实前台 `SendInput`，不注入固定步或改游戏：菜单、移动、短窗 Dash 增益、暂停/升级冻结、失败后同进程重开、
实际累计 **90 game 秒**胜利后同进程重开。不是等待 90 墙钟秒。正常退出后检查本次新日志，记录 SHA，缺失日志或 ScriptSystem 错误均失败。

默认严格拒绝包外非系统 DLL。本轮显式记录 MacType 三个字体 hook 与搜狗输入法五个动态组件；完整路径和 SHA 见证据根 `desktop-modules.json`。Smoke/E2E 使用：

```powershell
$desktop_modules = Get-Content "$run_root/desktop-modules.json" -Raw | ConvertFrom-Json
$module_args = foreach ($module in $desktop_modules) { '--desktop-module'; $module.path }
# 在 Smoke/E2E 命令末尾添加 @module_args；使用本机实际观察且已核对的扩展，不能照搬其他机器的 DLL。
```

每项按绝对路径和启动前 SHA 固定并记录，运行中变化仍失败；默认不豁免任何包外模块。已声明 runtime suite component 无法使用此例外，
实际已加载运行库必须来自字节匹配的包内路径，正常退出前再次复核。

## 输入边缘回归

`InputButtonEdgeSmoke <fresh-F-artifact-root>` 经真实 DLL/backend 验证帧间短按 Performed、实际松开值/轴零、消费、override、processor、
Hold 和 modifier 边界；无窗口或 SendInput，不能代替 Player E2E。集中构建将该 target 与当前 Player/Editor/工具一起加入 `build-debug`。

## 本轮证据与结果边界

最完整启动、清理和逐阶段重演脚本在
[本轮证据根](F:/AiluEngine/TestArtifacts/player-delivery-authoring/m5/run-20261128-01)：
`editor-runner.ps1`、`editor-actions-final-runner.ps1`、`final-builds.py`、`runtime-basic-final-02-runner.ps1` 及对应报告。这些是本轮 artifact runner，未作为仓库工具交付。
重演时更新到全新路径和当前产物，不覆盖历史记录。最终分别报告源码/编译、公共作者、Editor 动作、静态 Verify、runtime phase、PNG 数值、
父级视觉审查与普通输入结果；以各阶段当前报告为准；早先构建、首帧或部分输入结果不能宣布整个 M5 通过。

UI反馈前的功能签收（布局范围结论已重新开启）：build04、输入25/套件34/交付47/静态82、当前Editor先验、四包正式发布、smoke05与三超时反例均通过。
e2e-normal-06在PID23276取得90.00秒胜利→重开→42.93秒hp0失败→重开并正常exit0；九PNG数值与父级关键状态审查通过，源与原包字节保持。
验收索引为证据根 `acceptance-final.json`，图像签收为 `visual-review-final.json`；策略中途失败的04/05原始报告继续保留为FAIL。

## UI 布局反馈后的验收状态

正常新UI经公开m5-ln1正式发布：verification03静态82、layout-normal-03三尺寸/鼠标、smoke06、e2e07同PID49032的90秒胜利与41.57秒失败/两次重开均通过。Editor最终更新03及动作viewport01通过。旧图像审查遗漏画布覆盖，不作新UI签收证据。

三个超时反例是独立、不可变的测试fixture，保留初次公开发布的m5-fi1/ff1/fx2及其原作者报告；本轮SDK仍完全相同。
immutable-negative-bindings.json核对原全树inventory与callback相等，并证明新版私有项目仅多UI两调用。用当前runner在全新目录复验这些原正式包，不能把其旧UI图用于新正常包布局签收。
曾扩展为必须重发布反例UI版本，但该要求不属于原M5超时AC；范围纠正见progress D36。新版反例UI发布失败明确保留为FAIL，Windows目录提交拒绝原因仍未知，不宣称修复。

显式resize可出现新尺寸但旧UI几何的过渡帧；布局driver保留拒绝帧，并在原30秒/20捕获上限内等待全部几何条件同时通过。
这不改变初始正常配置的严格布局判断，也不声明每个resize过渡帧的时序认证。

最终冻结负例复验：runtime-negatives-02以与正常默认一致的init120/first-frame60/exit30预算准确观察三个预期timeout，原全树SHA与源目录保持，static passed/runtime failed。
最终图像sidecar为visual-review-ui-final.json（15PNG数值/13张父级查看），总索引acceptance-final.json。所有原始失败与UI反馈前报告保留。
