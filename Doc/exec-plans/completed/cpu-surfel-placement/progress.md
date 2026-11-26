# CPU Surfel Placement — Progress

## 9. Current Milestone

**M3 — Passed；任务完成（2026-11-26）。**

在开始实现前完成 Baseline 中的源码检查，明确真实相关文件和当前状态。

## 10. Progress

| Milestone | Status | Evidence |
| --- | --- | --- |
| M1 | Passed | Debug build + SurfelPlacementSmoke + SurfelSceneGeometrySmoke；见下方证据 |
| M2 | Passed | m2-build-debug-final.log + m2-rejection.log；三项 CPU smoke 全部退出 0 |
| M3 | Passed | 原生 Inspector 点击、真实场景 GPU disks、120 连续帧、扰动/重建/场景切换验证；见下方 |

Agent 必须在每个 Milestone 完成后更新此处。Status 仅允许 `Not Started` / `In Progress` / `Blocked` / `Passed`。没有实际验证证据不得标记 Passed。

## 11. Decision Log

| 决策 | 原因 |
| --- | --- |
| CPU 静态放置作为参考模式 | 避免 GPU 动态生成及生命周期变量干扰光照实验 |
| 直接扫描 Mesh 三角形 | 不引入体素化、射线扫描或额外场景表示 |
| 最长边二分 + 重心候选 | 与原始网格面密度解耦，且平面覆盖距离具有可证明上界 |
| 采用贪心空间排斥而非复杂蓝噪声优化 | 简单、可重复、便于与暴力实现比较 |
| 候选最大边长 0.5h、排斥间距 h | 建立密集候选集和可控覆盖率 |
| 法线 + 双向平面 + Surface ID 约束 | 避免不同近邻几何被单纯欧氏距离错误合并 |
| 固定种子且稳定遍历 | 支持 A/B 测试和后续光照算法回归 |
| 放置、Debug 圆盘、重建半径分离 | 避免圆盘显示与光照支持范围被混为一谈 |
| 保持现有 GI 消费方不变 | 限制本次变更范围，便于归因与维护 |

Agent 追加的决策需注明背景、备选方案、最终选择、影响范围。不得将本文建议的占位接口视为必须新增的架构。

## 12. Surprises & Discoveries

2026-11-26：源码确认旧 Surfel GI 已移除，当前仅 Debug Host；GPU 点集最大 4096，字段布局 64 B。Mesh CPU 数组可直接获得。当前无 GUI / GPU 验收证据。

实现时重点记录：

- CPU Mesh 数据是否可获得，实际静态几何过滤规则是什么。
- 世界坐标、镜像变换、法线约定及现有 Surfel 字段语义是否与本文假设一致。
- 原始三角形长宽比、极密集网格及材质接缝对候选数量和排斥的影响。
- 原有 GPU 放置、回收及上传生命周期是否会覆盖 CPU 结果。
- 实际测试场景的覆盖率是否达到预期，是否出现空洞或层间误合并。

发现问题时记录可复现输入、现象、原因（已确认或待确认）和处理结果，不得只记录“已修复”。

## 13. Validation

### 13.1 CPU 测试矩阵

优先使用现有单元测试框架；若不存在，提供最小、可重复运行的 CPU 验证入口，不引入新的第三方框架。

| ID | 输入 / 测试 | 验收 |
| --- | --- | --- |
| T01 | 单个大型三角形 | 候选均在表面内；叶子边长符合限制 |
| T02 | 4×4 世界单位平面，由两个三角形构成，h=0.2 | 排斥约束通过；最大覆盖距离 ≤ 0.2667 + 容差 |
| T03 | 同一平面改为高密度三角网格（同 Surface ID） | 覆盖率及间距继续通过；不要求与 T02 点位、数量完全相同 |
| T04 | 极细长三角形、接近退化但仍有效的小三角形 | 终止正常；不会静默丢失有效面积；预算失败有报告 |
| T05 | 零面积、NaN、无效索引、非法 h | 拒绝或按明确规则跳过，不崩溃、无 NaN 输出 |
| T06 | 平移到负坐标，跨多个 Cell 边界 | Hash 排斥与暴力参考一致 |
| T07 | 同一 Mesh 的旋转、非均匀缩放、镜像实例 | 位置与几何法线正确，间距按世界空间解释 |
| T08 | 两个相距 0.05h、法线相反的平行表面 | 两侧均有采样点，不被相互排斥 |
| T09 | 两个相距 0.05h、法线相同但 Surface ID 不同的独立表面 | 两个表面均获得覆盖，不发生跨表面排斥 |
| T10 | L 型直角墙地面，相同或不同 Surface ID | 即使空间距离很近，也不删除法线不相容的点 |
| T11 | 同一固定输入运行两次及多次 | 逐字段数据、顺序与数量一致 |
| T12 | 有意设置很小的候选及最终 Surfel 预算 | 构建明确失败，不提交截断数据 |
| T13 | 具有多种表面分组的候选点集 | 27 Cell 查询与暴力贪心的接受结果完全一致 |
| T14 | 已成功构建后重新构建失败，再切换场景 | 旧结果仅在仍属于当前场景时可保留，不出现跨场景脏数据 |

