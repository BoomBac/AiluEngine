# Blender Link：以可验证事实复用资源，并缩短纹理暂存的生命周期

| 项目 | 内容 |
| --- | --- |
| 日期 | 2026-12-13 |
| 范围 | 同进程、同工程/挂载、同 Blender 来源的重复 Full Sync；导入纹理 CPU backing 与 DX12 上传暂存 |
| 核心机制 | 同步状态与资源事实分离；完整输入及当前状态验证；单份 canonical CPU backing；按实际提交 fence 退役 staging |
| 证据等级 | 源码机制、CPU/Blender 原生合同、DX12 字节读回及有界真实协议生命周期已验证；整景与最终性能比较需单独判定 |

## 1. 问题与背景

Full Sync 是一次权威对账：Engine 必须重新接受对象、层级、可见性、材质槽及最终的 prune-unseen。它不等于每次都必须重新创建输入未变的纹理、材质和 Mesh。
旧 `Begin` 同时清理实体跟踪和资源 maps/cache，使“忘掉本轮同步状态”也忘掉了此前已完成转换和持久化的资源。材质或 World 再次出现时，
即使输入相同，也可能重复解码、生成 mip、创建纹理、上传和保存。M3 已减少索引写入及小组保存固定成本，但无法消除这些重复转换。

Blender 端已经有 `_payloads` 和四条目 atlas LRU。本次没有另建烘焙缓存，也没有放松原有 per-object bake identity、默认 2048 或材质保真策略。
真正缺少的是跨 Full Sync 验证“缓存输入及输出仍相同”的证据，而不是再加一层按名字查询。

大场景 cold 路径还存在另一个独立问题：每个导入纹理的 CPU backing 和上传暂存存活多久。资源复用主要消除 warm 重复工作，
不能修复 cold 期间每个新资源都付出的长期内存成本，因此需要分别处理。

## 2. 根因：资源身份、内容和存活是三件事

同一路径不足以证明同一内容：用户可以在保留文件大小和 mtime 时重写图像。现有通用 `CalculateSourceFingerprint` 的 size/mtime 快速缓存不能承担本阶段的唯一内容证明；
现有 `HashTextureImportSetting` 也未覆盖完整 sampler。M4 没有顺手修改全引擎 artifact 系统，而是在 Live Link 边界建立完整 recipe 与 SHA-256 证明。

同一 GUID 也不足以证明当前对象仍是此前保存的版本。Registry 可发布新版本、资产可被编辑或删除、项目可卸载重挂，
还可能存在绕过 authoring revision 的公开 runtime 属性修改。反过来，weak reference 仍可 lock 也不表示它就是 Registry current：其它消费者可能仍保留旧 snapshot。

因此复用必须同时回答：输入是否相同、目标资产是否仍 durable/current、当前 runtime 语义是否仍符合已记录事实。只满足其中一项时仍走正常导入路径。

## 3. Engine：保留事实，每轮重建同步状态

### 3.1 生命周期和所有权

每次 Begin 仍清理 seen、incoming revision、parent/object mapping、pending bindings 和同步错误状态，并从当前 Scene 的源标签重建实体关联。
跨轮保留的是值元数据和 weak 对象事实，不保留实体指针、旧 Scene 组件或上一轮的 `_mesh_revisions`。

作用域包含 source GUID、项目资产根/数据库位置与 schema 标记，并检查 Scene identity、Storage mount epoch 和 Registry lifetime。
改变来源、Scene 或挂载边界时清理事实；Clear/plugin 卸载也清理。断连后的完整同步仍必须重新对账，不能用已有资源事实代替合法 Begin/End。

`LiveLinkReuse::Cache` 使用 LRU，默认最多 16384 项、64 MiB 逻辑元数据；超大项不准入，分配失败只导致缓存 miss。
这里的 Bytes 包含 key、签名、URI 和结构等逻辑存储，不是 allocator 物理 RAM，也不是 GPU residency。精确 Mesh cache 保持独立的 1 GiB canonical payload 上限与 weak ownership。
资源的实际强引用和 Residency 需求仍由本轮同步绑定、Scene、Material、AssetSystem 及命令所有者承担。

### 3.2 命中不是一次字符串查找

```text
收到完整资源输入
  → 对源文件完整 SHA-256，建立当前命令内短 read lease
  → 输入内容 + 完整 recipe / canonical payload 查询事实
  → AssetEditor 核实 GUID / URI / type / durable / clean / current revision
  → Registry current 必须等于记录的 weak snapshot
  → 核实当前 payload 语义、依赖、持久源位置和内容
  → 全部成立：绑定现有资源；否则执行原导入、保存和发布路径
```

源 `SourceLease` 读取全部字节，并在当前 Apply 内保持拒绝写入/删除的读 handle，让 hash、decode 和 immutable copy 面对同一个文件 snapshot。
同一命令引用相同路径时共享短 lease；不跨 Apply 使用 mtime 证明内容，不在空闲会话长期占用用户文件 handle。

Texture recipe 包含 content、sRGB、mip、readable、尺寸上限、compression/quality、基类导入选项，以及 filter、U/V/W address、anisotropy、LOD/bias、border RGBA。
持久纹理的当前语义还核实实际 descriptor/sampler 和每个 canonical CPU mip 的完整 SHA-256，覆盖未推动 Registry revision 的 runtime 像素修改。
仅比较 upload generation 会把正常异步首上传误认为业务修改，因此它不代替实际语义证明。

Material 输入以 canonical JSON 表达，忽略根层 revision/sequence/seq/run_id 等传输字段；保留资源 GUID、名称、未知业务字段和数组顺序。
签名再加入实际 shader identity/revision 和依赖版本。命中时也比较当前 typed document、cull/surface 状态和实际纹理绑定，
避免输入因子未变但本地 Material 或依赖已经改变时错误跳过。材质槽和实体绑定仍每轮对账。

Mesh 优先使用原有完整 geometry body equality：采样 hash 只选择 bucket，实际共享仍逐字节比较 bounds、attributes、indices 和 slot mapping。
跨 Begin 重新关联 durable Mesh GUID 前，还验证其当前 CPU geometry/资产事实。相同几何不合并实体的 transform 或材质槽。
World 分别核实 lighting/background 图像与导入设置，仍更新 Environment 组件状态，不靠 `_world_revision` 字符串跳过内容验证。

持久源路径也属于证明的一部分。typed Save 可能把 source 存成 owner-relative basename；验证必须按资产 URI 所属目录解析，
不能把 basename 直接当 Storage 根路径。错误解析应表现为保守 miss，而不能通过跳过源验证换取命中。

### 3.3 共享资源的版本隔离：不能让新输入覆盖旧消费者

输入 key 正确还不足以保证 alias 安全。两个 Material 可以共享同一个已证明的 Texture GUID；原保存路径却固定为首个 Material 的 GUID/role。
当 A 单独修改 recipe 或源内容时，A 的 miss 会覆盖同一 URI/GUID，仍绑定旧 GUID 的 B 便读到 A 的新版本。
如果测试把 A、B 都重新发送，B 的重新导入还可能掩盖污染，因此必须使用 A-only incremental delta 并观察 B 的实际绑定和持久源。

现在纹理文档 URI 由完整输入 key 的 SHA-256 生成短版本名，Material 与 World 都使用同一规则，保存请求禁止 overwrite。
短名称只负责定位，不承担相等证明；若 URI 已占用而当前没有有效复用事实，选择新的随机后缀，绝不根据名称相同重用或覆盖未知版本。
原消费者继续持有旧版本，新输入获得新 GUID。代价是失效/逐出/重启后可能产生额外安全版本，本次没有引入旧版本垃圾回收或跨进程内容缓存。

`alias-control01/scene_0/reuse_validation` 在旧 binary 实际 FAIL 于 `shared_normal_recipe_preserves_unmodified_consumer`；
修复后 `alias-fixed01` 实际 PASS 42 项，包括同路径共享、A-only recipe/content 改动后 B 的实际 Mat→Texture document→owned source 链保持不变。
同一修复后的 helper smoke PASS 57 项，含完整二进制 key 的稳定版本名及 embedded-NUL 后字节有效性。这里证明的是版本隔离正确性，没有单独测得 wall-time 收益。

### 3.4 相同编码内容跨路径共享

最初 key 还包含绝对源路径：不同 bake 身份即使输出相同编码字节，也分别保留解码/mip/GPU 对象。完整 cold 的容量压力使这一重复成本成为实际问题，
但不能通过仅比尺寸/mtime、降低分辨率或合并 Blender bake identity 消除它。源码审计确认 `TextureImporter::DecodeExternal` 按小写扩展名选择 decoder，
解码与 mip/设置由源文件完整字节及 recipe 决定；`AssetSystem::LoadExternalTexture` 按文件名设置的 Name 是展示信息，不参与像素与导入设置。

当前 schema 2 key 改为小写 decoder extension + 完整 recipe + 完整编码源 SHA-256，仍保留 Texture/World role 命名空间。
每个实际输入路径先完整 hash 并持有本命令 read lease；命中仍验证旧版本的 current/durable、实际 CPU mip/sampler 和 owned source。
共享因此只减少重复转换和 retained payload，不省去每个路径的内容读取。immutable 版本 URI 保证 A-only 内容或 recipe 改动不会修改 B 的旧对象。
World 的持久源 suffix 同时改为真实输入扩展名，避免 HDR 源被复制后伪装为 EXR 而在重开时错误解码。

