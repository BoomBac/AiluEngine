# M5　较小的运行时、渲染与工具残留

**状态**：待执行。以下均为审查中已定位的残留，各项可以分别提交和验证。完成本阶段后再一起更新全局进度。

| 现状与入口 | 建议处置 | 验收 |
| --- | --- | --- |
| [Core::ThreadPool](../../../../Engine/Inc/Framework/Common/ThreadPool.h) 的公开构造函数写全局指针，另有仓内无调用的静态 [Init／Shutdown](../../../../Engine/Src/Framework/Common/ThreadPool.cpp)。[EngineRuntime](../../../../Engine/Src/Framework/Common/EngineRuntime.cpp) 已用作用域对象持有实际后台池。 | 删除静态创建／销毁 API 和只写的 `s_is_inited`。Runtime 显式发布、撤销供 `Get()` 借用的池；直接构造的局部池独立运行。向仓外调用方说明显式所有权与重编要求。 | 冷启动、局部池并存、重复启动／关闭、待完成 future 和异常任务可观察。验证 TaskGroup、图像编码和 OIDN 后台任务的 drain 时机；维持后台池与 JobSystem 各自的职责。 |
| 同一线程池只分配和清理 `_timers` 与 `_task_time_records`，worker 没有写入任务时间记录。[Application](../../../../Engine/Src/Framework/Common/Application.cpp) 每帧清空记录，[EditorLayer](../../../../Editor/Src/Widgets/EditorLayer.cpp) 仅有旧计时窗口函数和勾选项。 | 移除无生产者的计时存储、读取 API、每帧清空和孤立的窗口／菜单项。独立核对线程状态是否仍有消费者。 | 检索计时生产与消费引用，运行后台任务 smoke；Profiler 与真实任务状态的现有用例继续通过。 |
| [EngineRuntime.h](../../../../Engine/Inc/Framework/Common/EngineRuntime.h) 和 [ResourceMgr.h](../../../../Engine/Inc/Framework/Common/ResourceMgr.h) 两处声明 `ResourceSystem = ResourceMgr`。 | Runtime 成员和构造直接使用 `ResourceMgr`，删除旧名称；仓外源码替换类型名并重编。 | Editor、Player、独立 CPU 宿主编译，资源初始化及关闭顺序与基线一致。 |
| [Renderer](../../../../Engine/Src/Render/Renderer.cpp) 创建 `DepthOnlyPass`，没有调度点；`_is_hiz_active` 是公开字段，仓内只有默认值 true 和延迟渲染调度处的一次读取。 | 删除未调度的 C++ Pass、持有成员及构造；移除该布尔开关，保持原分支位置对 HZB 的调度。保留材质／shader 的 `DepthOnly` pass 名称，[PostprocessStack](../../../../Engine/Src/Render/Features/PostprocessStack.cpp) 仍按名称查找它。 | 对比相同视图的 Graph pass 列表、深度输入和后处理结果；仓外曾设置该开关的客户端需迁移。 |
| DX12 [Exp 头文件](../../../../Engine/Inc/RHI/DX12/Exp)与[源文件](../../../../Engine/Src/RHI/DX12/Exp)的 DescriptorAllocation、DescriptorAllocator、DescriptorAllocatorPage、DynamicDescriptorHeap 八个文件全为注释。 | 删除这八个文件，保留实际工作的 DescriptorManager 与 DescriptorLifetime。执行前复核当前分支是否新增实现。 | Engine 的 CMake glob 重新收集源文件后构建通过；活跃分配器的生命周期回归通过。 |
| [资源扩展名集合](../../../../Engine/Inc/Framework/Common/ResourceMgr.h) 中 `.jpg` 重复；[根目录](../../../../PackAiluEngineSource.ps1)与 [Scripts](../../../../Scripts/PackAiluEngineSource.ps1) 的源码打包脚本只有根路径计算不同。 | 删除重复字面量。`Scripts/` 保留唯一打包实现；选定的仓内入口转调该实现，记录外部脚本路径变化。 | 对照原有扩展名集合。打包测试在隔离副本中运行，比较 zip 条目，避免替换 checkout 根目录已有的归档。 |

完成时记录受影响的公开符号和替代写法，更新 [threading.md](../../../architecture/threading.md) 以及相关架构页。图形功能按实际执行过的 CPU、GPU 和图像验证层级分别记结果。