建议对 T02 / T03 使用 `h/10` 或更小的规则采样步长，包含边界与共享边。浮点容差按世界尺度和引擎精度明确记录；小型测试场景可先使用约 `1e-4h` 的距离容差，再根据实际数值误差调整，而不是放宽到掩盖真实问题。

### 13.2 引擎验证

- 优先运行现有 RedFloor / WhiteWall 实验场景。若缺失，构造最小两平面或 Cornell Box 类几何，仅用于采样验证，不要求进行新的 GI 算法开发。
- 选择 `h = 0.2` 作为起点，再至少测试 `h = 0.1` 与 `h = 0.4`。
- 改变相机、Debug 圆盘半径、光照参数，确认点集固定。
- 检查 CPU 点集稳定性及 GPU 消费方（若可用）的数据一致性。
- 记录实际构建命令、测试命令、结果、日志和截图路径。

### 13.3 后续 GI 实验的交接说明（本任务不实现）

本任务通过后，建议使用同一固定点集依次验证：

1. 所有 Surfel 写入同一常量辐照度，检查像素重建是否产生圆盘或亮度起伏。
2. 为 Surfel 写入随世界坐标连续变化的解析辐照度场，检查重建是否连续；普通归一化加权平均并不保证精确重建线性函数。
3. 再接入真实光线追踪、光照积分，与 Path Tracing 参考比较。

上述步骤属于后续任务，仅用于说明为何需要固定点集。**CPU 放置验收不以最终 GI 画面平滑为标准，也不允许通过修改重建算法使本任务“通过”。**

### 13.4 最终交付证据

| 项目 | 实际结果 |
| --- | --- |
| Git 分支 / Commit / 变更文件 | master；未提交。Engine Features/Surfel 目录、SurfelGIComponentEditor、AutomationCaptureService、三项 smoke 和 Test/CMakeLists；保留原有 dirty changes。 |
| 构建与测试命令 | cmake --build --preset build-debug（m3-build-debug-closeout.log，exit 0）；SurfelPlacementSmoke / SurfelSceneGeometrySmoke / SurfelRejectionSmoke 三项 exit 0。 |
| T01–T14 结果 | M1/M2 CPU 矩阵及 M3 实际 Scene 失败重建/切换全部通过；透明/alpha-test 独立真实材质分支未运行测试，见限制。 |
| 场景及测试配置 | 隔离 RedFloor_WhiteWall，原 GUID/网格/变换，24 triangles；两份测试副本材质显式 Standard/Opaque（原旧资产 surface/MaterialID=UINT_MAX，原件未修改）；h=.2，seed=2026，radius=.1。 |
| 源三角形 / 候选 / Surfel 数量 | 24 / 38400 / 1021；surface 1=568，surface 2=453，max cell occupancy=5。h=.4→299；h=.1→3861。 |
| 构建耗时及运行环境 | Windows Debug；原生按钮构建约195.9 ms（extract1.6/candidates33.1/placement160.7）；仅本机单次参考，不是性能承诺。 |
| 平面最大覆盖距离与 P95 | 两三角形4×4平面 h=.2：max=.220045754，P95=.164580747；20×20细分平面 max=.214294643，P95=.156985351。 |
| 暴力参考一致性 | 所有 M2 fixture 原候选接受索引完全一致；单位法线、相容间距、maximal-set 和重复逐字段一致通过。 |
| 固定 120 帧及相机变化验证 | 连续 engine_frame7801–7920；120 PNG，圆盘 ROI mask逐帧完全一致（28640px）；CPU geometry checksum15567987659576122375保持；相机/曝光/灯光/radius修改均未重建。 |
| 可视化与日志路径 | F:/AiluEngine/TestArtifacts/CpuSurfelPlacement_20261126/m3-editor-01/；captures-light、captures-dark、pass-static-120/session_2、native-success、functional-validation、theme-and-scene-validation、cleanup。 |
| 尚未验证内容、失败或限制 | 无 GPU buffer readback/hash；以 CPU逐字段hash、只读SRV写入路径及120帧圆盘像素证据验证。GIlighting、DXR、动态几何、全部UI输入状态不在已验收声明中。 |