`content-control01` 的旧 binary 已真实 FAIL 于不同路径相同 bytes/recipe 应共享实际 GUID；测试还保留同 size/mtime 的 A-only 改写、B 的完整持久依赖不变，
以及相同 JPEG bytes 的 `.jpg`/`.jpeg` 保守不共享。新 key 的窄编通过，`reuse-cpu-content01` PASS62、`content-fixed01` 实际 PASS51，
覆盖不同 `.png`/`.PNG` 路径的实际共享、单来源同 stamp 内容/recipe 修改隔离和上述解码扩展边界；原负对照 FAIL 保留。
它仍是同项目/同来源/同进程的有界 weak 事实复用，没有建立全局或跨进程持久内容缓存，也不保证全景最终 live set 一定 fit。

## 4. Blender：证明已有 bake/atlas 缓存仍适用

`bake_cache_proof.py` 为既有缓存建立输入/输出 proof。输入涵盖 evaluated geometry、UV/attributes/material slots、node/group 参数与连线、图像内容及模式/分辨率；
Object/spatial 相关图保留对象上下文和 transform 依赖。临时 `to_mesh` 在采样后立即释放，不把 bpy/RNA 或 float 像素数组放到后台线程长期持有。

干净 FILE 图像逐 snapshot 读取完整文件字节与元数据，避免查询 `is_float` 隐式加载像素；干净 packed 图像读取完整 packed bytes；
dirty/generated 图像与未保存 paint 使用当前像素证明；输出 PNG 也重新 hash。
worker 输出必须先经过 ready barrier；文件不存在、损坏或 worker 失败不能留下可复用成功结果。准备后的 packed 图像同时区分源图和编码 role，避免 color/data 使用同一错误转换。

未知 node、未知可写 pointer、循环/过大的图、无法证明的 evaluated 属性和不支持图像来源保守 miss。未知输入最多在同一固定 export snapshot 内避免重复工作，不能跨轮视为已证明相等。
single-1001 TILED 只在干净、普通文件、已知 token/路径等条件满足时证明 bake 输入，不把多 tile UDIM 自动展平成普通直传图像。

payload 与 prepared-image 缓存各有 4096 项上限，atlas 仍最多四条。失效、逐出只清理拥有的缓存/RNA 数据，不删除用户原始图像。
本次没有解决任意 shader 的等价分析或放宽空间材质身份；未知路径继续 native bake，命中率取决于实际场景可证明范围。

## 5. Cold 可靠性：消除双 backing，并按 fence 释放 staging

### 5.1 同一纹理保留两份 CPU 像素

`Texture2D::Construct` 为 mip 分配并清零 `_pixel_data`，随后 `CreateTextureFromArtifact` 又安装 `_imported_pixel_data`。
原 `SetImportedPixelDataInternal` 只释放超出新 mip 数的旧项，相同 mip 数时空白 shadow 长期保留；上传和 `TryGetCpuMipData` 实际优先读取 imported 数据。
这使一个大小为 B 的未压缩 imported payload，在纹理 owner 内接近占用 2B 像素存储，另有小量 bookkeeping；`readable=false` 并未释放它。

现在在完整验证 imported ranges 后，释放构造阶段 shadow，保留一份 imported byte vector 作为 canonical CPU/upload backing。
`GetPixelData`、采样、允许的未压缩像素/整 mip/region 写入和 PNG 编码使用同一 backing，避免释放 shadow 后出现空指针写入或“CPU 修改了另一份数据”。
ReCreate 保留 canonical 数据；压缩逐像素写入仍明确拒绝，PNG 原样编码只支持 RGBA8 UNORM/sRGB，R8/float/BGRA 等布局先拒绝。

canonical 数据不能在 Apply 返回时释放：当前 queued upload 持有 Texture owner，backend 录制时才从其 CPU 数据复制到 UPLOAD resource。
CPU transport snapshot、编辑与 ReCreate 也需要该数据。本次只消除空白副本，不将所有不可读纹理改成无 CPU backing，也不改变像素格式和画质。

### 5.2 已完成上传仍等待全局长周期清理

原 2D/Cube/3D upload 把 UPLOAD resource 放到 Context 的 `_global_tracked_resource`；该表在 8000-frame 周期清理。
持续导入大量新纹理时，即使相关 copy 已完成，这些 staging COM owner 仍可能长期保留提交内存。

三条 upload 路径现在采用已有 region 上传的 `D3DCommandBuffer::RetainResource`。
录制命令拥有准确的 staging native；`ReleaseTrackedResources` 只有在该命令实际 submission fence 完成且没有 device-removal sentinel 时释放。
取消未执行的录制和已经提交的 GPU 工作仍按原协议区分，不添加全局 GPU idle，也不按“经过若干 frame”猜测安全点。

旧 M0 e2 在失败前累计 decode/staging 为 11,145,663,176B；双 CPU backing 和长期 staging 是可解释的显著成本候选。
但累计 decoded bytes 不等于某一时刻全部存活字节，UPLOAD footprint 也不等于该 API 字节数。没有旧故障窗口的 owner/fence 分解，
不能据此把 51.9GB private、device removal 和访问异常归因于唯一机制，更不能宣称旧崩溃已经修复。

### 5.3 Command 大页的完成边界：不能等 idle list 再次被使用

完整 `shed-full03` 已实际 FAIL：隔离 crash 栈是 `UploadBuffer::CreateLargePage → Allocate → D3DCommandBuffer::UploadDataToBuffer →
D3DGPUBuffer::UploadImpl → GPU worker`，Debug transport 明确 `CreateCommittedResource E_OUTOFMEMORY`（#642）并触发 Debug layer break。
Editor 以 2170（异常 0x87A）、Blender 以 1 退出；无 guard signal，源/依赖不变且 owned 清理完成。
独立 `shed-full03-upload-oom-audit01.json` 保存隔离 crash/debug/采样 SHA：Editor sampled private 峰约55.617GB，系统 commit 峰约88.868GB，
该 commit 采样的 headroom 约635MB。它证明该次 D3D12 UPLOAD committed allocation 失败，不能仅凭 crash 栈证明全部内存由 upload pool 占用或它是唯一原因；
实际失败请求大小尚未记录，瞬时大申请、驱动/UPLOAD预算与长期资源 live set 均不能排除。

源码中确认的过度保留与无界历史累积需要区分。每个 command UploadBuffer 的 large pool 最多保留当前和上一 Reset 两个 epoch，
small pool 保留单轮高水位；不是已经证明“每帧永久追加”的 leak。问题在于实际 fence 完成后 `ReleaseTrackedResources` 只清其它 native owners，
没有释放 command 自己的大页；它们要等该 list 再次被取用、两次 Reset 才离开 retire 队列。最多128个复用 list 可各自闲置保留先前大请求，
这些逻辑 bytes 在当前完整运行中尚没有独立总量测量。

本次将释放放到已有的准确 owner 边界：submitted recording 的实际 fence 已完成，或未提交 recording 被显式 Cancel/owner Clear 放弃。
只关闭 list 不代表放弃；open/closed fence-zero、已开始执行但没有成功提交 fence 的 list 都保留全部 recorded owners，后者即使外部 drain 也不伪造完成身份。
`UploadDataToBuffer` 的 CopyBufferRegion 没有额外保留其 source native，因此仍由 command UploadBuffer 覆盖整段录制/提交/fence lifetime。
完成时同时清当前与 retire 大页，无需等待 idle list 再次使用；普通小页保留原热高水位，不额外引入每个 fence 重建小页/Map 的 churn。
generic FrameUpload 的 Reset/slot 合同没有改变。closed 未提交测试原先用“Close后清owner”模拟取消的六处清理改用显式 Cancel，业务断言未放宽。

诊断开关 `AILU_DX12_UPLOAD_DIAGNOSTICS=1` 在分配前记录 source buffer 名、command identity、源/目标大小及本 list 的 small/large/retire 逻辑 bytes，
每个 Page 原生创建前另记录准确 requested bytes 与可用的 DXGI local/nonlocal usage/budget。日志位于 driver 调用之前，避免 #642 在返回前 break 让普通失败分支来不及记录。
这些 budget 是 DXGI 查询结果，不当成全部 OS commit 或唯一 UPLOAD 上限。诊断有额外日志/查询成本，不能混入既有关闭诊断的性能 cohort。

现有 UPLOAD-PAGE 新增第8类 GPU 合同：>2MiB 完整 copy/readback、当前+retire 同时回收、idle 完成无需再Reset、open/closed/inflight/显式取消、
以及真实 after-execute 未stamp故障保持 pinned。原384个 compute sentinel word 保留；四份 large payload 合计12,583,680B 全字节比较，
另输出 seed/字节数/FNV64 指纹供独立 analyzer 核对（指纹仅为证据摘要，正确性仍由全部 readback bytes 精确比较决定）。
整合 Debug 的 Engine/Editor/Plugin 已通过（`build-upload-retirement.log`）。RhiValidation 首轮仅新测试直接调用 private Close 导致 C2248；
改用既有 `FinishValidationRecording`（仅 Close，不伪造 submitted/fence/abandon）后窄编通过（`build-upload-retirement-testfix.log`），生产实现未为此扩大 API。

