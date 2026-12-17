# 预览同步期间的资源驻留观察成本

日期：2026-12-16。场景：The Shed，i7-8700 / GTX 1050，Debug，timing-only、轻量状态采样、preview-only。
本轮只处理预览就绪之前的 owner 工作，不等待原图升级。当前状态：Debug/CPU回归与原生复测通过；局部维护成本下降，未观察到整链路提速。

## 问题与定位

整数比例纹理缩图优化后，`PS16-05/shed/scene_0` 首次 preview_ready 为144.243s。
Engine collector 从 Begin 到 next-Tick boundary 记录144.039s；mesh_upsert累计40.291s，其中derived_data20.985s；
asset.trim_residency累计26.280s，source_hash17.809s。驻留观察发生558次，累计扫描342194条资源记录。
这些是主线程inclusive wall，不是采样CPU；嵌套区间、producer和worker时间不能相加。

Producer generation53.528s后仍有35.821s drain；接收端队列高水位约256MiB，capacity wait累计57.410s。
这说明只看发送完成时间不足以定位预览瓶颈，owner在应用消息之间的常规维护也会延长排空。
Producer自身另有world17.380s、instances24.310s（含static merge14.100s）；本轮保留为后续独立候选。

源码确认驻留观察的两类冗余工作：

- 扫描每条记录调用返回值副本的 `AssetDatabase::Find`，刷新dirty pin时再次复制同一记录；
  字符串和依赖数组随记录复制，观察逻辑只需要guid与subasset归属。
- 取得resident entry后再次查找handle并复制ReadState；没有预算时仍在淘汰前后计算完整载荷/RHI统计，结果没有压力判断消费者。

26.280s是整个trim，不是以上每个机制的独立耗时，优化前没有子阶段数据，不能声称这些复制占满该区间。

## 实现机制与性能原理

Database增加私有 `FindRecord`，供已有friend AssetSystem在owner稳定点短暂借用元数据。
公开Find仍返回独立副本，worker输入与其他消费者契约不变。Trim及dirty refresh直接读取记录；
扫描使用刚取得的resident entry状态和handle，仍在dirty pin刷新之后读取最新pin数量。

借用只存在于无Catalog修改、无用户回调的观察片段。RefreshDirtyResidency内部的PinAsset只读取目录并更新pin；
候选队列复制Guid，进入淘汰和通知阶段之前已结束借用。没有跨帧或跨线程引用。

完整载荷统计仅在当时启用CPU/GPU预算时计算。每次成功淘汰通知之后重新判断当前预算，
因此回调启用或修改预算仍会在处理下一候选前得到新统计；关闭预算后不再做无消费者统计。
原有epoch失效、dirty保护、grace排序/期限、destructive boundary、Registry EvictGroup的最终检查保持。

收益来自减少每条元数据的动态分配/复制、重复handle和state读取，以及无预算的全量统计；
并未降低扫描频率、修改预算大小或跳过安全检查。算法仍为全量观察加候选排序，不保证任意规模下常数时间。
增加 `asset.trim_observe`、`asset.trim_measure_pressure` 和pressure measurement计数，以便后续区分观察和其他维护。

## 工程权衡

私有借用约束比值副本严格，因此不将其作为公开API；未来若在观察路径加入Catalog修改或回调，必须重新审查借用寿命。
resident entry状态复用依赖当前owner稳定点：两次读取之间只有pin调整，不改变load state。
未采用跨帧Catalog缓存或降低扫描频率，避免新增失效协议、延迟dirty保护或拖延grace淘汰。
未同时优化Mesh或producer，以便本小步能独立验收。

## 验证与效果