## 15. Outcomes

当前状态：M1/M2/M3 均通过。CPU Static 已接入现有 Debug SRV 和 Inspector 手动入口；旧 GI 光照/重建仍不存在，本任务没有恢复它们。

最终完成时 Agent 需说明：

- 实际采用的数据结构和入口，以及与本文建议的差异。
- 哪些 Milestone 通过、哪些没有通过，附验证证据。
- 固定点集是否已接入 GPU 消费方，是否存在其他模块阻塞。
- 发现的局限、潜在风险以及刻意未实现的功能。
- 最小下一步：基于该固定点集开展独立的光照累积及重建验证，而不是继续扩大放置系统。


## Blockers

无任务阻塞。旧 GI lighting/gather 不存在，故 GI 光照消费验收为 N/A；现有 Debug Host 上传/显示已验证。

## Next Step

任务完成。后续独立开展 GI 光照累积/重建；不要扩张本任务。手动入口为 Surfel GI Component Inspector → CPU Static → Rebuild Surfels。

### 2026-11-26 实施决策

- 原单文件包含三阶段、Engine/Editor/Test 多职责，拆为目录，原文件作稳定跳转入口。
- 没有现存 GI 放置过滤规则，首版只扫描 Opaque，明确跳过 alpha-test/transparent/missing material，避免把裁切洞视作完整表面；以后是否扩展材质参与另行决定。
- 仅对当前 scene 快照做显式生成，M3 复用 Inspector 原生按钮；不引入全局 manager、不修改 GI 算法。

### M1 构建与测试跟踪

- `cmake --build --preset build-debug`：Engine 与 Editor 已成功编译/链接；新增 scene smoke 最初暴露测试构建问题（EntityView 模板、TransformSystem / Transform 非导出符号），已按 CpuWorkloadBenchmark 模式将两份生产源码编入测试。
- 首次 scene smoke 访问异常：cdb 栈落在测试内 TransformSystem 的 CPUProfileBlock，确认测试目标缺少 TRACY_ENABLE 导致与 Engine 的 scope ABI 不匹配；已补齐 TRACY_ENABLE/TRACY_IMPORTS/TRACY_ON_DEMAND，正在复验。没有修改 profiler 实现或公共 API。
- `SurfelPlacementSmoke.exe` 已通过：h=0.5，plane=256、large=512、sliver=697 candidates，max_leaf_edge=0.25；证据 `F:/AiluEngine/TestArtifacts/CpuSurfelPlacement_20261126/m1-candidates.log`。
- CPU 默认 Material 不允许 SurfaceType setter 切换非标准 Lit 材质，移除了错误的透明/AlphaTest 测试夹具；这两种材质的排除分支尚无 CPU fixture 运行证据，不能记作已测。

### M1 Acceptance — Passed（2026-11-26）

- 最终 Debug 构建退出 0：`m1-build-debug-fixture.log`；候选测试退出 0：`m1-candidates.log`；真实 Scene + Mesh 提取测试退出 0：`m1-scene-accepted.log`（均位于 `F:/AiluEngine/TestArtifacts/CpuSurfelPlacement_20261126/`）。
- M1 算法所有测试通过：大型/平面/细长/微小有效三角形、独立 barycentric 表面归属、单位法线、max edge、重复顺序一致、非法间距/NaN/退化/候选及工作预算/浮点停滞。
- Scene 测试通过：同 mesh 不同实例、旋转/非均匀缩放/镜像绕序、disabled/missing-material/dynamic/kinematic 过滤、无效索引/非有限/退化计数、GUID 顺序、dirty transform 拒绝及已有部分几何后超预算清空。未依赖 GPU 或手工改世界矩阵。
- 透明/alpha-test 策略为明确排除；该分支的真实材质运行验证留待 M3，不把默认 Material 的假切换记作通过。
- 新增/修改文件已做局部 diff / 行宽检查，保留所有既有 dirty changes。

