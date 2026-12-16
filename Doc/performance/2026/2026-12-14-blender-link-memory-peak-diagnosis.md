# Blender Link 大场景纹理内存与峰值排查

> 2026-12-14；本轮有界诊断完成，完整峰值归属仍有缺口。以下区分实测、静态资源核算和待验证假设；没有宣称完整 The Shed 成功或内存问题已修复。

## 问题与背景

The Shed 的完整 native 同步多次在约659次 bake、727个 Material 附近因 DX12 分配失败中断。Editor private 曾达到约54.5GB，
而源文件及压缩纹理依赖的体积远小于这个数。需要确定是资源表示放大、重复副本、未退休上传内存，还是其它未记账分配。

本次先复用原失败录制中最后一个完整 record 到 sequence2512 的前缀，避免重复进行 Blender 烘焙。
它没有合法 End，不能用来证明完整同步、prune 或全场景视觉正确性。诊断保持2048默认分辨率、实际渲染、Debug候选、DRED和upload诊断；
在 queue0 后通过现有只读 memory API 抓一次分域快照，由原 Performance runner 负责进程、锁及配置恢复。

证据根：`F:/AiluEngine/TestArtifacts/blp4-20261213/resume-20261214/`。
输入SHA：`6c420b1b5d9b3ea6798e7f5c127ccf33d53043734ca1ae90de918fb399eb9f06`。
初始采样候选见 `candidate.json`，最新身份投影修复候选见 `candidate-projection01.json`，均包含匹配的 Player ABI；本轮代码还包含工作区中此前已有的其它修改。

## 根因分析：已经测到什么

`memory-prefix01` 达到 last2512/queue0，Apply failure=false；终点只读 observer 前后仍为同一 owned checkpoint。
以下均以十进制GB解释；**这些域有不同覆盖范围，不能相加去解释 PSAPI private**。

| 域 | 实测字节 | 含义 |
| --- | ---: | --- |
| PSAPI private | 54,023,712,768 | 进程私有提交，不能等同物理RAM |
| CPU payload used | 23,710,912,844 | 已实现 provider 的CPU载荷子集 |
| 其中 Texture2D | 23,304,899,911 | 1212个实际对象的CPU载荷 |
| 其中 Mesh | 349,951,485 | 320个实际对象的CPU载荷 |
| Allocator requested | 23,878,942,708 | 引擎显式 allocator 请求量，不覆盖所有CRT/driver分配 |
| Allocator reserved | 23,888,764,292 | 与requested差9,821,584 B，未显示几十GB缓存页滞留 |
| GPU logical | 24,663,500,844 | wrapper逻辑需求，不能等同物理驻留 |
| Unique native backing | 26,727,153,664 | managed ledger及inventory可见的唯一backing，不等同PSAPI或驻留 |
| DXGI local usage / budget | 27,103,387,648 / 11,089,571,818 | 实际适配器预算域，已明显超预算 |

对象明细显示这1212个Texture2D对应1212个managed native allocation，合23,357,358,080 B，retiring=0。
这排除了“这些Texture各自多保留多个managed native旧版本”作为几十GB额外占用的解释。
但该次初始采样中直接创建的Texture UPLOAD staging尚未进入managed ledger，所以仅凭该采样不能排除command-held staging；后续补齐Tag的证据另见下文。
GPU texture heap的空闲range约1.59GB，也不足以单独解释额外几十GB private。

数据来自 `memory-prefix01-observer/observation/{stats_000,snapshot,summary}.json` 及其中引用的三域完整inventory。
终点observer共10次RPC、约2.14秒，GPU/CPU统计各自保留frame/time/coverage；它不是原峰值瞬间的原子跨域快照。

## 资源表示为何已经达到23GB

独立解析727份wire Material JSON、2384份dependency记录和PNG IHDR，按内容及导入recipe去重，静态得到1145个PNG recipe：