`upload-page-gpu01/native/page-summary.json` 实际 PASS2696 checks / 8 cases，Debug layer/InfoQueue 完整、0 errors、GBV 关闭；
`upload-page-gpu01-analysis.json` 独立 PASS，保留原384个 sentinel words，并逐seed核对四份完整 payload 的12,583,680B指纹与首尾word。
native 的全字节比较通过；current+retire 回收6,291,712B、独立完成 command 回收3,146,240B，所有 open/closed/inflight/cancel/未stamp边界及small capacity保持均为true。
`upload-state-gpu01/native/result.json` 的 STATE-CORRECTNESS 也通过：25 cases、38个transition subresources、0 errors，Debug/InfoQueue完整，GBV关闭；
细项见该目录 `state-cases.csv`、`buffer-state-details.csv` 与 `ordered-barriers.csv`。这证明完成/取消的释放边界及现有state合同，没有测得全景内存下降百分比。

随后 `upload-prefix01` 的原失败前缀回放实际 FAIL，Editor2170，owned已退出并恢复；后续诊断与最小重复暂存修复见5.4。
full03 原始 FAIL 保留，OOM唯一根因与整体恢复尚未闭环。
没有改画质、池容量或驱动错误策略。

### 5.4 GPUOnly 初始数据只需要一份不可变上传源

`upload-prefix01` 末日志对同一 `mesh_data_buffer` 先创建189,540,096B的 owner persistent upload，随后 native ResourceCreate 又分配同量的
`CmdUploadBuffer_126_Large_0`，BLAS约41MB也有相同重复链；该command在申请前current/retire大页均为0，证明这次并非该list的旧大页没有回收。
当时DXGI local usage约27.83GB、budget约10.999GB，nonlocal约43.99MB、budget约15.91GB；它们是所查询segment统计，不直接等同全部系统commit或所有UPLOAD分配上限。

独立failure evidence记录 #834 MAP_OUTOFMEMORY_RETURN，但隔离crash下半栈先在 `D3DQueue.cpp` 观察到完成fence的device-removal sentinel并throw，
随后BoundaryCmdGuard异常清理、Cancel、Page析构的COM Release中再次触发Debug break。故 #834可能是unwind中的二次诊断，不能追认为唯一初始原因。
本次在该sentinel guard中先调用既有 `ReportDeviceRemoved/GetDeviceRemovedReason` 记录原始reason/DRED再throw；不新建诊断系统、不取消错误检查。
旧full03直接在CreateCommittedResource触发#642 E_OUTOFMEMORY的独立事实仍保留。

重复链来自两个层次：GPUOnly的pre-native SetData一边复制到 `_initial_data` heap shadow，一边已经构造persistent `BufferDataVersion` native page；
UploadImpl随后再从heap shadow复制到command staging。GPU目标不算在这三份上传源中。现在GPUOnly不再建heap shadow，
native初始创建直接使用已存在的immutable version page/offset/size，通过原 `ApplyBufferVersion/RetainResource` 保留准确native至实际fence。
SetData构造完整version及局部strong owner、复制数据、发布owner/version均在与Upload共用的recursive metadata锁下完成，避免worker读到一半发布的版本。
CpuUpload requested-byte shadow和较短前缀更新保持原行为；旧captured version的owner不被新SetData就地改写。

Native recreation不能只“直接copy”后忘记command的去重状态：旧handle已缓存gen1，recreate初始gen2后若Bind gen1被误当已应用，就会读错新native。
新的native-create边界先失效该handle的generation记录，再强制copy并登记当前gen。仅persistent owner证明可安全初始化/recreate；
过期风险更高的frame-slot数据仍由原binding/ticket合同消费，不扩展其寿命。当前version仍保留其有效源，不以优化为由清掉以后版本选择需要的数据。

理论上，对上述189,540,096B资源可省去同量heap shadow与第二UPLOAD staging（合计379,080,192B暂存来源），GPU目标及那份必要persistent源保持。
这是按已观测单buffer字节量推导的机制成本，不是全进程峰值下降实测，也不证明所有失败均因此恢复。
新增 BUFFER-READBACK GPU fixture以3MiB源在同一list内initial v1、recreate initial v2、bind v1/v2/v1，再加同frame B→recreate→captured Ensure(B)，共六份完整payload读回，
改写调用方源数组并在真实QueueGate未完成时释放wrapper/source owners，核无heap shadow、无command大页、旧snapshot与recreate去重正确；输出seed/FNV64/全字节量证据。
整合 Debug 的 Engine/Editor/Plugin 已通过（`build-initial-buffer-version.log`）；该轮Rhi新测试仅因直接调用非exported RequireState而link失败。
root将测试改为既有exported `command->RequireState(native_buffer->Resource(), CopySource)`，保持准确native/state路径，未扩大生产API；
Rhi窄编通过（`build-initial-buffer-version-testfix.log`），原失败日志保留。

`buffer-initial-gpu01/native/result.json` 实际 BUFFER-READBACK PASS91 checks，InfoQueue callback/message证据完整、0 errors、Debug layer启用、GBV关闭。
独立 `buffer-initial-gpu01-analysis.json` PASS：重算六份完整3MiB、合计18,874,368B的固定seed/FNV/首尾/字节范围，
并核对真实owned PID/run-summary、退出、workspace恢复、旧GpuOnly/CpuUpload version与async合同以及所有新边界。
`buffer-initial-summary.json` 数值为heap shadow0、command large staging0；retire0依原native“large与retire同时为0”的复合断言核验，
该冻结fixture没有单独的retire数字JSON字段，分析报告明确说明此来源，没有补造独立counter。
六份全字节GPU读回覆盖persistent初始/版本/recreate与合法当前frame captured binding，原CpuUpload prefix和async测试同样通过。

`upload-prefix02/scene_0/summary.json` 随后实际完成 **MEASURED_PARTIAL**：原失败输入全部应用至sequence2509，1193次decode、
23,174,926,124B与独立精确预期相等，queue count/bytes均0，无coalescing/overflow/Apply失败；completion audit五项通过。
Editor/Node均exit0，所有owned退出，源/依赖不变且配置恢复。该轮实际启用DRED、禁用RenderDoc/PIX；仍没有FullSyncEnd，也没有合成End。

独立 `upload-prefix02-upload-audit01.json` 的analysis_status为PASS，primary FileAppender与debug transport的3349条marker顺序一致，
两路schema与error检查均干净。1342条InitialVersion中1296条persistent-owned、46条empty，无invalid source；所有initial heap shadow为0，
观察不到相同owner label/command的额外large CopyUpload。最大initial源190,427,904B由已持有的persistent页提供，记录的command-large为0。
其它mesh上传仍有18条非initial大copy，不能把缺少initial CopyUpload解释成“没有GPU上传”或所有command staging都为零。
marker在初始化/创建调用前发出，记录的是请求与局部metadata，不是API返回、全局驻留峰值或GPU完成；copy marker本身也没有完整source owner ID/generation，
因此audit将native_acceptance明确保持为NOT_EVALUATED_BY_THIS_LOG_TOOL。实际GPU内容/版本边界由前述独立BUFFER-READBACK gate证明。

这闭环了本次保留前缀的正向应用与消除重复初始暂存的机制证据；旧full03和upload-prefix01 FAIL保留，不追认为完整cold/warm、整景GPU或OOM唯一根因已解决。
没有将不同native/replay的private RAM峰值算成收益百分比，也没有得出最终wall改善数值；current-frame/ticket边界不变，完整native需另行验收。

### 5.5 full04：在 command-list 创建前保留 device-removal 证据

`shed-full04` 后续实际 FAIL，所有 owned 进程已退出，12个文件/source/dependencies恢复，guard没有signal。
这次独立 crash 栈位于 `D3DCommandBuffer` ctor的 `CreateCommandList`，经 `RHICommandBufferPool::Get` 扩容分支进入，
debug报告 `#834 MAP_OUTOFMEMORY_RETURN` / `0x87A`；不是旧 `Page` 析构栈。前一个 `CreateCommandAllocator` 已返回，
该对象的 `UploadBuffer` 尚未构造。CPU日志到sequence2512，安全summary仅2509，无完整End，也没有原始 `ReportDeviceRemoved` 输出。

源码中的pool初始10、最大128，优先复用available且ready的list；无可用项时在cap前扩容，到cap才等最旧可安全等待的submitted fence。
归还与collector仍保留真实fence/显式abandon边界。现有upload日志只观察到5个有过上传的command ID，是下界，不能当作完整pool census，
更不能由这次扩容栈推断无界历史泄漏。DRED确已启用，但Engine的DRED recording分支只设置名称/markers，不直接创建新command list；
driver的内部分配及DRED开销尚未独立归因。