- 2026-11-26 用户要求：Engine Surfel 代码统一放入 `Engine/{Inc,Src}/Render/Features/Surfel/`；迁移 GI host、DebugData、Placement、SceneGeometry，同步 include 和 CMake。Editor Inspector 仍保留在 Editor 层。

### M2 实施跟踪

- 生产算法：固定 mt19937 洗牌原候选索引，27 cell floor 查询；完整 int64 key 相等，坐标限制 ±2^50，double 几何判断，合法单位法线检查，预算错误清空两个输出数组。
- 内存：Grid bucket reserve 受最终 Surfel 预算限制，不按全部候选数量预留 bucket。统计只在成功时记 accepted_count；失败的工作计数仅为诊断，不代表有效点集。
- 测试独立实现暴力接受判定（无额外排斥阈值容差），覆盖查询绝对容差 1e-4 世界单位；两三角形平面、20×20 重细分平面都用 h/10 规则采样并包含边界。
- 首次目录迁移+M2 build 的 Engine/Editor 通过；新增测试引用不存在的 kBackward 常量，已改为 -kForward，正在复验。

### M2 Acceptance — Passed（2026-11-26）

- `cmake --build --preset build-debug` 退出 0（m2-build-debug-final.log），三项 CPU smoke 退出均为 0。证据目录仍为 `F:/AiluEngine/TestArtifacts/CpuSurfelPlacement_20261126/`，`m2-rejection.log` 含完整数值。
- 4×4 两三角形平面 h=.2：8192 candidates → 262 surfels，max coverage=.220045754、P95=.164580747，均低于 4h/3=.2666667（绝对容差1e-4）；max cell occupancy=2。
- 20×20 重细分平面：10720 candidates → 281 surfels，max=.214294643、P95=.156985351；h=.4 → 66、h=.1 → 1006 surfels，密度合理。
- 负坐标 fixture：144 candidates → 54 surfels，max cell occupancy=3；每个场景 Spatial Hash 与独立 O(C×S) 暴力接受原始索引完全一致；相容保留点、所有候选的 maximal-set 表示、确定性逐字段比较通过。
- 薄墙反法线、同法向独立 ID、同组偏移平面、折角、同 cell 不相容表面、候选/最终预算原子失败、非法单位法线/间距/位置和坐标范围均通过。
- Debug placement 单次局部耗时约75/102 ms（两平面夹具，非优化 Debug，不是性能承诺）。无图像或 GI 光照验收声明。已审查阶段变更。

### M3 实施跟踪

- Inspector 的原生 CPU Static / Rebuild Surfels 按钮与 render.surfel_cpu_static RPC 共用 RebuildStatic；回调等待 pending render 并校验 weak Scene identity，按 entity 重新获取组件。配置为 feature/session 状态，不改变资产序列化。
- 构建临时结果，预算和几何检查全部通过才替换 64B DebugData。新点光照字段归零；GPU layout / GI 算法未改。CPU 元数据仅保存数值，不保留 Mesh。
- 旧结果在失败时保留并标明 old kept；Scene token 改变/过期后清空。Disk Radius 仅改 DebugData radius，不改候选、接受顺序或几何 checksum。
- checksum 逐字段 FNV64：数量、稳定索引、位置、法线、CPU surface/source triangle；不哈希 padding / radius / 光照字段。既有 GPU buffer 无 UAV、仅 SRV import，无 GPU placement writer；GPU readback 不在本任务实现。
- 新增验证 RPC 返回构建与上传状态、checksum、帧号和真实统计。GI 已移除，CPU 点集进入 Debug Host，不宣称恢复 GI。
- 隔离项目已复制到 `F:/AiluEngine/TestArtifacts/CpuSurfelPlacement_20261126/m3-editor-01/project`，当前 checkout Engine/Res 独立副本，用户原项目未操作。M3 build 与 GUI/运行验证尚在进行。

### M3 Acceptance — Passed（2026-11-26）