| 类别 | recipe数 | 按当前RGBA8完整mip链核算的字节 |
| --- | ---: | ---: |
| color | 345 | 7,516,192,308 |
| normal | 339 | 6,643,777,084 |
| data | 461 | 8,735,336,516 |

这些PNG合22,895,305,908 B，不包含非PNG引用、World EXR及引擎默认对象；不能用1145与1200次decode的差值认定重复导入。
补齐其它格式后，原前缀引用的唯一encoded内容为1200份：1145个PNG共1,305,555,413 B、53个JPG共29,223,367 B、2个EXR共4,203,354 B，
合1,338,982,134 B。对应当前完整mip累计decode为23,297,959,032 B，约17.4倍；1200份unique encoded与1200次decode对齐，
本次核算未显示同一encoded被大量反复导入。该对账仍不用于解释PSAPI未覆盖域。
进一步按actual对象名与prefix dependency target stem逐项join，这1200个导入Texture分别对应1200个不同encoded SHA，未见同encoded的多实际Texture对象；
剩余12个对象均为默认UI图标、blue noise、IBL等，共约6.94MB。此结果仍不排除“不同编码容器、相同解码像素”的冗余。
压缩文件体积不会直接决定运行时体积：2048² RGBA8的base level为16MiB，完整mip链约21.33MiB。
源材质经保真bake按不同身份展开后，资源数量也不能只看原始材质数。

这项核算与live Texture CPU载荷23.305GB量级一致，说明至少这部分是**实际长期载荷**，不只是累计decode计数。
现有`Texture2D::_imported_pixel_data`保留canonical完整mip链，供CPU访问、重建与复用proof使用；安装imported backing时会释放constructor shadow。
Material精确Texture引用和Scene consumer demand维持真实资源需求；weak reuse facts不拥有这些载荷。
`LiveLinkSession::_textures`虽然是强Ref map，但UpsertMaterial/UpsertWorld入口会清空它，不能按成员类型推断为整次同步的永久缓存。

## 可优化机制：严格灰度data纹理，尚未实施

流式逐张扫描461个linear data PNG recipe，避免一次性加载全部图像。355个8bit PNG严格满足每像素`R=G=B、A=255`，
对应RGBA8完整mip链7,941,215,100 B。若实现正确的R8 storage及灰度replicate读取契约，理论载荷可为1,985,303,775 B，
即每份CPU或GPU纹理表示可减少5,955,911,325 B。这是基于实际像素的静态上限，**不是已实现或实测的private峰值收益**。

另106个非8bit PNG合794,121,416 B仅记录，未用Pillow的8bit转换来冒充WIC等价证明。
不能直接将现有RGBA改成R8：当前SRV默认通道映射、CPU GetPixel语义、mip生成、artifact/cache recipe都需要一致；sRGB也没有可直接替换的R8 sRGB格式。
符合条件的linear灰度可以在不降低2048分辨率、不做BC压缩、不丢有效信息的前提下优化，但应独立验证旧资产与所有消费者。

扫描报告：`memory-peak-rootcause01/source-channel-analysis.json`；扫描耗时约29.2秒，仅CPU/只读源数据，没有修改图像或资产。

## 仍未归因的部分与下一项诊断

CPU allocator近23.9GB、private约54GB，仍有较大未覆盖域。不能把CPU载荷和GPU backing简单相加后宣称已锁定private组成。
现有证据尚未直接证明CRT副本、driver/debug内存或长期checked-out command的直接UPLOAD保留究竟占多少。

源码正常路径中，Texture upload的局部ComPtr交给`D3DCommandBuffer::_barrier_resources`，available且ready的pool collector会在真实fence完成后清理。
checked-out/open/started未stamped命令必须继续pin；当前memory pools没有这批direct COM资源的完整live字节census。
下一诊断保持同binary/输入/DRED，仅暂时关闭D3DContext的debug配置分支，并在终点即时抓VirtualQueryEx区域元数据和相同memory snapshot。
此开关也影响DXGI debug、experimental ShaderModels及pipeline-cache eligibility；对照结果不能唯一归因某个debug runtime库。
原runner以现有锁及finally精确恢复配置，GBV/validation-report环境亦保存恢复；该实验不用于正确性或性能验收。