另外确认一个会掩盖原始reason的正确性缺口：`IsReady` 将device-lost的 `UINT64_MAX` 返回false，而旧pool只在cap分支拒绝sentinel。
因此若设备已经失效，cap前可能继续 `CreateCommandList` 并先触发debug BREAK，绕过worker unwind之后的DRED报告。
这不是“full04已证明先device loss再创建”的结论，原日志没有调用前fence/reason，需补证据区分。

本次最小修复在pool锁外首次检查completed fence，增长/满池时再核对，并在实际创建前再次核对；观察到sentinel先解锁，
通过新的轻量GraphicsContext诊断hook转既有DX12 once-only reporter，再停止acquire。普通 `GetFenceValueGPU` 仍只查询，
避免descriptor/queue/pool持锁调用时意外进入长DRED遍历。ctor若API正常返回FAILED，无条件记录operation HRESULT及当时removal reason；
Pool Init/Get在锁外report并rethrow。debug消息BREAK不被抑制，故API返回前的独立栈仍有效。

沿现 `AILU_DX12_UPLOAD_DIAGNOSTICS=1`，只在扩容时记录pool大小、available/ready/pending/checked-out/unstamped、completed/CPU fence、
最旧pending fence和DXGI usage/budget；ctor在allocator/list两个API之前分别记录operation、owner/command ID、原removal HRESULT和预算。
没有新增manager、全局历史、热路径时钟，未改变正常growth/wait/cap/IsReady，也没有提前释放资源。正确性检查增加completed-fence查询，
额外诊断查询与日志仅opt-in，成本尚未实测。

本次整合 `build-debug` 的 Editor/AiluBlenderLiveLink/RhiValidation 已通过，日志为同证据根的
`build-command-pool-diagnostics/build.log`；Engine SHA-256为 `3e48ccbbcc643c0135ba59d78a65766a0ff6adbf6131a3668f67b1290121940e`。
`command-pool-state01/native` 的 numeric analysis实际 PASS25 cases/38 transition subresources/0 errors；
`command-pool-page01-analysis.json` 实际 PASS2696 checks/8 cases，保留384 sentinel words和四份12,583,680B全body读回，0 errors。
这些结果验证已有状态、上传及退役合同仍通过；尚未新触发真实device-loss sentinel，不能由正常GPU用例宣称该异常报告路径已原生覆盖。

`command-prefix01/scene_0` 已在原full04的2511条record/last2512前缀上完成 **MEASURED_PARTIAL** 回放，保持DRED、upload diagnostics和默认debug BREAK。
实际1200decode/23,297,959,032B精确符合独立预期，queue0；另完成120秒正常frame/扩容观察，0 errors、12文件恢复，Editor0/Node0、owned进程正常退出。
独立 `command-prefix01-layered-audit01.json` PASS19：13次growth均发生于启动首秒，23对native ctor前置marker，未触发sentinel。
该结果证明原保留输入范围可应用并正常退出，没有伪End；settle不是GPU完成证明，无End不可称full PASS。
本修复针对丢reason和失效设备继续创建，真实device-loss sentinel仍未新触发验证，OOM根因仍未解决，也不追认整景或性能PASS。

完整source的 `shed-receiver-full01` 于2026-12-14按用户检查点停止：590bake、2360完整record/last2361，无End/source references。
`receiver-full01-user-stop-audit01.json` 为USER_STOPPED/audit PASS：源及422依赖未变、全部owned/PNG worker退出；原runner FAIL/WinError10054保留，不能当新自然故障或验收通过。
后续仍需完整Engine/native及actual内容验证；停止时三份CPU指纹/检查点/validator提案仅保存在F，未应用/构建，旧counts-only不能追认为全内容PASS。
此前 `receiver-operator-small01` 已收到两个End，冷暖source→wire各28项PASS；接收完成不等同Engine应用或GPU完成。

## 6. 效果与验证边界

当前证据位于 `F:/AiluEngine/TestArtifacts/blp4-20261213/`，按证据类型区分：

| 证据 | 已确认结果 | 不代表什么 |
| --- | --- | --- |
| Debug 整合构建 | 通过 | runtime/GPU 正确性 |
| `reuse-cpu01` | 53 项 recipe、canonical JSON、真实源 SHA/同 stamp 改写、短 lease、weak/LRU/预算检查通过 | 实际 AssetSystem 或 GPU 命中 |
| `owner-cpu01` | 70 项实际保存/current/durable/dirty/delete/mount 观察等检查通过 | 任意资源类型的无条件复用 |
| `texture-cpu02` / `texture-decode01` | 119 / 101 项 CPU snapshot、canonical backing/写入/recreate、PNG 独立 decode 等检查通过 | 旧大场景进程内存下降幅度 |
| `texture-gpu01` | DX12 TEXTURE-CPU 682 项、0 errors；debug layer/InfoQueue 完整，GBV 关闭；各 mip/row/slice fence 后字节读回通过 | 整景 visual acceptance 或所有驱动/设备 |
| `upload-page-gpu01` / `upload-page-gpu01-analysis.json` | 2696 checks、8 cases；384 sentinel words与四份12,583,680B完整payload；释放/保持边界通过，0 errors | full03 OOM唯一原因或全景已恢复 |
| `upload-state-gpu01` | STATE-CORRECTNESS 25 cases、38 transition subresources，Debug/InfoQueue完整、0 errors、GBV关闭 | 新前缀/完整场景成功或GPU内存收益 |
| `buffer-initial-gpu01` / `buffer-initial-gpu01-analysis.json` | BUFFER-READBACK 91 checks；六份18,874,368B完整GPU读回和独立固定seed/FNV通过，shadow/staging0，InfoQueue完整0 errors | 全场景OOM恢复、永久frame source lease或整进程内存收益 |
| `blender-native08` | 275 项、68 cases；真实 bake cold 与不变 warm、输入/输出变更及失败恢复等通过 | Engine 已应用、图像等价或全 The Shed 加速 |
| `blender-instance-budget01` | 41 项、2 cases；超大 prototype 保留 instancing、适合对象继续有界 static merge | 全场景内存 fit 或最终完整实例质量 |
| `r2/scene_0/reuse_validation` | 33 项真实 wire + Engine binding/mesh arrays/durable source 生命周期通过 | 原生 Blender dirty handler 或 GPU 像素验收 |

`r2` 的 unchanged Full Sync 观察到 9 个 Texture、2 个 Material 和 World 复用，实际 Decode/Save/Mesh Build 为零；材质 factor 改动只触发一个 Material 保存。
该轮仍 hash 了约 14.7MB 的源字节和约 139.8MB 的 Texture snapshot 字节。它证明省去了昂贵转换/保存，不意味着 warm 没有 CPU 或 IO 成本；
`PersistMesh` 等验证入口 scope 仍可能被调用，也不能把入口次数误当作实际磁盘保存次数。

这些是有界 fixture 的工作量和正确性结果。稳定 wall-time 改善须使用同输入/构建/设置、完整边界和至少两次独立重复报告 median/range。
截至这些证据，尚不能写出全 The Shed cold/warm/incremental、Release throughput 或旧 e2 OOM 修复的最终结论；原失败与缺失字段继续保留。

### 6.1 完整 cold 的容量预检：单份 canonical 仍然可能过大

进一步只读审计保存在 `F:/AiluEngine/TestArtifacts/blp4-20261213/full-scene-capacity-audit.json`。
报告记录源 manifest/audit/源码 SHA、文件数、维度、旧 e2 诊断和 PSAPI 容量快照；没有启动 Blender、Editor、构建或取得 native runner 锁。
依赖内容唯一性复用保留 manifest 的 SHA，没有重新扫描约 2.2GB 文件内容；本次只读取每个文件的 26-byte header，扫描不足一秒。

| 已有输入 | 已确认或静态推导的量 |
| --- | --- |
| 停止的历史 `blp0/in2` prefix | 217,587,079B stream，2453 条不同路径依赖，没有 FullSyncEnd；不是完整场景 |
| manifest 记录的字节内容 | 1269 种 SHA，1184 条重复内容路径；压缩文件合计 2,192,186,728B |
| 当前可读取 PNG header | 2449 张，全部 2048×2048 RGBA；2445 张 8-bit、4 张 16-bit；另有 EXR/JPG 各2张 |
| 当前解码路径下的单张 PNG | `DecodeExternal` 的 raw LDR 路径统一 `DecodeRgba8`，默认完整 mip chain 单份为 22,369,620B |
| 该 prefix 所有 PNG 的单份 canonical 预算 | 54,783,199,380B，约 51.02GiB；未计 EXR/JPG、GPU、在途 decode/upload、Blender/encoder、Scene/Mesh |
| 仅按文件 SHA 合并后的算术对照 | 1265 种 PNG 内容，约 26.35GiB；忽略 role/recipe，不是当前实现或可安全合并的结论 |

51.02GiB 是对已有 prefix 按当前格式和 mip 行为推导的 retained payload 预算，不是本轮完整 native 的进程测量。
它与旧 e2 实际 500 次 texture load 累计 11,145,663,176B decode/staging 的约 22.29MB/张量级一致；旧 e2 只处理到该 prefix 的一部分便失败，
不能把两者的样本范围混为完整导入。

