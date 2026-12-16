# Progress

## Current Milestone
M0 — Manual control + analysis tree，PASSED，2026-12-13。用户明确授权实现完整窗口，不只是方案。

## Progress
- 已核对最新源码、Plugin Automation/Dock模式和UI设计/布局。Editor拥有窗口、插件提供Automation服务，无新增通用Plugin UI ABI。
- 当前HEAD `c7ecc1487f834477b93a334eb9775cba8112740a`，保留既有Performance M0–M3、诊断报告、用户AGENTS/Doc整理等全部dirty。
- 已实现Python主线程只读分析/显式同步控制、可选manual_control_v1、有界C++传输/状态模型/Automation、Editor原生Dock与Window / Plugins / BlenderLink菜单。
- 分析树按mesh→材质槽→纹理引用组织，标记Bake/Direct/Unknown及理由，区分source纹理和planned输出路径。计数为树中的网格/材质槽/纹理引用行数，不是源Material datablock去重数。
- 完整分析End后发布；截断/过期/失败不显示为有效快照。Sync完成由实际Engine-applied End决定；未改变正常Apply/持久化路径。
- 更新Tools/Blender/README连接/分析/同步用法，使用既有打包脚本生成匹配的`Tools/Blender/dist/ailu_live_link.zip`，不改用户Blender安装或preferences。
- 已修复热卸载重载时分页owner校验、临时status查询恢复文本、根布局Fill；这些是本窗口范围内的验收发现。

## Decision Log
- native01发现Host只接受单一Automation效果，组合枚举会使Sync注册失败；按现有合同将Analyze/Sync都声明为ExternalEffect（请求Blender工作），不扩大Host权限框架。正常网络Apply、原资产/场景边界与显式用户点击不变。
- 用户明确确认：首次手动同步后恢复实时增量同步；断线重连或切scene后重新等待手动同步，无需新增模式开关或再次确认。
- Window / Plugins / BlenderLink原生Dock；复用TreeView虚拟化、现有按钮和主题。菜单常驻，插件缺失时显示Unavailable并禁用操作。
- 初次连接/重连/切scene只待命；显式Sync成功后才允许原有incremental flush。分析不赋持久GUID、不烘焙/读取像素/写资产。
- 本任务独立于Performance M3；不将其未过gate改为PASS，不开始M4。

## Surprises & Discoveries
- 当前无Plugin window注册side interface；已有AgentDock通过Automation解耦，可直接复用而不扩Plugin ABI。
- 首次configure在AHT扫描前要求新header对应的generated文件存在；先运行现有AiluHeadTool正常生成新Dock反射，再进行build-debug。未手写generated。
- 首次native暴露Sync组合permission注册失败，已按既有单效果合同修复，未修改Host/Registry全局权限语义。
- wire01发现正常切scene重连被记入last_error；已改成正常Reconnecting状态并清错误，wire02/03复验通过。
- Windows在鼠标操作间有GetForegroundWindow=NULL的窗口过渡。测试只发送鼠标事件，NULL时仍逐事件验证WindowFromPoint属于owned Editor；其他进程命中或非空外部foreground仍中止。未用RPC代替最终native按钮操作。
- native06截图发现根Border未Fill导致树只有100px；修复根slot后native07树高365px，Light/Dark实际截图均已逐一检查。

## Validation
产物根：`F:/AiluEngine/TestArtifacts/blender-link-control/`，各失败目录保留，不覆盖。

| 层级/产物 | 结果与范围 |
| --- | --- |
| Python AST / pure contracts | PASS；不产生checkout pycache |
| `build-debug.log` | FAIL：新generated文件尚未生成；`codegen.log`正常AHT修复 |
| `build-debug-codegen-fixed.log` | PASS：Editor、AiluBlenderLiveLink、Control/Persistence/MeshCache smokes及依赖Engine |
| `cpu/summary.json` | PASS：ControlSmoke 825检查；PersistenceSmoke、MeshCacheSmoke exit0 |
| `wire01/summary.json` | FAIL：正常scene重连被记为last_error，生产状态修复后保留证据 |
| `wire03/summary.json` | PASS 95检查：真实Blender；27mesh/实例原型；无自动同步、只读分析、显式Sync、增量、重连和切scene重新待命；Bake调用0 |
| `native01/summary.json` | FAIL：Sync权限注册使插件OnLoad失败；修复后`build-plugin-permission-fixed.log`成功 |
| `native02`–`native05` | FAIL：严格前台断言，尚未到业务操作；配置恢复/owned进程退出均完成 |
| `service01/summary.json` | FAIL：仅activate无法创建尚未实例化Dock；该备用路径已移除，最终测试仍走真实菜单 |
| `build-editor-review-fixed.log` | PASS：窗口分页/status修复 |
| `native06/summary.json` | PASS 12检查：真实菜单、按钮、展开/source路径、滚动、Light/Dark几何、Sync→实际Engine End、真实源对象、卸载/重载、零bake；Editor/Blender exit0，12项共享状态恢复 |
| `build-editor-layout-fixed.log` | PASS：根slot Fill修复 |
| `native07/summary.json` | PASS 13检查：最终真实菜单/按钮、Bake/Direct/source路径、滚动、相同Light/Dark几何、实际Engine End、增量transform由(0,0,0)更新为(1,0,0)、卸载/重载；Editor/Blender exit0，12项状态恢复，cleanup_errors为空 |