`md02`已取得同last2512/queue0终点数据：debug分支关闭后PSAPI private仍为54,047,649,792 B，allocator requested与开启时完全相同。
VirtualQueryEx在同一个query-only进程handle下重新核验owned身份，完整扫描11,272个region（约0.909秒），未读取任何内存内容。
MEM_PRIVATE合53,875,122,176 B，其中保护属性`0x404`（READWRITE|WRITECOMBINE）为27,729,571,840 B，普通READWRITE为26,138,308,608 B；
MEM_MAPPED为2,161,455,104 B、MEM_IMAGE为519,135,232 B，分别记录。
这否定了“关闭该debug配置分支即可消除主要放大”的假设，并把重点缩小到带WC属性的图形内存区域。
保护属性仍不等于owner；尚不能单凭它断言是DEFAULT backing/driver映射还是未退休的direct-UPLOAD。
下一小机制case将单独分配并实际使用1GiB普通DEFAULT纹理，再独立分配/Map同量UPLOAD，比较同域阶段增量及释放后状态，避免反复整前缀猜测。

### DEFAULT / UPLOAD 小机制实测

新增test-only `RhiValidation --case MEMORY-REPRESENTATION` 已完成，内部报告恒为 `DIAGNOSTIC_ONLY`，outer PASS仅表示API、实际fence和cleanup通过。
它在同进程中依次持有64个2048² RGBA8/单mip/flags-NONE的committed DEFAULT纹理，及独立64个16MiB UPLOAD buffer；两臂互不同时留存。
DEFAULT用一个16MiB scratch初始化全部纹理，真实GPU fence完成并释放scratch后采稳态；不保留CPU像素。结果来自 `memory-representation01/`：

| 同域相对各自baseline | PSAPI private增量 | VirtualQuery private WC增量 |
| --- | ---: | ---: |
| DEFAULT仅分配、尚未GPU使用 | 1,075,843,072 | 1,073,741,824 |
| DEFAULT已复制且fence完成、scratch owner已释放 | 1,092,653,056 | 1,090,519,040 |
| DEFAULT owner已释放/collect | 252,157,952 | 251,658,240 |
| UPLOAD分配、尚未Map | 1,075,834,880 | 1,073,741,824 |
| UPLOAD已Map逐页触写 / Unmap但owner仍持有 | 同上 | 同上 |
| UPLOAD owner释放/collect | 0 | 0 |

这直接证明**当前机器的普通DEFAULT native分配本身也会产生private/WC区域**，WC不能被当作仅属于UPLOAD的标记。
DEFAULT释放后仍观测到约240MiB WC残留，实验没有以“显式owner归零”推断所有driver/backing缓存立即归零，也没有强制trim。
该1GiB条件在GPU预算内；不能据此精确外推过预算大场景的所有driver内存。每阶段保留了DXGI usage/budget、heap properties与原生requirements。

为补齐大场景direct staging的归属缺口，2D initial full-upload helper已接入现有`TagCommittedResource(kUpload,{ID(),AllocationOwnerId()})`。
它只添加既有ledger/private tag/destruction notifier，不改变native分配、强owner或fence；CPU-UPLOAD backing不称为VRAM。
真实小纹理验证open command时helper为1/64KiB，open collect仍保留；提交真实fence完成、pool与allocator collect后helper为0，primary仍为1。
`texture-tagged01`窄生命周期断言通过，但整体在原Graph EndFrame外部ownership断言失败；该原始FAIL保留。
后续确认是读回测试helper在同步提交后仅将command归还pool，却未清理frontend持有的Texture Ref；实际fence完成后先Clear再Release，
不修改原等值断言。`texture-tagged02`整体TEXTURE-INTEGRATION **PASS，1869 checks、debug errors=0**，含完整两mip读回和三帧外部资源identity/owner一致性。
计数随实际窗口/像素尺寸变化，不将1869当作固定测试数量合同。