source04 可独立重算出当前磁盘快照 111 个 bake 源材质、1248 个不同 bake identity。1221 个 identity 的源材质有历史输出通道观察，
按每源历史最少/最多通道数投影为 3763–4027 个派生纹理通道；其余 27 个 identity 缺少完整通道证据。
这个区间是有条件预测，不是本次实际输出纹理数，也不能把缺失项填 0，或把 prefix 的 SHA 重复率直接外推为完整场景的安全复用率。

上述容量预检时的 `TextureReuseKey` 包含 absolute source path、完整 recipe 和 SHA，因此相同内容的不同路径仍是不同 cold 身份；后续 schema 2 变更见 3.4。
M3 immutable source locator 也不是“所有纹理自动共享一份解码/GPU对象”的实现。跨 Full Sync 的同一路径命中，不等于跨不同 bake 身份的内容去重。

第一次审计瞬间可用物理内存约 15.63GiB，commit headroom 约 27.16GiB，commit limit 约 55.14GiB。
已知 prefix 的单份 PNG canonical 预算超过当时 headroom；即使假定仅按字节 SHA 完美共享，26.35GiB 也几乎耗尽这份余量，
尚未考虑不同 recipe、GPU residency、Blender 和其它 Engine 数据。这个比较只说明当前分配下的压力，不能证明完整运行必然超出机器能力。

