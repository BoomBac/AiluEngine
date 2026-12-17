# 大EXR预览的工作集估算与有界准入

## 问题与分析

EX16-n01快速预览18.630750s、失败0，末尾两张WoodenTable_03 4K EXR请求总耗时10.21/10.07s，
其中准入等待9.88/9.49s，剩余worker/消费等待仅0.33/0.58s。旧估算仍按64B/source pixel加两倍文件和小图输出，
两项约1.03GiB，超过768MiB preview pool，只能独占。持续到来的小图可通过first-fit绕过，形成大图拖尾。
当前OpenEXR已直接写入一份RGBA32F，旧TinyEXR额外整图副本不再存在，因此不能继续用旧工作集模型解释新流水线。

## 峰值测量

旧Engine SHA256为c58cafcd98b5b722a4df532101115fd15071bf6611d45b157bf73d83f80f7fde，保留在EX16-adm/baseline-runtime。
复用CPU-only ExternalTexturePrepareProbe，AssetSystem初始化后门禁，外部约2ms采样private/working set，
结合Windows PeakPagefileUsage/PeakWorkingSetSize与进程内最终高水位避免漏掉采样间隙。
单图每次为独立进程，两张4K各2次；另测同场景2K/1K各2次。原源文件只读，SHA/lease/尺寸/像素结构检查仍执行。

4K绝对private峰值约526–528MiB，相对门禁增量约275–314MiB；2K增量88–98MiB、1K约31MiB。
其中包含门禁后首次初始化、分配器漂移和结果引用，不能当纯codec malloc，也不是任意EXR的硬峰值上界。
四图批次旧实现三轮1.448/1.341/1.406s，private峰值增量约285–298MiB；baseline-batch-02保存有效样本。
baseline-batch是早期脚本误展开四图清单的无效对照，保留，不使用其中单图wall宣称批次提速。

## 实现机制与性能原理

仅已测scanline HALF ZIP/DWAA、1024/2048/4096方图→512分支采用：

```text
estimated_peak = 20 * source_pixels + 64 * output_pixels + source_file_bytes + 32MiB
```

16B/source pixel是一份RGBA32F显式源图，额外4B/pixel留25%空间；DirectXTex triangle使用scanline/输出行过滤，
并不新建第二份全源float图。64B/output pixel覆盖小图resize/mip/artifact复制余量，file项与32MiB覆盖codec/首用余量。
两张真实4K估算约372–377MiB，高于已测增量，并可在原768MiB pool共同准入；不是缩小真实解码内存或减少输出精度。
其他格式、压缩、tiled、FLOAT/UINT、形状、尺寸、preview尺寸及原图都保留原估算。

调度仍由AssetLoader owner与原TaskGroup负责。一个queued preview每被后发preview成功准入绕过就递增饱和计数，
达到4次（一窗并发量）后成为排空屏障，暂停更晚preview，等既有reservation释放后优先准入；更早请求顺序保持。
Cancel/Release/Unmount自然移除屏障，不另加全局队列/定时器。普通original始终按原budget/并发规则继续，不被preview屏障阻断。
初次设计也阻断后发original，审查发现“保留Ready original A→等待后发original C→C被preview P挡→P等A释放”的依赖环，
已在验收前收窄并增加明确回归，不能把全局阻断误当公平性保证。
4并发、768MiB preview、混合original256MiB、单项最大2GiB独占和Ready实际容量收费均不变。

## 权衡与验证状态

更准确的估算允许解码并行，实际批次private峰值可能上升；降低reservation不是降低进程峰值。
公平屏障可能暂时空闲worker以排空额度，是用少量吞吐机会换取有界绕过；caller持续保留Ready仍能延长等待，
因此只承诺后发preview成功准入最多4次，不承诺original流量下的绝对wall。估算也不覆盖全进程其他资源、公共初始化和外部持有的副本。

