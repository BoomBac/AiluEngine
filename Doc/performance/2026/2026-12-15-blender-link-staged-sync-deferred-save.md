# Blender Link 全量同步与资产保存分阶段处理

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-15 |
| 范围 | Editor 主线程场景更新、资产注册与序列化 |
| 证据等级 | 修改前已有诊断记录；修改后源码分析与 Debug 编译链接，未运行 |
| 验证状态 | Debug 编译链接通过，运行验收由用户执行 |

## 问题与背景

Blender Link 的 Full Sync 会连续接收对象、材质、纹理和 Mesh。原路径边接收边修改正在使用的 Scene，
几何变化会使场景数据失效。Editor 的帧循环继续运行，后续帧可能反复重建 GPU Scene 数据。
同时，资源创建调用会生成资产文档、Mesh sidecar、复制纹理源并更新资产索引。大场景中，这些工作占用接收端主线程，
发送队列积压后 Blender 也会等待容量。

修改前的 The Shed Quick Preview 诊断记录位于 [分析报告](F:/AiluEngine/TestArtifacts/SP15/analysis.md)。
指定 Debug Editor 的一次同步从触发到确认 End 为 565.12 秒。记录到 591 次 GPU Scene 数据重建，
`scene.update_gpu_scene` 累计 142.57 秒。该计时是主线程的包含式区间，不能解释为 GPU 执行时间，
也不能与嵌套的 Apply 阶段直接相加。样本启用了诊断和协议录制，适用于定位工作来源。

## 根因与分析

每次接收 Mesh 后，组件绑定和几何失效都会进入正在更新的场景。若同一次同步跨多个帧完成，
场景更新便有机会在多个对象之间消费失效标记。三角形和加速数据的打包工作因此可能覆盖此前已经处理过的网格。
原报告的累计数据量与重建次数支持这一判断，无法单独据此推导每个对象的增量成本。

资产写入也在接收路径中发生。Mesh handler 生成文档与二进制 sidecar，Material handler 枚举属性并生成依赖，
纹理保存还会校验和复制源文件。报告中 `live_link.persist_mesh` 累计 104.93 秒，
`asset.save_candidate` 累计 115.31 秒，两者与其它区间有包含关系。

## 方案与工作流程

全量同步先将接收数据写入独立的 CPU staging Scene。接收期间不将这批实体加入当前渲染场景。
End 到达并完成检查后，提交过程在目标 Scene 的 entity mutation scope 内更新实体、层级与资源绑定，
由 scope 合并场景结构和几何失效效果。正常帧更新随后消费最终场景状态。增量消息继续使用既有场景更新路径。

```text
Blender Full Sync
       |
       v
CPU staging Scene -> End 检查 -> 目标 Scene 批量 mutation
       |                              |
       |                              v
       |                        后续场景与渲染更新
       v
Registry 中的 deferred 资源
       |
       v
用户 Save Assets -> 纹理 -> 材质 -> Mesh
```

`CreateDeferred` 为支持的顶层资源建立 GUID、运行时 snapshot 和依赖 residency。它跳过 handler Save，
因而接收阶段不生成资产 JSON 或 `.almesh`。纹理保留外部来源路径、预期 SHA-256 和导入设置。
显式 Save Assets 按依赖顺序调用保存路径，跨 Tick 推进队列。每次保存前核对对象、snapshot revision、
编辑 revision 和源内容。场景或挂载变化会停止当前队列，已保存前缀保留。

保存仍会执行 handler、文件复制、索引维护和发布。单项保存可能超过 Tick 的时间预算，
因为一项资产的保存调用不可在中途抢占。新 deferred owner 不写入其它资产的索引事务。
保存引用其它 deferred 资源的文档会被拒绝，需先保存依赖。源文件变化后须重新同步以建立新的内容证明。

## 性能原理

场景失效按批合并后，GPU Scene 更新可以在一批实体提交完成后消费最终状态。
预期减少在多个导入帧之间重复打包已有几何的机会。批量提交仍须创建或更新各实体、维护层级并建立资源引用，
总成本仍受实体数量、几何体积和目标场景规模影响。

延迟发布保留运行时资源与 GUID，使组件和环境贴图在保存前即可解析。接收路径省去文档编码和文件写入，
减少这些操作对消息消费的阻塞。用户触发保存时，序列化和源校验成本仍需支付。接收阶段仍会读取源文件和 CPU mip 数据以验证内容复用，
保存阶段再次校验源文件；本次没有消除所有 SHA-256、解码或纹理 IO 成本。

## 工程权衡

- staging 同时持有新数据和旧场景，提交前可能提高内存峰值。资源共享与 pin 约束决定可回收时机。
- 场景提交使用现有 mutation 边界。异常时需处理 staging 和已注册资源，已提交的场景修改不能依靠结束 scope 自动回滚。
- 材质使用独立版本 URI，避免接收新版本时改变旧场景的资源 current。未保存资源由 dirty residency 保留，
  丢弃仅适用于无消费者或依赖 pin、revision 匹配且从未保存的新 owner。
- 显式保存按纹理、材质、Mesh 排序。保存失败可重试，已完成资产保留。保存 Scene 前需要先保存其引用的资源。
  插件卸载后可通过通用资产保存入口处理仍驻留的 deferred 资源。

## 效果与验证

目前只有修改前的运行数据。源码显示场景提交和资产写入已移出逐消息接收路径，尚无修改后的同步耗时、
GPU Scene 重建次数或内存峰值数据。用户负责运行验收，本笔记不对加速比例或视觉结果作结论。

Debug 编译链接已通过，覆盖 Editor、AiluBlenderLiveLink 和相关 smoke 可执行文件；可执行文件未运行。
日志：`F:/AiluEngine/TestArtifacts/BS15/build-debug-04.log`。80 条静态头文件边界规则通过。构建中暴露的遗漏依赖采用前置声明和 CPP 直接 include 修复，
没有恢复 Shader/Material/GfxCommand 等公共头的重型传递包含，没有更改 PCH、preset 或编译配置。未进行编译性能复采，不宣称编译加速或与既有优化的实测对比。

## 可迁移的经验

流式导入跨帧时，先检查每条消息是否让消费者反复重建累积数据。可将准备与对外发布分开，
并在拥有场景的线程集中提交。资产身份、运行时引用和磁盘文档可拥有不同的完成时点，
但保存依赖、失败重试和释放规则必须清晰。

## 源码索引

- `Plugins/BlenderLiveLink/Src/LiveLinkStaging.cpp` 的 `CommitStagedScene`
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp` 的 `Begin`、`End`、`RegisterMesh`
- `Plugins/BlenderLiveLink/Src/LiveLinkPersistence.cpp` 的 `RegisterDeferred`、`SaveAssets`、`TickPersistence`
- `Engine/Src/Assets/AssetEditor.cpp` 的 `CreateDeferred`、`PrepareSave`、`DiscardDeferred`
- `Engine/Src/Framework/Common/AssetSystem.cpp` 的 `Finalize`、`UnregisterBatch`
- `Engine/Src/Scene/Scene.cpp` 的 entity mutation 和 GPU Scene 更新