补充系统取证保存在 `F:/AiluEngine/TestArtifacts/blp4-20261213/full-scene-pagefile-audit.json`，修正固定 commit 上限的解释。
`AutomaticManagedPagefile=false` 表示没有启用全盘自动选择；D 盘独立配置为 `InitialSize=0/MaximumSize=0`，registry 为 `d:\pagefile.sys 0 0`，
仍属于该盘 system-managed。当前 pagefile 分配 24576MiB，实际使用约 2GiB，D 盘空闲约 132GiB。
Windows 的系统管理 pagefile 可在 commit 压力增大时自动增长，受 RAM、卷大小和可用空间等条件约束；因此当前 55.14GiB 并非固定硬上限。
参见 [Microsoft pagefile 说明](https://learn.microsoft.com/en-us/troubleshoot/windows-client/performance/introduction-to-the-page-file) 和
[每盘 0/0 配置说明](https://help.sap.com/docs/SLTOOLSET/1c609e02220f4b8e8fc36ddef995e137/10e897079f084753baad95b897be8b31.html)。
按文档常规上限及当前 D 盘大小推导，pagefile 可能增长至约 87.23GiB，commit limit 可能约 118.37GiB；当前空闲磁盘足以覆盖这份增量。
这是配置与策略的条件推导，没有触发或验证实际增长，不代表可用物理 RAM、实时工作集或完整场景峰值已经满足要求。

`native-small01` 是单独的小场景基线：源与副本 SHA 均为 `92550884…d619`，源/依赖未变化；不是 source04 的完整磁盘快照 `fe6294a8…6e1`。
其 1 秒 PSAPI 采样记录 system commit 峰值 35,123,073,024B，同刻 limit 为 59,202,490,368B，压力为 59.327%；
Editor/Blender 各自 sampled private 峰值为 4,032,094,208B / 1,719,009,280B，不要求两峰同时出现。
采样不含 encoder children 与 GPU residency/upload，不能据此按比例补出 full 峰值。完整 SHA、二进制身份及输入报告 SHA 已保存在补充 JSON。

该小场景采样还有实际运行配置限制：保留的 `engine_debug.log:45` 显示加载的是运行目录
`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/EngineConfig.json`；日志 63/82/97 明确记录 RenderDoc v1.43 初始化、API loaded 和被捕获的 RTX 5070 D3D12 device。
旧 summary 却从另一配置来源报告 `_enable_rdc=false`，不能据此称该采样为无 capturer 的基线。
新增 `F:/AiluEngine/TestArtifacts/blp4-20261213/native-small01-config-correction.json` 保留原 summary/log SHA 与准确日志行，不覆盖历史报告。
这里的进程采样包含 SDK/device wrapper 环境；其额外 allocation/retention 没有独立测量，也没有据此确认旧 e2 51.9GB private 或 device-removal 的原因。
相同比较两臂实际环境一致时仍可讨论该条件下的差异，但不能把它扩展为无 capturer 的资源成本；后续基线必须以实际 loaded config 和初始化日志对账。

因此当前准确结论是：完整 cold 的容量和稳定性仍未验证；已知 live-set 成本很大，动态 pagefile 又使“固定 55GiB 必然 OOM”不成立。
上述预检时点尚未启动 full，不能写 full PASS，也不能把静态风险写成已经复现的 full OOM。

随后 `shed-full01` 实际完整场景尝试因桌面内存压力被主动中止，并非自然 OOM 或 device removal。
源 SHA 与 source04 的 `fe6294a8…6e1` 一致，源/依赖未变；只停止已核实的 producer，parent finally 完成 Editor exit0、自有进程退出和配置恢复。
`shed-full01-pagefile-audit.json` 保存原 summary、safe-stop、685 条采样及 sampler 源码的 SHA，同时保留只读 OS/CIM/System event 查询结果。
实测最大 commit 压力为 99.204%，该样本 commit/limit 为 58,731,257,856 / 59,202,490,368B，可用 RAM 最低约 0.744GiB。
Editor/Blender 的 sampled private 峰值分别为 27,206,823,936B / 4,053,766,144B；仍是采样下界，不包括不可用的 encoder/GPU residency 统计。

原始逐秒采样修正了最初“没有增长”的口头判断：commit limit 在 sample654 从 59,202,490,368B 增至 60,284,497,920B，
增加 1,082,007,552B，约 1.008GiB；较高 limit 持续30个样本、约30.22秒，在最终清理样本684回落。
最大 commit bytes 与最大压力不在同一时刻，不能用旧的最终 limit 相除重建峰值。
由于没有同步采集每份 pagefile 的 `AllocatedBaseSize`，这只能证明 PSAPI 的 commit capacity 短暂增加，不能独立归因于 pagefile 文件扩容、
解释增加为何有限，或把后续回落解释为特定 OS 策略。

运行后只读查询仍显示 D 盘 `0/0` 配置、24GiB active allocation 和约132GiB空闲磁盘；本次开机至查询时刻可读取的 System log 中，
没有匹配 `Microsoft-Windows-Resource-Exhaustion-Detector`（含2004）或 `volmgr` 事件，查询本身无错误。
没有匹配事件不证明增长一定正常；主动中止也可能早于自然失败诊断。
`Win32_PageFileSetting` 描述启动配置，改动可能延至下次启动，运行态应另看 `Win32_PageFileUsage`；参见
[Microsoft 类契约](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-pagefilesetting)。
本次开机为 UTC 02:15:11，配置缺少变更历史，仅凭当前0/0与active路径一致，既不能确认待重启，也不能证明当前运行 maximum 已采用某个动态上限。
所以仍没有可证实的“不充分增长原因”，不能宣称 OS bug；约118GiB只是一项策略条件推导，未成为本轮证实可及时获得的容量。
这次完整场景结果应保留为 **FAIL / incomplete / pressure safe stop**，而非 full PASS 或自然 OOM。
后续实际容量重试需要把每盘 pagefile allocation/usage 与同刻 PSAPI limit、可用 RAM、实际 live-set 和 GPU budget 联合采样，
同时保留主动停止边界，不能为获得失败诊断而等到机器失去响应。

后续 `shed-full02` 已增加运行中的 pagefile CIM 取证，`full02-pagefile-samples.jsonl` 直接记录 D 盘 allocation 从
24576MiB 增至 26643MiB，再到 32858MiB；这次已经证明实际文件分配增长，不再只是由 PSAPI limit 推断。
完整2214条 PSAPI 样本的最大 commit limit 为 74,399,219,712B，约69.29GiB，高于最后一次 CIM 取证时的 limit；
最后一次 CIM 值也不能当作完整运行的 pagefile 峰值。两种采样是相邻观察，不是原子 OS 快照。
峰值 commit 为 73,831,911,424B，最大压力99.502%；最大压力、最大 commit 和最大 limit 仍须各用自己的同刻数据，不能互相拼接。
这进一步排除了把机器描述成“固定55GiB commit”的依据，但没有验证名义118GiB可及时获得或整个场景能够完成。

Full02 guard 没有发信号；Editor/Blender 均 exit1，自有进程退出、源/依赖不变及配置恢复通过。
真实执行错误在隔离的 `editor-state/FileAppender_log.txt:2716`：`Editor execution failed: Buffer upload exceeds requested bytes or has null source`。
这是实际 buffer 合同异常，不能改写成 OOM、device removal 或 guard safe stop；`GpuCommandWorker ... canceled by Stop` 是 teardown 阶段输出。
该项仍阻塞完整场景验收，具体 buffer 修复与验证另行处理。

`shed-full02-memory-log-audit.json` 保存了上述日志、原 summary、guard/CIM/PSAPI 和当前日志实现的路径、大小及 SHA。
最终 `engine_debug.log` 与 runner 的 `engine.log` 字节相同，均已经到 sequence2088；与 FileAppender 的691条 Slow Apply tuple按顺序完全相同，
所以早先“debug只到1514”的观察不是最终保留日志的边界，不能据此断言该处发生 transport 截断。
这些只是 Slow Apply 警告的比较，不等于所有 packet 的完整应用审计。
最后的 buffer 异常确实只存在于 FileAppender：`EditorMain::LogEditorStartupError` 直接构造 FileAppender 写入，未经过输出
`OutputDebugStringW` 的 OutputAppender；外层 catch 在 finalizer unwind/teardown 后记录该异常，因此 DBWIN 不会必然收到它。
DBWIN collector 的 daemon thread 没有显式 join/final drain，属于另一项尾部完整性限制，不能用它替代本轮已经有源码依据的 file-only 错误路径。
失败归因必须同时保留实际进程退出码、隔离文件日志和 debug transport，不能只拿 debug 最后一个 ERROR 当作根因。

### 6.2 为什么调缓存预算或强制 trim 不能解决 live set

Scene 的 `StaticMeshComponent::_p_mats` 持有实际 Material；Material 的 `_bind_textures_by_id` 持有准确 Texture snapshot，并为已注册依赖保留 pin。
本轮同步 `_materials` 也有自己的绑定需求。只要这些消费者仍在，weak fact 被逐出并不会释放纹理。

`AssetSystem::TrimResidency` 不把非零 pin 或 dirty 资产列入可驱逐候选；`AssetRegistry::EvictGroup` 还会再次拒绝 pinned group。
force 的含义是跳过普通 grace/压力条件，不是忽略真实消费者。调低 64MiB fact 或 1GiB mesh cache 只影响加速结构，
不能把其预算当作所有 Texture 的内存上限；过小还可能增加重新转换的 miss。

当前没有独立的“保留 live GPU Texture、只驱逐 canonical CPU bytes、需要时按版本恢复”的既有协议。
这些 bytes 还服务于 ReCreate、CPU 读取/编辑、上传和 M4 当前语义证明。直接清空或强制逐出 pinned 纹理会改变有效引用和验证合同，不能作为预算调节。
这样的 CPU 驱逐能力需要另行证明 ownership、重建、dirty 和 native lifetime。严格按内容与完整 recipe 共享资源则已在3.4与下方6.4分别验证其机制和实际前缀，
它改变重复对象数量，不能与调整 weak 缓存预算混为一谈。

后续原生容量 gate 应同时观察 system commit headroom/available RAM、Editor 与 Blender/encoder 的 private/working set、实际 canonical CPU payload 与 pin、
可用时的 DXGI usage/budget 及在途 upload/fence retirement。累计 decoded bytes、逻辑 GPU payload 和物理 residency 是不同量，不能相加冒充实测峰值。
监控阈值需为下一件 asset 的 decode/artifact/upload 暂存留余量；监控可以保护机器，不能让原本放不下的最终 live set 变得可行。

### 6.3 有界原生质量与相同 binary 对照

`native-small03` 实际安装 Addon 并调用 registered operator，完成 cold/warm、10步单对象 transform/vertex/factor/image pixels 变化与恢复。
独立 bpy→wire→actual Engine 冷暖各 PASS56；source/Engine 恢复、配置恢复和 owned 退出均成功。`reopen-small01` 全新进程通过实体、层级、实际绑定与捕获；
`m4-small-visible01.json` 沿用原相机 plan/原阈值 PASS26，两个近景 GBuffer 内部差为零，Final 的木板最大差为基线自身已有的1个8-bit量化级。
这证明了该有界场景的当前质量与持久化；不证明整个 The Shed 的所有像素或 transient batch 离线保存。

`m4-resource-ab02.json` 在同 binary、同 raw 输入、相同实际配置且明确关闭 RenderDoc/PIX 的交错两次对照中，输入/工作审计 PASS39：

| 指标 | reuse disabled | reuse enabled | 证据 |
| --- | --- | --- | --- |
| warm Apply 中位 | 1,038.072ms | 96.4425ms | -90.709%，范围1,034.110–1,042.034与95.526–97.359ms分离 |
| warm Begin→End applied 中位 | 1,109.753ms | 135.7635ms | -87.766%，范围分离；不是GPU完成时间 |
| warm Texture decode / Mesh build / candidate save / DB write | 9 / 2 / 13 / 11 | 0 / 0 / 0 / 0 | 没有通过省去内容验证取得零工作量 |
| cold Apply 中位 | 1,067.275ms | 1,107.7475ms | +40.4725ms / +3.792%，本条件下准入开销，不能称cold改善 |

enabled warm仍完整hash源14,902,192B及Texture CPU snapshot162,179,756B。首个样本的snapshot hash约62.8ms、完整源hash约10.7ms；
reuse lookup为inclusive scope，不能再与这些子scope相加。完整当前状态验证是显式成本，不是命中之后完全没有IO/CPU。
此表对应跨path schema2加入前的冻结binary；schema2最终对照必须另列，不能拼成同binary结果。

schema2 的独立四轮对照为 `content-disabled01 → content-enabled01 → content-enabled02 → content-disabled02`（ABBA），
`m4-resource-content-ab01.json` 输入/工作审计 PASS39。两臂使用相同冻结 binary、raw、实际配置与 capturer 禁用条件，每个独立项目含 cold/warm 两轮：

| schema2 指标 | reuse disabled 中位（范围） | reuse enabled 中位（范围） | 实测变化 |
| --- | --- | --- | --- |
| warm Apply | 1,043.3145ms（1,037.755–1,048.874） | 94.4995ms（94.176–94.823） | -90.942% |
| warm Begin→End applied | 1,114.3525ms（1,107.534–1,121.171） | 133.107ms（132.539–133.675） | -88.055%；不是GPU完成 |
| cold Apply | 1,021.409ms（1,015.392–1,027.426） | 1,111.226ms（1,110.096–1,112.356） | +89.817ms / +8.793% |

schema2 enabled warm Decode/Build/Create/Save/DB write 都为零，仍完整 hash 源 14,902,192B 和 CPU snapshot 162,179,756B。
warm 与 cold 的观测范围各自分离；cold 是明确的准入开销回退，不能以 warm 收益抵消后称所有成本改善。
这是每臂两次重复的有界 raw replay 结果，OS cache 未受控，不是统计显著性或全 The Shed 原生端到端指标；
disabled 仍是当前诊断开关，而非历史 M3 的完整反事实。完整报告含每轮 binary/config/source 身份与 timing 原值。

旧M3捕获为1408×768，新隔离profile为1536×768；跨历史直接图像比较返回配置FAIL/像素INCONCLUSIVE，未缩放图像。
另以干净M3 exact-raw replay做`m4-replay-payload-parity02.json`，完整Texture recipe/source bytes、Material binding及22种Texture artifact section签名保持一致。
Texture版本URI/GUID/展示名按完整语义归一，依赖表按无序集合规范化；没有忽略实际导入字段。

### 6.4 完整输入前缀的精确内容复用对账

`shed-full01` 是实际原生 cold，但在压力保护下停止，没有End。其最后505个durable Texture输入按完整bytes/recipe/extension统计，有187份重复逻辑像素量，
对应4,099,232,860B；该数最初只是可归并量。随后对已经落盘的精确前缀运行 schema2，得到`content-prefix01` **MEASURED_PARTIAL**：
所有前缀包都真实应用、queue归零、sequence1394、仍无End，Editor正常退出并恢复配置。

不能直接用旧505对新313算收益：进程停止时旧Engine实际已应用到1396，但Python录制文件只落盘到1394。
独立`content-prefix-matched02.json` PASS7081，逐record证明只改manifest指定路径、逐路径完整SHA和双方durable settings/source对齐，
确认缺失两条Material恰好多5张唯一2k纹理、111,848,100B。因此真正同输入是：

| 范围 | matched旧基线 | schema2实际原生前缀 |
| --- | --- | --- |
| 输入Texture引用 | 500 | 500 |
| 创建/解码的唯一Texture | 500 | 313 |
| canonical decoded/staging bytes | 10,004,812,488B | 5,905,579,628B |
| 同内容命中 | 0 | 187 |
| 复制的编码源bytes | 匹配输入逐条对账 | 430,632,887B，精确等独立canonical集合 |

减少的4,099,232,860B是匹配后的实际解码/暂存工作量，也是避免保留重复canonical payload的机制证据，约40.97%。
matched旧值由旧实际505条中扣除逐项验证的5条未录制输入得出；不是另跑一次500条旧binary的时序或内存benchmark。
新Editor sampled private峰18,311,696,384B；旧native同时有Blender且多两条Material，不能据此声称受控的process RAM下降百分比，GPU物理residency仍不可用。
前缀测量不能替代完整The Shed的cold/warm/incremental或最终图像验收。

录制器现每个完成socket-send callback后flush Python文件缓冲，减少主动终止时丢失已回调记录的窗口；不声称fsync、OS crash durability或已在途的callback必落盘。
所有原失败和未完成证据保持原样。

## 7. 工程权衡与可迁移经验

### 7.1 Full cold 暴露的材质表容量合同

`shed-full02` 原生运行实际失败于 `Buffer upload exceeds requested bytes or has null source`，Editor/Blender 均以 1 退出，输入与配置已恢复。
这一原失败证据保留；当时异常尚无 buffer 名称，不能仅凭旧日志断定唯一 caller。静态检查另外确认一个必然触发同一异常的容量缺陷：
`PrepareMaterial` 的 CPU LUT 保留稳定索引、从默认项 0 开始持续追加，上传整个表；`FrameResource::GetMaterialBuffer` 却始终只分配 512 项。
第 513 项会超过请求字节数，与 GPU 物理分配的 padding 或可用内存无关。

修复沿用已有 area-light buffer 的 owner 协议：提取阶段显式传入完整 CPU 表的 required count，各 fenced frame slot 从 512 项起几何增长，
创建新 Ref/native owner 后再发布绑定，不修改已录制的旧 native，不改稳定 material IDs，也不放宽 `SetData` bounds。
超过 `UINT32_MAX / sizeof(MaterialData)` 的请求在转换/分配前拒绝；异常新增 name、请求与源字节数、null/stride/memory/usage 信息，以定位仍可能存在的其它 caller。

`RhiValidation --case BUFFER-POOL` 新增实际 512→513→1025 项上传、完整 GPU 字节读回、旧 Ref 版本保留和旧容量拒绝越界验证。
整合 Debug 构建（Editor/Plugin/RhiValidation，`build-material-table-growth.log`）通过；`material-buffer-gpu02/native` 实际 PASS53、0 errors，
Debug layer 与 InfoQueue 证据完整，GBV 关闭。随后 `material-prefix01/scene_0/summary.json` 对 full02 完整保留 raw 的正向回放达到 sequence 2089，
513 条 Material、893 次 decode、17,051,242,684B 解码量与独立源/recipe 预期一致；completion audit 的五项检查全部通过，
包括前缀所有类型的 count/payload bytes/末 sequence 实际应用、独立 CPU RPC 和 owned cleanup。Editor/observer 均正常退出，源依赖及配置恢复。

该结果为 **MEASURED_PARTIAL**，没有 FullSyncEnd，也没有合成 End：它闭环了已确认容量缺陷的 GPU 边界与原失败输入范围正向回归，
不倒推 full02 无名异常只有这一个 caller，更不代表完整 The Shed cold/warm/增量或图像验收通过。
完整重跑 `shed-full03` 随后实际在 UPLOAD committed allocation 失败，详见5.3；不能由本前缀/GPU53追认完整场景 PASS。
几何增长把多次追加的重新分配次数控制在对数级，额外容量小于下一次翻倍；它不会解决 CPU LUT 长期历史增长这一独立问题。

- 复用不等于放宽信任。完整 hash、当前语义描述和 owner 验证都是成本；它们用线性扫描换掉更昂贵的 decode/mip/build/save，收益必须包含验证开销。
- weak 缓存只回答“曾经验证过什么”。Residency miss 是合法 miss，不能为追求 warm 计数永久 pin 资源，也不能假定 weak lock 成功就是 current。
- 不可证明时回退比扩大白名单安全。未知图或缓存逐出会降低命中率，但不降低默认质量；尤其不能用旧输出相同反推 Object Random 等输入一定等价。
- 优化长期内存首先画出 owner 和最后消费者。空白 shadow 没有有效内容消费者，可以删除；canonical backing 和提交前后的 staging 各有真实消费者，必须分别沿 CPU recording 与 GPU fence 边界处理。
- 生命周期问题优先复用已存在的准确协议。本次采用 region 上传已经使用的 command retain，而不是另建全局 retire manager 或缩短一个没有 fence 语义的定时器。

### 7.2 weak 存活与实际 Scene consumer demand 的边界

`entity-lifecycle02/scene_0/reuse_validation/m4_native_reuse.json` 保留一次真实 FAIL：新增、warm、显式删除、End 前不 prune、
End 后 prune 均通过；再次新增时几何、材质和姿态相同，但共享 Mesh 身份改变。合法 prune 已出现 `asset.trim_evicted_groups=12`，
随后四次 Mesh lookup 报 `mesh_reuse_invalid_current` 并重复 Create/Build/Save。这里没有证据表明 wire 内容改变。

源码确认两个独立机制。第一，`StaticMeshComponent` 的 `Ref<Mesh>` 保留精确 snapshot，却不形成 Registry owner-group demand；
Live Link 直接赋组件绕过了普通 Scene 加载的 prepared ownership。无真实 pin 的 current 可以在正常 grace 后逐出，即使组件的 Ref 仍存活。
第二，exact cache 按顺序返回首个存活候选；失效候选没有剔除，新建的有效同内容候选追加在其后，后续消息仍反复命中旧 snapshot 再 miss。
这解释了同一步 ordinary 与 prototype 产生不同新 Mesh，而不能以 weak lock 成功推断 current 仍存在。

修复将 Scene 现有 `RetainAssets` 扩展为显式 entity/channel 的替换，不新增 residency manager。Live Link 的实际 Mesh/Material
通过独立 channel 持有 `kConsumer` binding；材质重绑替换自己的 bundle，销毁组件/entity 时释放。其它 component/GUID-only bundle 不受替换影响。
World 沿既有每 source LinkRoot 的 enabled EnvironmentComponent 形成独立需求，disabled 时释放，不改变多 Environment 的选择语义。
durable prototype 在等待实际实例期间临时持 AssetRef，首个 InstanceBatch 接手后释放，End/失败/断线也释放未消费项；cache facts 继续仅为 weak。
缓存则删除失败的准确候选并继续查找，保留 full wire equality、其它 bucket 碰撞项、预算和所有 current/durable 验证。

该方案避免的是仍有真实消费者时的错误逐出，以及失效候选造成的重复构建；没有消费者的资产仍可正常 trim，不能把缓存变成永久 pin 以满足 warm 指标。
代价是每个实际 consumer 的 channel/binding 元数据、公开 pin 获取与替换，以及既有 Scene ownership vector 的查找；没有改变其数据结构或预算策略。
`BlenderMeshCacheSmoke` 增加 alive-but-invalid 首候选与后续有效候选、碰撞隔离、字节记账和无强 pin 检查；Scene channel 与原生 grace/删除释放由独立测试验证。
整合 `build-debug` 已通过，日志为 `F:/AiluEngine/TestArtifacts/blp4-20261213/build-live-consumer-residency.log`。
`SceneAssetSeparationSmoke` 实际 PASS180，并报告 `scene_binding_channels_verified`：真实 registered owner 的 consumer pin 验证默认/独立 channel
互不覆盖、同 channel 替换与清理、共享 bundle 最后消费者释放、Scene-global 旧行为及正常 trim。`BlenderMeshCacheSmoke` 亦实际通过
invalid-alive 首候选移除、后续有效候选、完整碰撞隔离、slots、weak lifetime 和容量检查。这里证明的是生产 Scene consumer demand，未用 test-only pin 保住资源。
CPU stdout 为 `F:/AiluEngine/TestArtifacts/blp4-20261213/scene-consumer-cpu01.log`，结果为 `scene-consumer-cpu01/result.json`；
cache stdout 为同根目录的 `mesh-cache-live-invalid01.log`。
opt-in native fixture 已加入真实 11 秒 grace、删除后归零/trim、合法逐出后仅一个 canonical Mesh 重新导入及 disconnect/reconnect 检查，
随后 `entity-lifecycle03` 的 driver 206 项均通过，但 Editor 退出发生 access violation，整体仍为 FAIL，详见7.3。
原 `entity-lifecycle02` FAIL 保留，Debug/CPU 或 driver 通过不替代 owned 正常退出，也无整景收益或验收通过声明。

### 7.3 跨 DLL 的 prepared owner 也需要 Engine ownership

`entity-lifecycle03/scene_0/editor-state/crash.log` 显示 `0xC0000005`：Plugin 已停止并卸载，随后 `Scene::Shutdown` 清理
`PreparedAssetOwner`，在 `shared_ptr<const ResolvedAssetSet>` 最后一次 `_Decref` 崩溃。该新增 owner 原由 Plugin 内的
`std::make_shared<ResolvedAssetSet>` 构造，其 control block 的虚析构代码可以位于卸载的 Plugin DLL。容器中真实资产 pin 由 Engine 创建，
并不代表外层 shared ownership 容器的 control block 也自动归 Engine。这是模块销毁边界遗漏，与206项资源/实体/释放断言通过并不矛盾。

修复在 Engine `EntitySerializer.cpp` 提供导出的 `CreateResolvedAssetSet()`，Plugin 通过该工厂取得 bundle，再准备值类型 bindings。
控制块构造与最终析构均留在 Engine；Scene 仍保留传入的同一个 owner，不克隆 bundle，不在卸载前释放仍被实体消费的需求，也不改变 Plugin 卸载顺序。
CPU channel 测试改为调用实际工厂，并检查两个 entity 共用同一个 control block、删除一个仍存活、最后 consumer 删除后 weak owner 过期。
CPU 能验证共享及最后消费者合同，不能代替实际 DLL 卸载后的析构；因此还必须重复原 native 206 项并要求 Editor 正常 exit0。

本工厂修复已完成实际闭环：`F:/AiluEngine/TestArtifacts/blp4-20261213/build-scene-binding-engine-factory.log` 整合 Debug 构建通过；
同根 `scene-consumer-cpu02.log` 与 `scene-consumer-cpu02/result.json` 记录 CPU PASS189，包含实际工厂、channel 和共享最后消费者合同。
`entity-lifecycle04/scene_0/reuse_validation/m4_native_reuse.json` 的 driver206项全部通过，且该 stage 与根 `summary.json` 均为 PASS：
Editor/observer 均 exit0、所有 owned 进程退出、12个输入文件及原 recording SHA 恢复，`native_errors=0`、最终 `timing_file_verified=true`。
这次验证包含 Plugin 正常卸载后 Scene 的 prepared owner 销毁，补齐了仅 driver 通过无法证明的退出边界。原 entity03 整体 FAIL 保留；
工厂只修正所有权，不宣称额外性能改善。

相同原 source、2048、installed01/operator 两次 Full Sync、10步增量、独立 source reference、capture/save/noSDK 的 `shed-full04`
明确开启 DRED 与 upload diagnostics后实际 **FAIL** 于新的command-list创建边界，详见5.5；上述有界 native PASS 不代表整景通过。

## 8. 源码索引

- `Plugins/BlenderLiveLink/Inc/LiveLinkReuseCache.h`：完整 Texture recipe、canonical JSON、SHA/SourceLease、bounded weak facts。
- `Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`：scope、`CurrentReuseSemantic`、`FindReusable`、`RememberReusable`、资源对账及回退。
- `Engine/Src/Scene/Scene.cpp::RetainAssets`、`Engine/Inc/Scene/Scene.h::PreparedAssetOwner`：实际消费者的独立 channel 与销毁后释放；
  `Plugins/BlenderLiveLink/Inc/LiveLinkMeshCache.h::Invalidate`：逐出失效的准确 weak 候选。
- `Engine/Src/Assets/AssetEditor.cpp`：`CanReuseSavedAsset`，由资产 owner 验证 durable/current 并只读描述 Material/Texture。
- `Tools/Blender/ailu_live_link/bake_cache_proof.py`、`material_bake.py`、`material_sync.py`：既有缓存的输入/输出证明与 ready/invalidation 边界。
- `Engine/Src/Render/Texture.cpp`：canonical imported backing 与 CPU 访问/写入；`Engine/Src/RHI/DX12/D3DTexture.cpp`：三类 staging 的 command retain。
- `Engine/Src/RHI/DX12/D3DCommandBuffer.cpp`、`Engine/Src/Render/CommandBuffer.cpp`：实际完成 fence 下的 tracked-resource collection。
- `Engine/Inc/Render/GraphicsContext.h::ReportDeviceRemoval`、`Engine/Src/RHI/DX12/D3DContext.cpp`：锁外转既有一次性reason/DRED报告；
  `RHICommandBufferPool::Get`：acquire sentinel guard与opt-in扩容census；`D3DCommandBuffer` ctor：native API前置marker及失败HRESULT。
- `Engine/Inc/Render/FrameResource.h`、`Engine/Src/Render/FrameResource.cpp`：`GetMaterialBuffer(required_count)` 的 slot owner 与有界字节范围增长；
  `Engine/Src/Render/SceneRenderPreparation.cpp::PrepareMaterial`：上传完整稳定索引表；`Engine/Src/Render/Buffer.cpp::SetDataInternal`：精确 bounds/异常诊断。
- `Test/RhiBufferPoolValidation.h`：现有 `BUFFER-POOL` case 内的材质表 512/513/1025 GPU 字节与旧版本保留验证。
- `Test/BlenderLiveLinkReuseSmoke.cpp`、`AssetPersistedIndexSmoke.cpp`、`LightTransportTextureSnapshotSmoke.cpp`、`TextureExternalDecodeSmoke.cpp`、
  `RhiTextureCpuValidation.h`、`BlenderLinkValidation/m4_native_reuse.py/.mjs`：各层独立断言与实际 native 生命周期测试。

## 9. 2026-12-14：复用正确性的内容 oracle 与采样边界

旧全场景 validator 对 actual Engine 主要比较 vertex/triangle counts、绑定与姿态；positions SHA 只覆盖 source→wire。
相同数量可以对应错误的 UV、法线或 winding，因此原有结果不足以证明缓存命中后实际 Mesh 的完整内容正确。历史报告保留，不补写新摘要。

现在 Editor 通过显式 `include_mesh_fingerprints` 读取当前 CPU Mesh，分别计算 positions/normals/tangents/UV0 原始 LE 字节 SHA256。
每个 submesh 的 indices 按完整有序三元组做字典序排序后哈希；只忽略整三角形顺序，保留内部 winding、重复次数与 submesh 边界。
这是为兼容当前 BVH 会重排 triangle 顺序而选择的等价关系；XOR 或三元组内部排序都会丢失必须验证的信息。

对实例逐实体哈希会重复扫描共享 Mesh。Capture 先保留所有 entity→实际 MeshObjectID 映射，再在单个 checkpoint 内为每个 Mesh 选一个代表。
处理成本从所有 entity 所引用几何的重复总量，降为当前不同 Mesh 的流字节扫描与每 submesh 的 `O(T log T)` 三元组排序，
外加 `O(E)` 的实体关联。这是静态复杂度分析，未做 wall-time 前后对比。代表查询前后检查 owned PID/session/project、MeshObjectID 与数量；
去重表每次 checkpoint 新建，不能用跨进程或跨 checkpoint 的 ObjectID 作为持久内容身份。

runner 在每个 owned appliedEnd 后、下一 Begin 前抓取 checkpoint；Blender 增量 driver 在这些只读观察完成、observer 启动后才收到显式 release。
这避免大场景哈希消耗增量 driver 的60/300秒等待预算。replay 原 wall 包含 oracle 暂停；native 下一 sync 的 trigger 窗口从前一 checkpoint 结束后起算，
总 runner wall 仍包含全部 oracle 开销。哈希也会扰动 CPU cache 和调度，不能通过减去采样耗时声称无观测情况下的性能。

fresh reopen 以最终 capture 的强摘要作为与保存场景对应的基线，按 persistent entity GUID 对齐，再比较四流与拓扑内容；ObjectID 只用于各自进程内关联。
durable-only 豁免仍必须先取得完整 source/wire/actual PASS，且只允许独立证明的 type32 资源；实体、层级、姿态、可见性与 durable 文件 SHA 不豁免。
缺摘要拒绝验收，内容不同失败，不能退回 counts-only PASS。CPU oracle 不是 GPU readback 或完整场景视觉证明；原 vertex-array/submesh 限制不放宽。

本次证据位于 `F:/AiluEngine/TestArtifacts/blp4-20261213/resume-20261214/`：

- `fingerprint-semantic01.json`：CPU22项通过，包括同 counts 改四流字节、反 winding、改重复分布失败，整 triangle 重排通过。
- `../reopen-fingerprint-cpu02/summary.json`：CPU22项通过，包括跨进程不同 ObjectID 内容相同通过、缺摘要/错误绑定拒绝、UV/拓扑损坏失败。
- `build/build-retry03.log` 与 `candidate.json`：Debug 的 Editor、AiluBlenderLiveLink、Player、RhiValidation 编译链接通过，Player 与 Editor 部署的 Engine DLL SHA 相同。
- `native-small01`：真实 installed-addon/operator 冷暖两个 appliedEnd 的 source→wire→actual 各141项通过，10步增量及恢复通过，owned进程正常退出与共享配置恢复通过。
- `reopen-small01`：fresh Editor `PASS_DURABLE_ONLY`，两 Mesh 的跨进程四流/拓扑与 durable 文档/source 字节检查通过；该 fixture transient 排除数为0。
- `visible-reopen-small01.json`：原严格代表近景26项通过。没有扩大为完整 The Shed 几何/GPU/视觉验收，也没有新的完整场景稳定收益声明。
- `large-shared-checkpoints01/result.json`：4104顶点/2052三角，两实体在冷暖各checkpoint共享1实际Mesh/1摘要，独立31项内容审计通过；
  两次真实 `include_mesh_data` 仍因原4096上限拒绝。nonmesh父节点完整保留，owned退出/12恢复通过。两个先前harness失败保留，未改binary/判据。

可迁移经验：缓存优化的 oracle 必须验证消费端实际内容，并明确允许的等价变换；身份只在其生命周期内用于减少观察成本，不能代替内容证据。
采样与生产者之间需要明确 gate，避免观察本身制造后续 timeout 或污染性能解释。

源码入口：`Editor/Src/Automation/AutomationSceneService.cpp::MeshContentFingerprints`、`Test/BlenderLinkPerformanceCapture.mjs`、
`Test/BlenderLinkPerformance.py::capture_engine_checkpoint`、`Test/BlenderLinkPerformanceExport.py`、
`Test/BlenderLinkValidation/{m4_validate_shed,m4_reopen_durable,m3_reopen_project}.py`。

本文是性能工程案例；当前架构事实仍以源码和 `Doc/architecture/` 为准。
