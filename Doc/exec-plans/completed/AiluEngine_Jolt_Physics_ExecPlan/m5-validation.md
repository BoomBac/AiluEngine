# M5 — Editor Workflow and Delivery Validation

## Gate / Scope

**Passed — 2026-11-07**（2026-11-06 开始执行）。M5.1–M5.6 的关键正确性、原生编辑、交付与限定视觉验收完成；整个 Jolt 计划完成。
仅验收基础形状、当前限制下的 Physics3D 和本报告列出的界面/fixture；不宣称全 Editor 主题、性能、全部高速组合或跨平台通过。

## Environment and Provenance

- Checkout：`C:/Users/BoomBac/OneDrive/AiluEngine`；入口 HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
  入口有 M0–M4 和其他工作树修改；HEAD 不是完整源码快照。未 reset、未修改第三方 SDK。
- Windows x64 / Debug / VS2026 MSBuild 18.12.2 / DX12；原生 UI 1920×1080、1280×720，DPI 96。
- Jolt v5.6.0，`e77f175595e64cb44218cc9d9d56fc365ad0e36a`，SDK checkout clean，仍只允许零 worker。
- 证据根：`F:/AiluEngine/TestArtifacts/jolt-physics-m5-20261106-001/`。以下证据路径均相对该目录。
- `head.txt`、`initial-status.txt` 保存入口；`source-manifest.csv`、`binary-manifest.csv` 保存最终源码/生成文件/二进制 SHA256。
  各运行自己的 provenance/launch JSON 保留实际 EXE、Engine、资产、命令和范围；不同 Editor 二进制证据不混称为同一次运行。

最终 Engine：`BFCABABF0CCD2C96B50F0554A6F2CE69E8283B7D37B62BE0BC4F48EDA824C2FA`。
最终 Editor：`2556BD6005C67F57A8B18BC356E2C160F054F11E1C1FA713230F80836EBF6F9D`。
最终 Player：`DE31BD5723CD150E6F2CF5F0BCF16B4D47A500EC6BB9AEDB8759DFED9ED1976B`。

| 证据 | Editor / Engine 来源 | 范围 |
| --- | --- | --- |
| `native-03` | Editor `5C1554D8…`、Engine `B01730BE…` | 双主题字段操作，未包括后续 Prefab 持久化修复 |
| `native-prefab-03` | Editor `0C758533…`、最终 Engine `BFCABABF…` | 双主题 Save/relaunch、Apply/Revert 与身份 |
| `delivery-final/Editor-01` | Editor `0C758533…`、最终 Engine | 真实 Application 600 步和最终静帧；后续仅 Editor Toolbar/Pick 代码变化 |
| `modes-final-02`、`temporal-final`、`toolbar-themes-final` | Editor `1515247E…`、最终 Engine | 直接 Toolbar、debug draw、96 帧；后续仅红叉 Y 坐标修正 |
| `marker-final` | 最终 Editor / 最终 Engine | 最终红叉投影、拒绝/恢复 body、自然退出 |
| `delivery-closure` | 最终 Player / 最终 Engine | 正式包、600 步及普通无 runner 启动/关闭 |

## Implementation / Internal Steps

| 步骤 | 调用链核对和最终改动 | 结果 |
| --- | --- | --- |
| M5.1 | 单/多选复用 GUID 重取的 MultiComponentEditor/InspectorPropertyCommand；raw Play owner 用 Scene lifetime token；物理增删独立配置命令 | Passed |
| M5.2 | 完整配置、延迟提交/范围拒绝、只读速度、非 Dynamic mass 禁用；Prefab override/Undo；物理 header enabled 不再绕过事务 | Passed |
| M5.3 | applied description + World pose；编辑态首帧注入/LateUpdate 同步；Kinematic 零步编辑；三形状/center/axis/sensor/invalid | Passed |
| M5.4 | 原生 Pause、Step、Simulate/Exit Sim、Stop；双主题字段及真实 Prefab 保存/重启；补 local GUID 持久化、Apply 资产 snapshot | Passed |
| M5.5 | 共用实际资产/600 步 runner；普通 Player 自身进入 gameplay；正式打包带 Jolt LICENSE；销毁 pipeline 前 join/等 GPU | Passed |
| M5.6 | 回归/Debug/OFF 编译、分层图像和时序审查、架构与来源、保留用户 dirty 工作及归档 | Passed |