### 原前缀的staging归属与身份投影缺口

`mt03`沿用原2512前缀，新增Tag后的终点仍为MEASURED_PARTIAL，无End；Editor/observer正常退出、12项配置恢复和owned清理通过。
1200个源纹理的内部owner聚合均为allocationCount=1、retiring=0，物理字节与primary一致，未显示终点仍由同owner长期持有额外initial-upload helper。
但严格外部identity join **FAIL1200**：automation的managed allocation两ID为0，而顶层对象ID正确。不能把内部聚合证据升级成严格join PASS。

源码确认`D3DContext::QueryNativeResourceBackingInfo`遗漏从allocator结果拷贝resource/owner ObjectID，现已补齐；automation导出四个ID为十进制字符串，
避免JS的53bit整数限制。Tag本身不新增强owner；资源销毁沿用已有notifier和collector。原mt03零值JSON和失败报告保持原样，没有回填。
`candidate-projection01.json`对应Debug四目标构建通过，原生projection断言及上述TEXTURE-INTEGRATION通过。

最新真实IPC小场景审计`nullmesh-input02/ipc-identity-audit01.json`为 **PASS_SMALL_IPC_IDENTITY**：
390个managed standalone primary（45 Texture、80 RenderTexture、265非共享buffer）的wrapper/resource与frozenOwner/owner四ID全部精确匹配，0违规；
116个共享slice明确排除。23个buffer的resource ID与owner ID不同，审计分别验证对应关系，没有错误要求两者相等。
该结果验证修复后的实际导出链，**不是重新采集1200纹理的整前缀证明**。

因此当前证据支持：canonical纹理载荷解释了约23.3GB；本机DEFAULT native分配也会贡献private/WC；关闭debug配置不能移除主要放大；
终点未见initial helper的额外owner聚合。仍不声称54GB所有字节均已逐项归属，更不将settled无End前缀当作历史OOM峰值的原子快照。

R8候选必须保持CPU/GPU读取、mip、缓存身份、序列化及可写纹理的兼容语义。
当前没有修改格式、分辨率、压缩质量、Residency预算或OS内存配置，也没有实测内存下降。

## 工程权衡与可迁移经验

先把资源数量、格式、mip和实际载荷核实，再讨论泄漏：大文件数量、压缩体积、累计decode、活跃载荷与进程commit都是不同指标。
同时，provider覆盖的自有内存接近合理值也不能证明整个进程不存在异常；必须保留未托管资源和CRT/driver域的缺口。
在完整producer成本很高时，保留依赖的同字节录制流可以降低诊断迭代成本；无End的前缀始终只能提供该范围内的证据。
对严格灰度数据，寻找“格式比有效信息更宽”的放大，比无依据下调画质更具有可迁移性；任何收窄都必须包含读取语义与缓存身份。

## 源码索引

- `Engine/Src/Assets/{TextureImporter,TextureArtifact,AssetHandlers}.cpp`：解码、mip、artifact与runtime创建。
- `Engine/Src/Render/Texture.cpp`：canonical imported backing、CPU访问、payload统计。
- `Engine/Src/RHI/DX12/{D3DTexture,D3DCommandBuffer,D3DContext,D3DGpuMemoryAllocator}.cpp`：native texture/upload、fence owner、debug配置与ledger。
- `Engine/Src/Render/CommandBuffer.cpp`：RHI pool available/ready claim及锁外清理。
- `Editor/Src/Automation/AutomationEditorService.cpp`：只读memory统计、snapshot和一致分页。
- `Test/BlenderLinkPerformance.py`：隔离runner、prefix边界、配置控制与恢复。

当前结论仅为诊断证据；完整M4 gate、完整场景End与最终同条件收益仍未完成。