测试均使用独立小场景，8×8显式源图，不修改生产2048烘焙配置，不启动The Shed长同步或修改/保存用户blend。构建/控制/UI验收不代表整景材质视觉验收或性能M3放行。

## Blockers
无已知代码阻塞；仅owned Editor/Blender、独占runner锁，所有已结束测试均恢复配置。

## Next Step
本窗口任务完成并归档。不自动开始Performance M4或The Shed全量烘焙。使用新Editor/插件以及更新后的Blender add-on；已经加载旧Python模块的Blender需要重载add-on才能使用新控制协议。

## Outcomes
M0 PASSED。最终`native07/summary.json`包含精确Editor/Engine/Plugin与add-on SHA256、owned PIDs、原生输入轨迹、截图hash和恢复记录；总索引`F:/AiluEngine/TestArtifacts/blender-link-control/acceptance.json`。
已核对实际Engine日志无Apply failure/queue overflow；本任务范围内源码diff --check通过。原Performance M3状态保持未验收，本次不认证整景材质像素或The Shed吞吐提升。
性能工程笔记：`Doc/performance/2026/2026-12-13-blender-link-metadata-analysis.md`，明确记录操作消除证据与缺少大场景耗时对比。
已知后续：极窄(<约168px)/极矮Dock布局、200k行最终同步校验/发布耗时、长bake取消能力；未在本功能中扩大重构。

## 2026-12-13 — The Shed 实景只读分析验收

用户追加要求：使用原始`I:/Downloads/the_shed/the_shed.blend`实际Analyze，核对完整网格/材质/纹理树与bake标记。
最终PASS；新增专用只读source actor与native runner，复用现有独占锁、owned进程、项目/配置恢复与窗口捕获设施。
核对层级：独立bpy evaluated对象/槽位/源图reference → 实际Analysis消息 → 插件完整分页行 → 原生树代表性展开/路径与Light/Dark截图。
禁止Sync、bake、像素/几何导出和资产写入；原blend只读加载，前后hash核对。当前为验证扩展，未修改生产实现、未安排中间编译，也不放行Performance M3或开始M4。

- 最终证据：`F:/AiluEngine/TestArtifacts/blender-link-control/shed04/report.md`、`summary.json`、`run.json`、`restoration.json`、`actor/{reference,analysis_wire,result}.json`、`engine_rows.json`、`tree.csv`、`materials.csv`。
- 实际1081根：1072个scene Mesh、2个生成组件原型、7个collection-only树木原型；聚合28,467实例。123种求值槽表所用源材质、1289材质槽引用；1275 Bake、12 Direct、2 Unknown。全文件124个Material datablock，其中`vintage_crutches_01`未进入本次求值槽表。
- 6934纹理行：3342 source引用、3592 planned输出条目；去重source图像/解析tile共413，所有解析路径均存在。planned与Bake槽引用数均不代表实际已生成文件或实际执行批次数。
- 独立bpy对象/槽/源图签名与真实Analysis对象一致；完整9304行Engine分页结果逐行核对id/parent/kind/name/details/bake_status/reason/path，无mismatch。Bake路由oracle来自实际exporter，不是通用shader等价认证。
- 两个Unknown为`shed_dust_scatter`/`greenhouse_dust_scatter`生成原型的dust材质：当前object-less复杂Strength/layered opaque surface路径无法确证，正确保留Unknown。源材质路由集合可能重叠，不将114 Bake源+9 Direct源+2 Unknown源相加成材质总数。
- 最终Blender Analyze Begin→End接收1.3523s（含截包记录开销），点击→Engine完整结果ready2.313s；2个chunk，累计metadata JSON1,728,277B。单次诊断，不含启动/reference构造/后续截图，不是FullSync benchmark。
- 18项host检查、8项source断言PASS。真实鼠标展开`frames→shed_frames_wood[Bake]`和`planter_box_01.003→planter_box_01[Direct]`，核对source路径；4张Light/Dark截图逐一检查。纹理datablock名字与实际文件扩展名不同属于源数据（例如planter_box png名称/jpg路径），非导出转换。
- 21个禁止入口guard计数均0；无场景数据发送、Engine实体/资产数据库/Assets列表变化。前后datablock/GUID/拓扑数量/slots/node graph fingerprint及原blend SHA一致。Editor/Blender exit0，12项共享文件恢复，cleanup_errors空。
- 保留失败：shed01 actor缺object_sync import；shed02大步滚轮跳过目标；shed03平滑滚动尚未停止就点击邻行。后两次实际分析/source签名均通过；仅修正测试脚本的定位、稳定等待及finally正常quit，未修改插件或放宽语义验收。shed04完整通过。