没有清理通用 Collision API：TransformGizmo 仍实际调用线段最近点、射线/平面和射线/OBB。
旧 PhysicsSystem 无生产注册/外部积分调用，保留公开兼容入口和新 System 防重复模拟 guard。

## Commands and Build Results

实际构建从 checkout 执行，仅使用 build-debug；没有 build-develop。

```powershell
cmake --build --preset build-debug --target Editor Player InspectorMultiEditSmoke Physics3DDeliverySmoke Physics3DSceneSmoke Physics3DGameplaySmoke Physics3DSerializationSmoke Physics3DWorldSmoke Physics3DFaultSmoke Physics3DScriptSmoke Physics3DRetirementSmoke JoltSdkSmoke
cmake --build --preset build-debug --target Physics3DSerializationSmoke InspectorMultiEditSmoke Physics3DSceneSmoke Editor Player Physics3DDeliverySmoke
cmake --build --preset build-debug --target Physics3DNoLuaCompile
cmake --build --preset build-debug
```

最终相关构建：`build-final-prefab-02.log`、`build-closure-targets.log`、`build-player-closure-final.log`、
`build-debug-sealed.log`、`build-no-lua-final.log` 均 exit 0。codegen 正常生成 `_prefab_entity`，未手改生成文件。
部分仅 Editor/Player/Test 的迭代命令附 `/p:BuildProjectReferences=false`，复用已验证且未修改的 Engine；
最终正常依赖构建及完整 Debug 已覆盖，不用该选项跳过未验证的 Engine 修改。

运行命令、cwd、退出码和哈希见 `run-sealed.py`/`sealed-results.json`、`run-final-minimal.py`/`final-minimal-results.json`。
原生可复现入口 `Test/Physics3DEditorAcceptance.py`；Prefab、模式、连续帧与分析 driver 均保存在证据根，失败轮次未覆盖。

最终交付采用 `Physics3DDeliverySmoke generate/run/package`；package 路径经真实 `PackageBuilder::Execute`，不手拼 DLL。
实际应用命令分别为：

```text
EditorRuntime-numeric/Editor.exe delivery-final/Project/JoltDelivery.ailuproject --scene project://Scenes/JoltDelivery.almap --physics-validation delivery-final/Editor-01
delivery-closure/Package/Player.exe --physics-validation delivery-closure/Player-01
delivery-closure/Package/Player.exe
```

命令中的路径实际均为 F 盘绝对路径；详见各 launch/provenance。第三条由自有 PID 的原生 WM_CLOSE 请求正常退出。
缓存种子来源已记录，仅减少冷启动，不产生性能结论。Player userDataRoot 指向隔离 F 盘目录。

## Correctness and Native Acceptance

