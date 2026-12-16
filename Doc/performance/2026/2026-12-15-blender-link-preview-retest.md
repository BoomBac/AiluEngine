# The Shed 快速预览复测：集中提交场景与延迟保存

2026-12-15，用户完成部分优化后要求重编Blender Link DLL并复测。本轮只构建和采集，没有新增生产优化代码。
证据等级为单次Debug原生同步计时与完成审计，未执行完整几何、图像、显式保存或离线重开验收。

## 背景与机制

旧同步在资源到达时持续修改活动场景，并同步保存资产。大场景流式导入使GPU Scene反复重建，且保存准备、序列化和索引更新阻塞后续Apply，
发送端因接收队列背压等待。上次单次Quick Preview耗时244.436秒，期间GPU Scene重建501次。

当前源码使用staging scene承接完整快照，在End集中提交活动场景。Mesh、Material和Texture通过`AssetEditor::CreateDeferred`登记内存身份，
资产JSON、`.almesh`和索引改为显式Save Assets时提交。集中更新减少中间状态的派生工作；延迟保存则将持久化成本移出了同步关键路径。
两种机制必须分开解释：减少重复场景重建是工作消除，延迟保存是改变执行时机，不代表相同保存工作已变快。

## 方法与结果

构建：`cmake --build --preset build-debug --target Editor AiluBlenderLiveLink`通过。
使用同一The Shed源、Blender 5.0.1、24模块隔离installed add-on、相同EngineConfig及可见Editor。
每次新建隔离工程与进程；Blender加载和连接后显式触发一次Preview。窗口结束条件为sender drained且本次Engine-applied End已确认。
启动、源复制、依赖hash不计入窗口。OS文件缓存不受控，两组各一个样本，不是稳定收益或Release性能验收。

| 指标 | 2026-12-14 | 2026-12-15 |
| --- | ---: | ---: |
| 触发至完成 | 244.436s | 94.006s |
| Blender生成（含背压） | 122.391s | 75.090s |
| 生成后排空 | 102.675s | 12.733s |
| 生成期间capacity wait | 80.409s | 29.891s |
| Engine Apply累计 | 128.029s | 72.516s |
| Mesh Upsert累计 | 66.037s | 17.535s |
| Material导入累计 | 61.589s | 54.572s |
| Texture加载累计 | 48.410s | 49.699s |
| 活动场景更新累计 | 73.922s | 0.695s |
| GPU Scene更新累计 | 68.029s / 501次 | 0.273s / 1次 |
| World处理 | 11.320s | 11.373s |

本次窗口减少150.431秒。表中含父子、跨进程或重叠阶段，不能整表相加，也不能用各阶段差值相加推导总收益。
新运行集中提交一次、1158实体，登记deferred资产940次；未执行Save Assets，测试工程未生成BlenderLiveLink资产文件。
材质bake batch/pass均为0。纹理加载几乎未变，成为当前主要成本之一。

## 可比性、权衡与限制

两次wire消息数、几何总载荷724,503,956B和解码完整mip总量6,604,629,912B一致；source、settings、Blender和add-on SHA一致。
这不是全部内容相等证明，`unique_geometry_bytes`去重统计也未要求相等。
两次都有同一同名计数集合的88次EXR纹理不可用告警（84个文件名），本轮没有将缺失纹理判成视觉通过；未把它们作为新增优化效果。

新运行实际End、staged commit及两端消息计数审计通过，Editor/Blender均exit0，12共享文件恢复，原源与依赖不变。
延迟资产在显式保存前不能当作durable；需要源文件持续可读，并按依赖顺序保存。新机制的保存耗时、保存失败恢复和离线重开不在本次范围。
单次结果表明当前配置下同步等待缩短；不证明所有优化独立贡献，也不扩展为完整M4通过。

## 可迁移经验与源码索引

完整快照的流式接收不必等同于活动场景逐条提交；中间状态只要不需要被消费，就应避免反复更新整场派生数据。
将持久化移出交互关键路径时，要显式暴露未保存状态，并在计时对照中说明完成定义的变化。

- `Plugins/BlenderLiveLink/Src/LiveLinkStaging.cpp`：`CommitStagedScene`。
- `Plugins/BlenderLiveLink/Src/LiveLinkPersistence.cpp`：`RegisterDeferred`、`SaveAssets`及保存顺序。
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`：完整快照End与资源导入。
- `Engine/Src/Assets/AssetEditor.cpp`：deferred owner、显式保存事务。
- `Test/BlenderLinkPerformance.py`及`BlenderLinkPerformanceExport.py`：显式触发计时、关联End与finally恢复。

证据：`F:/AiluEngine/TestArtifacts/shed-preview-20261215-01/build.log`、`s0/scene_0/summary.json`、
`s0/scene_0/preview-comparison.json`。后者保存两组数值、二进制SHA、配置和工作量核对及证据hash。
