# Blender Link：将只读分析与资产同步分开

日期：2026-12-13。证据等级：真实协议/原生功能验证、The Shed只读分析单次耗时；没有FullSync耗时对比，不宣称FullSync加速。

## 问题与背景

连接Blender原先会从timer直接启动FullSync。用户只是想检查需要传哪些网格、哪些材质需要烘焙，也会进入实际几何导出、纹理导出/烘焙和Engine资产写入流程。
The Shed此前长时间生产端运行说明，“先看计划”不能依赖昂贵资产生产已经完成。此次新增独立控制窗口，目标是消除检查阶段不必要的生产工作，保持实际同步质量和持久化合同。

## 根因与分析过程

源码入口是addon的连接/scene变化检测与dirty flush。连接状态原先同时隐含“已经获准导出”；分析与导出没有独立协议。
材质能否直接传输也不能仅看是否含Image节点：现有判定还依赖对象、UV和节点图。因此分析复用当前导出判定，保留Bake/Direct/Unknown和理由，不能把复杂shader标成Direct来制造收益。

## 实现机制

连接后保持Idle。Analyze只在Blender主线程提取当前evaluated mesh的材质槽、OBJECT override、source image路径、当前烘焙路线以及实例原型计数。
分析使用临时局部身份，不生成持久GUID；不读取纹理像素，不调用FullSync或烘焙，也不向Engine写资产。evaluated mesh元数据仍可能触发Blender场景/几何求值，不能保证任意大场景瞬时返回。

metadata经可选manual_control_v1分块传输，完整且匹配的End才发布。实际Sync仍走原Begin/资源/End及持久化路径；Engine应用End成功才显示完成。
首次手动Sync后恢复原增量更新；断线、重连或切scene撤销该次授权，避免只为查看新场景而触发新一轮全量工作。

## 成本原理

分析的传输规模取决于网格、材质槽和纹理引用元数据，而非顶点buffer与图像像素总量。重复实例按原型聚合并报告instance_count，避免为每个相同实例展开整套树。
Editor复用虚拟化TreeView，完整快照每帧读取最多256行，隐藏时不继续分页。该分页约束减少常规单帧导入量，但最终关系校验与模型发布仍同步执行，不能视为严格帧时限。

## 工程权衡与正确性

单分析消息最多1MiB、累计元数据64MiB、对象50k、树行200k；超限明确失败，不能静默截断成“分析成功”。这些是输入预算，不是精确总内存上限。
socket worker串行写控制/ACK，owner线程持有模型。request/connection epoch与Editor registry revision共同防止断连及插件热重载后拼接不同owner的分页。
源纹理路径与计划烘焙输出分开显示；计划路径不代表文件已经存在。树中材质/纹理计数按引用行统计，不应拿它代替去重源材质数。
没有更改默认烘焙分辨率、必要场景更新或资产持久化；没有实施此前The Shed材质白名单、AO或烘焙身份复用方案。

## 效果与验证

证据根：`F:/AiluEngine/TestArtifacts/blender-link-control/`。
`cpu/summary.json`中ControlSmoke通过825项，Persistence/MeshCache smoke通过。`wire03/summary.json`真实Blender通过95项：连接待命、27个网格/原型的元数据、真实Bake/Direct路线与source路径、无GUID写入/烘焙/FullSync、显式Sync及增量、重连/scene变化待命。
`native07/summary.json`最终通过真实菜单/按钮/树展开滚动、Light/Dark几何、实际Engine-applied End、Engine增量位置更新及插件卸载重载等13项；两套截图已检查。源码及二进制身份、恢复记录均在该summary中。
上述小场景数据证明检查阶段省去了资产生产操作；正常Sync吞吐提升尚未测量。原Performance M3未验收结论保持不变。

用户随后授权The Shed实景Analyze，最终`shed04`完整通过18项host检查与8项source断言：1081个网格/原型、1289个材质槽引用、6934个纹理条目，完整9304行均与源metadata及Engine分页对应；原文件、GUID、源结构与Engine资产不变，21个导出/烘焙等入口guard调用0。
Blender AnalysisBegin→End约1.3523s（含测试截包/JSON记录），native点击→Engine完整结果ready约2.313s；2个chunk、JSON metadata1,728,277B。耗时不含进程启动、独立参考提取或后续截图，仅是同一已加载场景的一次只读诊断，不能与以前FullSync长烘焙直接做吞吐比。
源材质去重123种，树按槽引用计Bake1275、Direct12、Unknown2；纹理树含source引用3342和planned输出3592。完整树分清引用与资源身份的统计口径，也避免把计划输出当作已完成的文件。两个dust生成原型当前object-less复杂材质路径保留Unknown，没有通过误标Direct来减少计划工作。
实景报告和完整JSON/CSV：`F:/AiluEngine/TestArtifacts/blender-link-control/shed04/report.md`。4张实际Light/Dark Bake/Direct截图均已查看；此次没有修改生产代码或执行FullSync。

## 可迁移经验

当用户为了解工作量就必须先执行全部昂贵工作，应将“说明将做什么”与“真正执行”分成两个明确入口。分析结果必须来自实际路由规则，并使用独立无副作用的身份/元数据路径。
为异步分页设计revision时，必须同时识别快照和提供者生命周期；仅快照序号不足以隔离卸载重载后计数重新开始的提供者。

## 源码索引

- `Tools/Blender/ailu_live_link/analysis.py`：Analyze、实例/材质槽/source图元数据。
- `Tools/Blender/ailu_live_link/addon.py`：_timer、_ExecuteControl、_FullSync与首次同步授权。
- `Plugins/BlenderLiveLink/Src/LiveLinkControl.cpp`、`LiveLinkServer.cpp`：有界快照、epoch与worker控制出站。
- `Editor/Src/Widgets/BlenderLinkWindow.cpp`：原生树、分页、registry owner检查和局部按钮授权。
- `Test/BlenderLinkValidation/control_window_{wire_smoke,native,fixture}.py`、`Test/BlenderLinkControlSmoke.cpp`：功能与副作用证据。
