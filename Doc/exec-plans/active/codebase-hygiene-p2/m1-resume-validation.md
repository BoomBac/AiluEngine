# M1 恢复验收 — 2026-12-02

## Current outcome
实现、Debug、运行/视觉及最终差异审阅均已通过，进入 M2。
后续恢复记录见文末；下文失败和试验保留真实历史。未提交或推送。

## Baseline / scope
用户要求阅读 handoff 后继续；master，既有 dirty 修改保留，未提交或推送。
交接中的 `0ea5818b` 是历史基线；最终实际构建嵌入的 sourceRevision 为 `6f2905034950ce92121eac8787ffa233c5666f38`。
本聊天没有执行 commit/push，不推断该 revision 差异发生的时间或归属；Git 恢复后须复核当前 HEAD 和完整差异。
本轮新增证据：`F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-02/resume-01/`。
暂停前的失败结果保留，交接文件只描述暂停时事实。

## Implementation
- Hygiene smoke 在使用枚举前执行 `Enum::InitTypeInfo`，Require reflection 非空；反读序列化 `_type` 并核对确切 canonical 名称。
- glTF 在烘焙节点变换和翻 Z 后按 world determinant 修正 TRIANGLES 绕序；镜像节点避免重复翻转。
  显式法线和重算法线保持一致，切线由变换后的几何/UV 重建；strip/fan 仍显式跳过。
  Mesh importer 4→5，使 handler/Cook 的旧 DDC key 失效；document/artifact wire layout 不变。
- 纯 Wireframe 显式初始化 color/depth，跳过没有生产者的 Lit feature、HZB、后处理；不再误入 PathTracing。
- WireFramePass 读写 FinalColorHandle/FinalDepthHandle，显式 Load 并匹配最终附件 viewport/scissor。
- Sky clear 模式不读未初始化附件；保留模式明确 Load。LitWireframe smoke 同时检查白线及彩色底图。
- 纹理 smoke 修正 HDR RGBE oracle；非法维度 DDS 使用 DX10 header 并检查磁盘元数据，避免把 1D 夹具存成一行 2D。

## Build
- build-03：Engine、Player、EditorTestHarness、TextureExternalDecodeSmoke、CodebaseHygieneSmoke、AssetMigrationSmoke 成功；
  GltfPathSmoke 的 swizzle 参数无法由 Dot/Cross 模板推导，整体失败。测试先显式转换 Vector3f 后解决。
- build-04：GltfPathSmoke、AiluRuntimeSuite、RhiValidation、package_player 全通过；静态配对 runtime suite 验证通过。
- build-05：生产 Debug Editor 通过。独立 Harness 不会自动重链 Editor.exe，故单独补齐实际 UI 验收二进制。
- build-texture-06：仅补编修正磁盘维度夹具的 TextureExternalDecodeSmoke，通过。
以上仅使用 `cmake --build --preset build-debug`。

## CPU results
| 检查 | 结果 |
| --- | --- |
| BenchmarkCore / E2eBenchmark / CompareBenchmark | 10 / 44 / 17 项通过，core 包含暂停前关闭 CSV 的修复 |
| AssetSpellingMigration | 7 项通过 |
| CodebaseHygieneSmoke | PASS，包含初始化、旧依赖名读取和 canonical 精确写出 |
| GltfPathSmoke | PASS，8 组合 indexed/nonindexed、显式/重算法线、普通/镜像非均匀缩放，含 tangent handedness |
| TextureExternalDecodeSmoke | run02 PASS，96 checks，覆盖 DDS/HDR/EXR/PNG/JPEG/TGA、mip、非法维度及实际 LTC 字节 |
| PlayerDocumentManifestTests | 6 项通过 |
| AssetMigrationSmoke | 新 record PASS；本轮未据此宣称历史 replay |

纹理首跑确实失败于 1D 测试文件采用 legacy DDS header；文件实际可读为 2D，不是生产入口静默丢失维度。
修正 fixture 后完整重跑，不只复测首个断言。

## Render results
`render-validation/run-01` 因隔离工程漏复制 Library/AssetDatabase.json，Mesh GUID 无法加载而超时，属于无效夹具；
仅停止该 driver 及其直接 Editor 子进程。补齐元数据后使用全新 run-02，不覆盖原结果。