| 用例 | Expected | Actual / Status | Evidence |
| --- | --- | --- | --- |
| 五箱堆叠 | 600 步，19 bodies 不变；有限、不穿地；底层 y>=0.47m，逐层/总高范围；尾120步每箱峰峰<0.03m、末速<0.05m/s | y=0.499900609/1.49874568/2.49845791/3.49836016/4.49813128m；峰峰/末速全0；PASS | `delivery-final/Cpu`、`delivery-final/Editor-01`、`delivery-closure/Player-01` |
| 共享玩法 | sphere/capsule、平台/rider、sensor、过滤、CCD、query | sensor 1/46/1；ray3.5m、sphere cast3.25000024m；所有原始断言通过 | 同上 trace/summary |
| 三方一致 | 预设位置/距离容差1e-4m；600行，计数完全相同，原硬阈值不变 | 所有 trace 数值最大差0、summary逐字节相同；PASS | `delivery-closure/cross-runtime-comparison.json` |
| 产品实际生命周期 | 正常 frame loop，600步后自然关闭，SDK hook allocation/errors=0 | Editor/Player exit0，alloc/errors0；PASS | 各 `lifecycle.json` |
| 普通 Player | 无 physics-validation runner；生产启动自身进入 Play；原生关闭无残留 | 启动标记出现→WM_CLOSE→exit0，无残留；PASS；该模式未声称数值/SDK计数 | `delivery-closure/Ordinary-01/ordinary-result.json` |
| 基础字段原生 | Light/Dark 添加/编辑、mass Undo/Redo、非法值、只读速度、Static mass、shape/center/axis、删除撤销、多选friction一撤销 | 各24/24、各234条真实输入、body19→21；两实例自然exit0；PASS | `native-03/field-summary.json` |
| Prefab 原生 | Save→关闭→真重启回读；Apply/Revert/资产UndoRedo；Scene/local/asset GUID独立且保持 | Light12/12、Dark15/15；关闭后identity17/17；最终scene/definition mass5，override清空；PASS | `native-prefab-03/identity-audit.json` |
| Pause/Step/modes | 暂停稳定；一次Step恰推进1；Play/Stop和Simulate/Exit真实状态 | steps42稳定→43稳定；恢复edit，无simulation failure；PASS | `modes-final-02/report.json` |
| 新 Toolbar 两主题 | 1280×720无组内/左右重叠；真实Simulate/Pause/Step/Stop | Light/Dark均通过；DPI96；已打开两张原图；PASS | `toolbar-themes-final/report.json` |
| debug readback | applied config不吞未提交edit；三轴capsule、旋转/center、退化sphere；1e-5 pose/1e-3表面距离 | 6条SDK ray oracle，编辑0步/暂停target正确；PASS | `Physics3DSceneSmoke-final/run.log` |
| debug实际画面 | selected solid绿、sensor青、offset/axis正确；invalid无正常形状、红叉可见；撤销恢复body | 已打开原图，count20→19→20；最终红叉投影在实体原点且不被mesh遮挡；PASS | `modes-final-02`、`marker-final/evidence` |
| 最终CPU回归 | 资产/Prefab、Scene/2D、Inspector正常 | Serialization6组（两轮真重载）、Scene7组、Inspector6组 exit0；PASS | `final-minimal-results.json` |
| M0–M4回归 | SDK/World/Fault/Scene/资产/Gameplay/Lua无未解决失败 | 八进程全部exit0；OFF生产源码+公共consumer最终编译通过；PASS，OFF不是整套产品运行 | `sealed-results.json`、`build-no-lua-final.log` |
| render退休 | runtime/temporary各10次，join后释放 | 20次通过；D3D12 ERROR/CORRUPTION=0，world/sdk allocation/errors=0；不含图像认证 | `retirement-sealed/summary.txt`（该轮Engine B01730BE…） |

相同资产输入 Scene SHA：`EABAFF5072367FDE9D05CDC8735BDFE5F1C4664745F10D6D51FC368032D2364E`。
Editor Finalize 的正常重存会改变隔离源 JSON 字节，输入前/退出后 SHA 分别记录；正式包保留原始输入，未混用重存文件冒充同一输入。

## Capture, Image Analysis and Visual Review

- `GizmoPass` output、camera ordinal0；固定 Scene camera `(5,6,-12)`、pitch20°、yaw0°、AA None；1280×704。
- 原生 teleport 把 Capsule 放到 y=4m 后暂停，先采静止8帧，再原生 Resume 采下落96帧；teleport 不纳入普通连续运动判定。
- 静止 engine frames31727–31734；运动31763–31858；均 capture_index 连续、engine_frame gap=0，PNG可读且尺寸一致。
- ROI `[370,20,610,650]`，绿色轮廓/轴标记质心：静止峰峰0px；下落净位移161.1199px；最大相邻回退0.69393px。
  分析前固定门槛分别<=1px、>=20px、<=2px；全部通过。运动相邻 ROI RMS最大17.4169（8bit图像量，非物理误差）。