最终定向Debug构建通过。ExternalTexturePrepareSmoke213checks通过，包括四次绕过、取消、排空和上述原图依赖环；
TextureExrDecodeSmoke119cases/5341checks（实际84源）和TextureExternalPreviewSmoke310checks通过。
最终Engine SHA256为4958bf10ac7b32a50b0870b32565431d3db65d1c1d8239e670428c771a24b080，原/新源码二进制来源在EX16-adm/provenance.json。

优化后独立单图4K绝对private约526–527MiB，与旧版526–528MiB基本相同；增量267–285MiB仍随门禁初始化漂移，
不能把增量差称为decoder减少了内存。新四图批次三轮0.838/0.843/0.841s，中位0.840867s，旧中位1.406038s，约减少40.2%。
在途准备峰值2→3，两张4K可同时准入；最大reservation1057.27→748.95MiB，后者低于原768MiB预算。
批次绝对private545–548→785–786MiB，门禁后增量285–298→530–547MiB；以更多实际并行内存换取较短等待，不能声称进程峰值下降。
probe保留每图reference artifact用于字节一致检查，引用在loader reservation之外；原图双SHA仍执行，OS cache不受控，CPU进程测试不代表GPU内存。
原始逐项与batch数据在baseline-single/baseline-small/baseline-batch-02、optimized-single/optimized-batch的memory-summary.json和samples.json。
真实快速预览 `EX16-n02/s/scene_0` 原生PASS、sender/本次Engine End关联审计PASS；同源/Debug/仓库addon operator/
timing-only/lightweight/preview-only，源SHA一致、Editor/Test/实测Engine二进制一致。

| 指标 | EX16-n01 | EX16-n02 |
| --- | ---: | ---: |
| 首次owner preview_ready | 18.630750s | 17.916394s |
| 最长单项准入等待 | 9.877788s | 2.119639s |
| 跨票累计准入等待 | 80.408616s | 65.128779s |
| Blender外层发送完成 | 14.096830s | 14.080855s |
| 跨票worker累计elapsed | 35.742941s | 36.280388s |
| 峰值估算reservation | 1057.27MiB | 767.64MiB |
| 预览失败/待绑定 | 0 /0 | 0 /0 |

本次就绪观测减少0.714s（3.8%），producer基本相同，worker累计没有减少；收益来自调度重叠和尾部改善，不能归因成codec更快。
新的Top10拖尾已是greenhouse/floor PNG等，两个WoodenTable 4K EXR不再位列；新summary没有其逐票完整记录，不能捏造它们的精确新等待值。
原图378项未等完成，full_resolution_ready=false。两轮均为单次Debug观测、OS cache不受控，不是稳定性能或最早GPU显示帧验收。
全Editor 1s采样private峰值旧8.31GiB、新8.11GiB，仅为采样下界，不能由此证明全进程真实峰值下降；无独立VRAM峰值结论。
Editor/Blender exit0、原blend及全部依赖不变、12项共享文件恢复、原生日志错误0；verification.json十项审计通过。
本小步实现与指定验证完成，完整M4/视觉/后台原图与离线重开仍独立。

## 可迁移经验与源码

诊断大任务时拆开“准入等待”和“实际服务时间”，避免将调度滞留误判成慢codec。
codec输出布局改变后应重新检查工作集模型；保留实测余量，按明确适用范围收窄，不能全局缩放一个经验常数。
有界first-fit需要防止大请求被持续绕过；预算和公平是两个独立问题，增预算不能替代顺序保证。

- TextureImporter.cpp：EstimateExternalDecodeMemory，直接RGBA32F EXR路径。
- AssetLoader.cpp：ExternalPrepare、DispatchExternal、Ready reservation回收。
- TextureExrDecodeSmoke.cpp：header-only估算范围/回退与真实84图像素回归。
- ExternalTexturePrepareSmoke.cpp：4次绕过/排空/取消/混合/Ready保留。
- EX16-adm/Measure-Memory.ps1：任务专属门禁监控；memory-summary.json和samples.json保留原始计数。