- 实际原生输入：在 1600×900 Light Editor 点击 WorldOutline 的 SurfelGI，再点击 Inspector 的 Rebuild Surfels；实际显示 38400 / 1021、Ready、地板/墙面 cyan disks。电脑输入工具 sky 点击超时，改用 cua_repl 成功；没有把超时算通过。
- GPU 上传：buffer_ready=true、capacity=1021、rendered_disk_count=1021，现有 64B SRV 与 pass 复用。无 GPU placement/recycle/UAV writer；GPU内部字节未另行回读。
- 120帧 capture：capture.json 按 capture_index 排序后 engine_frame 7801–7920 无缺口。RGB背景有变化（120 unique RGB），只对实际圆盘区域验证 mask：120帧均为同一个 mask、28640像素。ROI [210,195,365,305]，见 image-analysis/analysis.json。不能将其解释为最终 GI 图像稳定性。
- 相机移动、Physical Exposure、灯光颜色、Debug Disk Radius 变化：点数、checksum、build_serial 均不变；参数在 finally 恢复。相同 h/seed 重建 checksum 仍为 15567987659576122375。
- h=.4/.2/.1 分别 299/1021/3861 点；h=1e-6 触发 Candidate count budget exceeded，旧3861点与hash保留。恢复 h=.2 后回到1021点及原hash。
- Scene open 到 empty 后 has_result=false / point_count=0 / checksum=0；返回原场景不会自动复活旧点集，显式重建再次得到相同结果。最后 clear 后停止仅本任务创建的 Editor；7份受保护源配置/原材质 hash 全部未变。
- Light/Dark 实际窗口 capture 已看图：共同控件几何、Native button、spacing/radius、counts 与总耗时可读，未加假状态或覆盖层。Normal/hover/原生click有证据；pressed-held、键盘焦点导航、窄窗/DPI变化未测。最后只修正 Debug Source 文案（CPU Static，不显示上传前旧0B），已通过最终 build-debug；该文案修正后的额外窗口 capture 未重跑。
- 最终 build-debug exit0；最后文案修正未改变 Engine DLL 或 CPU算法。三项 CPU smoke 在 M3功能构建上均通过，无需为文案追加重复算法测试。

### M3 Surprises / Test fixture corrections

- 初始隔离复制只含 Engine/Res，HLSL相对include需要 Engine/Inc/Render/ShaderInterop.h，导致基础shader失败/黑窗；补齐整个 Engine/Inc 副本后正常。未修改产品shader。
- 原 AiluTestProj 两个 Cornell材质的 _surface / _MaterialID 为4294967295，按保守有效Opaque策略均被排除；仅修正隔离副本为0，保留 legacy-material-backups 和 fixture-material-corrections.json。没有修改用户原项目资产，也没有为通过而放宽产品过滤规则。

### Final Outcomes

三个 Milestone Passed。正式入口为 Surfel GI Inspector 的 CPU Static / Rebuild Surfels；session配置 h/seed、独立radius，GPU仍仅Debug展示。源码统一在 Features/Surfel。任务证据、局限和未测项见上述记录；未提交 Git。原项目旧材质的无效哨兵值需另行修正为合法类型才能参与采样。

### Closeout（2026-11-26）

- 只读独立审查未发现阻塞性的 ownership / atomic replacement / scene identity 问题。保持显式重建语义，不自动侦测同场景几何变化。
- 最后修正清空点集后的 UI 状态：以 Not built 消息识别清空，不再把保留的 build_serial 当作失败；移除重复 memory include。`m3-build-debug-closeout.log` exit0，局部 diff --check 通过。该变更不改放置算法、几何字段或 GPU消费。
- 去重 include 触发 Engine DLL 重链，首次功能证据副本 hash 与收尾 DLL 不同；随后使用最终 Editor/Engine 配对二进制在 m3-final-binary-02 重新验证。
- 最终二进制复验：Editor/Engine副本与最终构建哈希匹配；1021点、checksum=15567987659576122375、buffer_ready=true。120帧 engine_frame 1673–1792 连续，unique cyan mask=1（28640px）。见 m3-final-binary-02/verification/results.json 与 image-analysis.json。后台验证实例已清空点集并关闭。

### Follow-up — 原始材质修复（2026-11-26）

用户随后明确要求直接修复原项目材质，已将 `F:/AiluEngine/AiluTestProj/Assets/scene/MAT_Cornell_red.alasset` 和 `MAT_Cornell_white.alasset` 的 `_uint_properties` 中 `_MaterialID` / `_surface` 从 4294967295 改为 0（Standard / Opaque）。逐字节定点替换，原有格式和其他 JSON 属性保持不变，解析与差异校验通过。备份与 validation.json：`F:/AiluEngine/TestArtifacts/SurfelMaterialRepair_20261126_9db86407/`。此前“原材质未改”的验收记录描述当时状态，保留为历史证据；本次仅修复资产数据，未重新启动 Editor 或执行编译。