`render-validation/run-02/driver-result.json` 与 `analysis.json`：
- Lit 对照、实际 Mesh viewport、Mesh snapshot、纯 Wireframe、LitWireframe 五项均 PASS，全部正常退出 0。
- 使用原始花瓶，不使用索引反转的 A/B 源文件；Mesh 亮区比例 0.210373 / 0.138412。
- 四张目标图实际看图通过：Mesh 灰色实体连续，线框可见，混合模式保留 Lit 地板与天空。
- Debug layer 开启，五项 severity 0/1 error=0，read-before-first-write=0；已有 warning 不因此宣称日志全净。
- 单帧验证，不宣称多帧运动、SR 或全部资产的视觉验收。
- Editor SHA256 与 Engine DLL SHA256 记录于 driver-result；Engine 为
  `7c63328bf7188e7568900216109963118a95ffe7f6ec9aa18f64bd476eb91448`。

## Player actual runtime
`player-validation` 使用本轮 RhiValidation CREATE-SCENES 生成正式 Baseline3D：11 authoring entities（9 mesh / 1 camera / 1 sun），
运行时 oracle 为 12 entities。未借用展示工程冒充正式 benchmark fixture。
- manifest_v1 probe：场景加载、观察 3 秒、WM_CLOSE 后自然退出 0，无超时，protected workspace 哈希全部不变。
  probe 未观测到 foreground，不宣称该 probe 完成前台激活验收。
- 缺失 assetMode、unknown_v7、loose_compat：均 exit 1，诊断准确，没有启动场景；player.json 字节已恢复。
- 正式 `player.debug.raster`：60 warmup + 10 sample，70/70 rows，10/10 有效 sample，invalid=0，退出 0，无超时。
  `benchmark/20261202-231053-e2e-c64d81c8/player.debug.raster/01/validation.json` PASS；704×384 图像含 3733 distinct pixels。
  D3D validation completed=true/errors=0，228 warnings 保留。仅 Debug correctness，不是性能对比或 cooked strict shader 验收。
- elevated CIM 按本任务记录的 7 个 PID 核查，无本任务 driver/原生进程残留；workspace_integrity 全 true。

## Pending acceptance
双主题原生 Mesh/Material/Texture 与 orbit/pan/wheel。
首轮旧 UI driver 未携带现行 explicit automation grant，首条 theme RPC 被 permission_denied 拒绝，宿主正常退出 0、资源未变。
新一轮沿用仓库现有 `--automation-grant=read_only,safe_write,external_effect` 测试启动方式，不修改生产权限逻辑。
双主题结果完成前 M1 仍未通过，不进入 M2。
run-02 的旧 workspace reset 又被 destructive_write 策略拒绝，正常退出并保留结果；移除无关 reset 后 run-03 完成捕获与输入。
run-03 driver/Editor 均退出 0，资产和 Editor 资源哈希未变，六项 orbit/pan/zoom ROI 差异均非零。
但实际图像揭示 Mesh orbit 后大块三角形黑区，故本轮 **视觉 FAIL**；初始单帧通过不覆盖旋转视角。
原始 glTF 1824 个三角与源法线方向一致，当前只读发现 ForwardLit pass0 禁止深度写，而 standalone preview 没有深度 prepass；
正在隔离验证该因果关系，尚未据此修改生产 Shader。

## Opaque preview self-occlusion follow-up
`ui-zwrite-ab/RESULT.md`：同二进制、原花瓶及相同双 orbit 轨迹，仅隔离 Shader 的 ZWrite Off→On 即消除三角黑块；
缺口 ROI 黑像素由 93.11% 降到 0%。Grid On/Off 都复现此因果关系，排除网格覆盖解释。
所谓 GridOff 切主题黑图的初步判断已撤回：Light/Dark 的 1000×662 preview ROI 逐像素一致，黑色是正常背景。
无须修改主题、Image 或 Widget 缓存。

初版 wrapper 在真实运行中失败：Shader property metadata 不随 HLSL include 继承，导致材质 alpha/属性丢失。
`ui-production-final/RESULT.md` 保留该失败，wrapper 两文件已删除。
最终实现改为原 ForwardLit 的第三个 `forward_standard_lit_preview` pass，统一使用已有 Properties 与着色代码。
`GetPerObjectPreviewPass` 为非 Transparent 材质选择该 pass，viewport/snapshot 的 readiness 和 draw 使用同一 index；
原透明 pass 0、自定义 Shader 和既有 active-shader owning Ref 契约保持有效。
build-preview-07 因误用 LoadAssetRef 返回类型未通过；改为返回 owning Ref 的既有 `Load<Shader>` 后，
build-preview-08 的 Editor/EditorTestHarness 通过但 wrapper 运行失败；最终 pass 方案在 build-preview-10 补编。
该构建的身份生成 `git status` 卡在工作区文件 ReadFile，CDB 调用栈已保存。
未删除 `.git/index.lock`、未操作外部下载器或其他任务 Git；只停止本任务的阻塞查询与诊断进程。
增加构建身份 Git 查询 15 秒超时并沿用字段 unknown 回退；F 盘独立 CMake 超时探针验证 5 秒后返回 timeout。
最终生产双主题/旋转复验待补编完成。