证据目录：`F:/AiluEngine/TestArtifacts/PS16-06/`。Debug定向构建通过；既有AssetResidencySmoke通过198 checks，
覆盖pin/dirty、grace重新观察、预算压力、回调重新获取、版本依赖、remount/shutdown。
首轮 `shed/shed/scene_0` FAIL：状态RPC等待Main超时，没有观察到preview_ready，不能报告为就绪成绩。
该轮trim累计13.772s，560次扫描、328777条记录，observe13.586s，pressure测量0次；End后的Scene UpdateGpuScene单次32.335s。
原基线trim26.280s、558次扫描、342194条记录；扫描工作量和运行环境不完全相同，以上只说明观测局部成本下降。
失败轮系统可用RAM最低82878464 bytes（约79MiB），原基线5153824768 bytes（约4.8GiB）；
Editor峰值private约7.71GiB，基线约7.86GiB，并未增加。主机内存压力是干扰因素，未采集hard-fault/等待链，不能据此断言32s根因。
Editor/Blender均exit0、源/依赖不变、配置恢复、D3D error0；失败证据保留。

相同二进制/门禁的 `shed-repeat/scene_0` 复测PASS，结果如下：

| 指标 | 优化前 PS16-05 | 优化后 PS16-06 repeat |
| --- | ---: | ---: |
| preview_ready首次观测 | 144.243s | 162.855s |
| trim累计inclusive wall | 26.280s | 14.973s |
| trim扫描次数 / 记录数 | 558 / 342194 | 586 / 343723 |
| trim淘汰group数 | 11 | 11 |
| mesh_upsert | 40.291s | 48.627s |
| mesh.build_derived_data（嵌套） | 20.985s | 25.295s |
| render_frame | 36.792s | 47.847s |
| reuse_source_hash | 17.809s | 21.071s |
| Scene UpdateGpuScene | 0.393s | 0.525s |

复测observe14.805s，pressure测量0次；以几乎相同扫描记录数，trim观测减少11.307s（43.0%），
但整体就绪反而增加18.611s（12.9%）。未修改的Mesh、render、hash区间均更慢，说明本次whole-run差值不能简单由单个局部机制解释；
每侧仅一次有效就绪成绩且没有受控CPU负载/OS cache，不将其归因为代码导致的整体回归，也不声称预览速度改善。
复测最低可用RAM约9.73GiB、Scene UpdateGpuScene恢复到0.525s；首轮32s停顿没有复现，内存压力根因仍未证实。

`comparison.json` 审计PASS，`performance_verdict=NO_OBSERVED_WHOLE_PATH_GAIN`：源/全部依赖、add-on、配置、消息计数及几何载荷字节一致，
84个预览失败未变化，292项后台原图不等待；两轮进程exit0、源与配置恢复、D3D error0。
前后Editor/Engine/Plugin均因Debug依赖重建而改变hash；两轮优化后运行的这三项及Blender hash完全一致，已单独核验。
原生PASS是当前run关联/退出/恢复和preview_ready观测，不是完整源质量或视觉验收。
本轮不修改纹理过滤和sRGB语义；不把capture transport或run审计通过称为全源视觉通过。
20s目标仍未达到。下一候选为直接阻塞Apply的Mesh/BVH构建：BuildRange每个内部节点分配五个临时数组；
可尝试构建期间复用工作区，但须独立验证节点、重排索引与遍历结果一致，尚未实现或测量收益。

## 可迁移经验与源码索引

资产同步中的常规维护可能随持续发布反复触发。查看临界路径时，既要统计单个import，
也要观察两次消息应用之间的目录遍历、元数据值复制和诊断统计。先查清统计是否有实际消费者，
再在有明确owner/lifetime的窄片段用借用消除复制；不要把所有Find都改成长期持有裸指针。

- `Engine/Inc/Assets/AssetDatabase.h`、`Engine/Src/Assets/AssetDatabase.cpp`：私有FindRecord与公开Find。
- `Engine/Src/Framework/Common/AssetSystem.cpp`：RefreshDirtyResidency、TrimResidency、ResidencyDiagnostics。
- `Engine/Src/Assets/AssetRegistry.cpp`：QueryResident、QueryResidency、EvictGroup。
- `Test/AssetResidencySmoke.cpp`：驻留生命周期和预算回归。