- 运动捕获耗时约6.95s，含控制和poll开销；仅描述加载中的该序列，不当成正常运行帧率或性能收益。
- 已打开 `temporal-final/falling-contact-sheet.png` 及原图，确认 Capsule 可见下落/落地，箱体无明显爆炸或倒退；
  与静止对照、frame manifest和数值证据共同给出此限定范围视觉 PASS。
- 已实际打开 Editor/Player 最终 Scene/window PNG，确认基本fixture可见；原生Light/Dark字段及Prefab原图无裁切。
  最终marker原图验证screen Gizmo使用bottom-left坐标，而非假定UI的top-left坐标。
- `analysis-contract.json`、`analysis.json`、完整PNG/manifest、RPC和OS输入记录均保留；transport、分析、实际看图分别记录。

## Failures, Corrections and Preserved Work

- 首轮Scene新增case AV：构建和最后补丁并发导致旧Scene.obj内容；Win32异常/反汇编留存。串行重建后7组通过。
- Inspector旧测试将右键当进入编辑；实际是context menu，改fixture为SelectAllText；不改生产右键语义。
- 首轮CCD严格小于错误拒绝等于同一float的合法墙边界，改为<=表达触墙；五箱阈值未放宽。
- v1 Editor/Player/CPU数值相同但Player纯天空；fixture漏MainCamera tag。新v2仅补tag，物理配置和CPU trace完全相同；失败图保留。
- 隔离Editor旧EditorConfig覆盖startupScene，首次未进runner即退出；后续显式--scene，不修改用户配置。
- 普通Player原先未EnterPlayMode，runner主动进入掩盖生产路径；修正常初始化，并在装runner前断言生产模式。
- Player原先在Application等待前delete自己pipeline；按实际owner顺序先停止recording/等GPU再释放，普通/验证退出均重新通过。
- Prefab保存丢local member GUID；补可选持久字段/capture/load及definition身份分离。缺字段空值兼容，不按名字猜旧映射。
- 本次Menu popup未接收原生hover/click，未扩改共享UI框架；最终新物理入口使用真实直接Toolbar按钮。失败模式记录保留。
- 原生driver遇foreground权限和Static Mesh展开导致字段屏外；改真实OS激活/正确折叠后复验，未改变业务门槛。
- 运行Editor诊断持canonical Engine PDB时link出现LNK1201；退出后独占open立即成功，最终构建/运行串行。
- 旧无runner driver首次缓存种错位置、等待过短，未取得权威exit码；失败不计PASS，最终正确userData cache和分段等待后exit0。
- 最终红叉起初被mesh遮住，改用真实投影的screen Gizmo；按源码top/bottom参数纠正Y方向并重抓最终图。
- Source `M_Default`/`StandardPBR` 被Editor自动重存：自动版本另存证据，再按入口精确备份恢复。
  `preservation-audit.json` 确认原dirty layout、配置、两材质、shader、RenderPipeline字节保持。
  全树diff-check仅报告用户原dirty sky_atmosphere.hlsl三处尾空格；未修该文件，限定diff-check exit0。

## Limits / Known Follow-ups

- selected/Pick控制debug显示；无独立all-body开关。World实际pose可比插值mesh领先不足一个fixed step；此行为已明确。
- 只验当前Windows Debug、基础形状、identity parent/unit scale及受限CCD；非零worker/复杂形状/父变换/缩放/跨平台/性能规模留后续。
- Pause/Step仅3D，不改变2D/脚本调度。现有Menu popup输入问题另行排查，新物理Toolbar不依赖它。
- 历史保存已丢失的Prefab local身份不能凭名字恢复；旧文件仍可读，新保存/重载链路已修复。
- SDK hook零分配不是全Engine/CRT内存认证；通用Type metadata诊断和其他未改Editor区域不在物理gate内。
- 不声明完整B1主题验收、OFF整套产品链接/运行、任意CCD组合、跨平台确定性或性能收益。

## Outcome

M5全部四项Acceptance Criteria满足。`closure-gates.json`、来源manifest、限定diff和保留核对通过。
README/progress与报告同步，计划目录整体归档到completed；没有开始其他里程碑或清理用户工作树。