## Final production acceptance
- build-preview-10：Editor、EditorTestHarness、package_player 均通过，exit 0。最终配对 suite
  `ddc4587aadecb1780e9048b364c60e9d2fcd0d0140e315c007681a4e8eb53ee1`。
- Editor SHA256 `8eae80f69ce31b9bf576020f9b448be2f8a0a60955528d48c8edd5ab85581dcf`；
  Engine SHA256 `5a6ac9df244a3d9a1a48615e4556970a2749f5632e54d0f5807dbebe26ff088c`。
- `ui-production-pass-final/RESULT.md`、`acceptance-summary.json`：两轮共 19 张 PNG，Dark/Light 实际 Mesh 灰色着色、orbit/pan/wheel、
  同 pose 双 orbit 自遮挡、Brass 金球均目视通过。旧缺口 ROI 黑像素=0；GridOff 同相机两主题 1000×662 preview ROI 逐像素一致。
  两 driver 与两 Editor 正常退出 0、无残留；二进制身份固定，原花瓶、41 个项目资产、Editor 全部资源、隔离 Engine 全部资源哈希未变。
- `render-validation/run-03`：最终二进制五项离屏测试全 PASS，正常退出 0；analysis.json 的 D3D severity 0/1=0、RG read-before-write=0。
  双 Mesh 亮区比例 0.210373 / 0.138412，实际 PNG 已目视；纯/混合 Wireframe 底图和白线均通过。
- `player-final-probe/RESULT.md`：最终 Player/Engine/suite 精确配对，manifest_v1 实际启动、WM_CLOSE 自然退出 0、三项无效模式拒绝通过；
  配置恢复、protected workspace 哈希全不变，精确 PID 无残留。probe 未观测前台激活，不宣称此项通过。
- 早期正式 benchmark 70 帧正确性结果保留，不冒充最后一次二进制重跑；最终 probe 已覆盖最后配对的启动退出。
  最终 sourceDirty=unknown，Git 读取阻塞，未重跑依赖无界 git status 的 RunBenchmark。
- 试验 wrapper 源文件和部署目录残留已移除；生产透明 pass0 的深度/混合状态保持原配置。

## Final review boundary
恢复初期完整 `git diff HEAD --check --ignore-submodules=all` 通过；最终改动后的检查不能复用该结论。
普通检查、限定 10 个文件的检查、禁自动刷新重试，以及直接 `cat-file blob HEAD:<path>` 均在有界时间内未完成，证据分别保留。
当前源码及本轮补丁已人工核对并完成构建/运行验证，仍不将最终 Git 差异检查标为通过。
M1 保留在 active，下一步恢复 Git 文件/对象读取并补齐最终 diff 审阅，再进入 M2；未通过这一门槛前不扩大迁移。
`final-state.json` 确认当前分支仍为 master，本任务测试进程无残留；原零字节 index.lock 的时间仍为 21:08:36，未被本轮删除或改写。

## Git recovery and M1 closure — 2026-12-03
已确认原 `pack-66da3d1597f0d57df745a573adb692fca5a139ce.pack` 的 OneDrive offline 数据读取阻塞，其他 loose/pack 可读。
将该文件标记保留本地仍未完成召回；未移动/删除原对象、索引或锁。F 盘独立对象缓存复制 8560 loose 对象并逐一验证 SHA，零错误，
以及 10 个可读 pack 文件。设置 GIT_OBJECT_DIRECTORY 指向该缓存、GIT_OPTIONAL_LOCKS=0 后，原 HEAD/索引/工作区查询恢复正常。
`resume-02/cached-git-results.json`：对象类型、完整 status、diff HEAD --check、numstat 全 exit 0；当前 HEAD=0ea5818b。
独立审阅者使用真实 diff 复核 glTF/preview/Wireframe 等负责入口，未发现新增阻塞问题。M1 最终门槛通过，M2 可以开始。
