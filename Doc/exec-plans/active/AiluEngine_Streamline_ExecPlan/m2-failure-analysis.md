# M2 failure analysis · 2026-11-07

本文件是当前 M2 的诊断证据，不是新 milestone，也不替代 `progress.md` 的阶段状态。
产物根：`F:/AiluEngine/TestArtifacts/streamline_m2_cause_20261107/`；原证据保留在 `streamline_m2_20261107/`。

## 修复前 GPU HUNG 的调用链

1. `CommonPasses.cpp::DeferredLightingPass::OnRecordRenderGraph` 在 DDGI 不可用时将 `_DDGI_ProbeData` 设为 nullptr；Surfel query 关闭时不绑定其六个 buffers。
2. `Material.cpp::CaptureDrawState` 写 binding snapshot 时跳过 `res == nullptr`，没有将“空资源”转成原生 null descriptor 的语义。
3. `D3DGraphicsPipelineState.cpp::BindImpl` 仅回放 resolved bindings；没有为仍在原 shader 反射布局中的空 buffer 槽位提供有效空绑定。
   修复前代码还允许继承先前 Draw 的 slot；切换 root signature/list 后，遗漏的参数可能未初始化。
4. 原 shader 的 lighting Draw 包含以下七个未设置的 buffer root tables。

| Slot | Resource | Type |
|---|---|---|
| 5 | `_DDGI_ProbeData` | SRV buffer |
| 8 | `_SurfelLighting` | SRV buffer |
| 13 | `_SurfelQueryDebugCounters` | UAV buffer |
| 25 | `_SurfelPool` | SRV buffer |
| 26 | `_SurfelState` | SRV buffer |
| 27 | `_SurfelQueryGridCells` | SRV buffer |
| 28 | `_SurfelQueryGridIndices` | SRV buffer |

这些槽位由实际 PSO 反射和诊断日志确认，并非按 shader 名字推测。微软文档区分了未初始化 descriptor 与显式 null descriptor：
前者的访问可能造成 device reset；后者必须有兼容的 view 类型，提供定义的空资源行为。
参考：[resource binding / NULL descriptors](https://microsoft.github.io/DirectX-Specs/d3d/ResourceBinding.html#null-descriptors)、
[CreateShaderResourceView](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-createshaderresourceview)。

## 不改 shader 的因果对照

保留原始 lighting shader、AlphaTest fixture、Scene Camera、三档、TAA/Bloom/运动流程、render thread、graphics jobs 和正常 batching。
临时探针只针对上述尚未 resolved 的 GI roots 创建兼容 buffer null SRV/UAV，使用现有 GPU descriptor recording/fence 保活。
未修改 SDK、shader、root signature 布局或 RenderGraph 调度；探针不是最终生产实现。

| Case | Engine SHA | 变化 | 结果 |
|---|---|---|---|
| `alpha_null_gi_01` | `E884590E...A4B062617` | 显式绑定七个 null tables | 正常退出；1,707 frames，Debug errors 0/warnings 290；1,232 次 Evaluate；三档/HDR/Bloom/运动数值通过 |
| `alpha_null_gi_gbv_01` | 同上 | 同上 + GBV | 正常退出；1,245 frames，GBV errors 0/warnings 290；915 次 Evaluate；三档/HDR/Bloom/运动数值通过 |
| `alpha_allocation_only_01` | `867F2BDD...9955BBE5` | 同样创建/复制/保活 null descriptors、设置同一个 heap，但不绑定 root tables | HUNG；578 frames，GBV errors 1/warnings 290；reason `0x887A0006`；DRED lighting Draw `141/159`，pass 从 137 开始 |
| `alpha_bound_same_binary_gbv_01` | 同上一 binary | 恢复 root table 绑定，其余流程不变 | 正常退出；1,185 frames，GBV errors 0/warnings 290；三档/HDR/Bloom/运动数值通过 |

allocation-only 对照完成了 Quality 捕获与运动，但在后续模式切换时仍 HUNG；额外分配改变了触发时刻，不能当作修复。
同一 binary 的正负对照已经闭环，缺失有效空绑定是本 fixture 的主要触发链；描述符分配/复制/保活本身不能代替绑定。
尚不将七个槽位中的单个最小触发槽位或具体驱动预取行为当作已证实事实。
原先的逐 Pass 独立 list、全量重绑、改写 shader 入口探针仍按原边界保留；尤其 shader 入口早退改变控制流，不能单凭无 sentinel 推断原 shader 的 GPU 行为。
Debug shader 编译使用 `-Od`；是否被 DXC/驱动裁剪必须看实际产物，不能预设为已发生。

完整 Engine SHA：第一 pair 为 `E884590EAFD21E9500BB52CEB47622AD3C0919B47DB9CD8EF3DF164A4B062617`，
配对正负控制为 `867F2BDDA931BEB1DAD12888CEAFFB3B7E140D728B82BB5E04997B4E9955BBE5`；
Editor 均为 `BDA05B3624E1A2312822491838204CB737152C415E9715E8646F720F92E54B99`。
四轮 lighting shader SHA 均与仓库原文件一致：`DB1C137B28C22B807CD0B8BD6A969F64BDD413AC4341A743AAD6B7275EA5875A`。
`cause-analysis.json` 自动核对 paired binaries、shader hash、七个 roots、native report、数值检查及工作区恢复。

## PIX 图像不等价

原 `native_pix_01/dlss.wpix` SHA 为 `13ECD74EFC3C872CD37F8A2DEFC9602B43BA749D24D579E39D055CFAECAE1804`。

- 原 FinalBlit replay 对 live before/after 的 RGB8 RMS 约 2.7、P99=7，仍为 FAIL。
- 本次从同一 capture 的 seed Draw 97 导出 DDS，与原 SDK 后 restore Draw 140 的 DDS 比较。
  两者都是 768×384、legacy DDS FOURCC 113（RGBA16F），整个文件 SHA 完全相同：
  `AB5D3F23A9D8DADE275F7A81225FDE191000A6994DB27239B88BE7D539FFB1E6`。
  RGBA exact fraction=1，RGB RMS/P99/max=0。
- 结合 NGX marker 仅有辅助 clear/barrier、C++ export 无可见 kernel Dispatch，已确认该捕获/回放路径的可观测输出保留空间 seed，未复现 live DLSS 输出。
  这不是放宽阈值可以解决的误差。缺失发生在捕获端还是回放端仍未区分；不把 exit 0 或 host state 通过当成 NGX kernel replay 通过。

### 2026-11-08 · 捕获帧内的实际 GPU 输出对照

新产物根 `F:/AiluEngine/TestArtifacts/streamline_m2_pix_20261108/`；仍仅排查 M2，不进入 M3，也不改变引擎渲染实现。
复用最终 Engine `DE72D3E286865D07A319D2EF859573DC4D48DDB1009133B84469BD3B90908ACF` / Editor
`1E79530DC9EADD99C2CCCD14C03A774ED8B21E5E5A54D5EF0E2795F73EEA8FCE`，RTX 5070 / 617.42、固定 opaque fixture/Scene Camera/Q/default jobs/batching。

新增 `StreamlineM2PixReadback.mjs` 在 PIX 捕获期间持续读回 `SuperResolutionEvaluate` 的真实 GPU 输出；
用 Begin/End PIX 日志之间唯一成功 Evaluate 的 `frame`，严格匹配 DDS manifest 的 `engine_frame`，不使用相邻帧代替。
`AnalyzeStreamlineM2PixReadback.py` 核对捕获 SHA、同帧、readback 连续性、原生 DDS header/format/extent、正常退出和工作区恢复。

| Case | 捕获 / 回放 | 结果与边界 |
|---|---|---|
| `live-readback-2603-01` | 2603.25 | 启动就绪前写 Camera 超时，driver 失败/最终强制关闭；无有效捕获证据。驱动已补写入前 12 帧预热 |
| `live-readback-2603-02` | 2603.25 | 捕获/读回/正常退出完成，但 32 帧读回范围为 176..207，PIX 捕获为 208；严格同帧 guard 正确拒绝，不能拿 207 当 208 |
| `live-readback-2603-03/replay-2603` | 2603.25 / 2603.25 | 128 连续帧 181..308 覆盖实际捕获 frame 214；live SR 与 replay 显著不同，replay 与 seed 全 RGB 逐值相同 |
| 同原 capture 的 `replay-2610` | 2603.25 / 2610.28 | 直接打开旧格式被明确拒绝 `E_PIX_UNSUPPORTED_FILE_VERSION_OLD_CAN_MIGRATE`；不是渲染结果 |
| 同原 capture 的 `replay-2610-converted` | 2603.25 / 2610.28 | 转换副本后回放成功，仍与 2603 replay 完全相同并保留 seed；仅升级回放器不能修复此文件 |
| `live-readback-2610-01` | 2610.28 / 2610.28 | 显式 portable launcher，实际加载 `1.0.2610.28001` capturer；frame 187 的 live 输出与 replay 不同，replay 仍逐值等于 seed |

同帧结果：frame 214 live vs replay/seed 的线性 RGB RMS `0.00559437384502867`、P99 `0.01513671875`、max `0.205169677734375`、
exact fraction `0.03318730107060185`；replay vs seed RMS/P99/max 均 0、exact fraction 1。
FinalBlit 的 RGB8 RMS 为 `1.7412968341766264` / `1.7362511879253928`、P99 都为 3，原门限 RMS≤1/P99≤2 仍 **FAIL**。
原 capture SHA `E913C413A7C16C0E6288139B6F7C00A187F140A599A0DCDA13CEEE318618C144`；2610 转换副本 SHA
`50CBCA2063D2E4DF6A0AAA4F745D663429E61B4142A10D2FA3BFD70267A48653`；转换源/目标 hash 与 exit 0 单独记录在 `conversion-2610.json`。

新版独立 capture SHA `1CA6A4396F4F5DBFCBE62FDB0603893EFD9CA93480AE44CA3777ABE5605686CC`；
实际 capturer DLL SHA `3BE8F4D21117304237BEE82AB1B2C44A672977B534C81BEA940C8AF6C2D573B7`，版本 `1.0.2610.28001`。
128 连续帧 156..283 覆盖 frame 187；live vs seed/replay 线性 RGB RMS `0.00565762857005275`、P99 `0.01513671875`、
max `0.24951171875`、exact fraction `0.03544786241319445`；replay vs seed RMS/P99/max 0、exact fraction 1。
新版 FinalBlit RGB8 RMS `1.8414306612152567` / `1.8484536307450257`、P99 都为 3，仍 **FAIL**。
新版 Editor/driver/PIX launcher 均退出 0，无强杀、工作区全恢复。已检查同帧对比图：live 边缘重建与两张相同的 seed/replay 有可见差别，未进行完整视觉认证。

这证明捕获帧的实际 GPU 输出包含重建结果，而 PIX 记录/回放产物未复现该结果；不能再把原因解释成“捕获时本来就只有 seed”。
旧、新 capturer 与新旧 replay 对照均未恢复 NGX 重建结果；这不是仅升级回放器或普通文件格式迁移就能解决的问题。
目前尚未区分 PIX 捕获记录中的具体遗漏与其 replay 内部执行中的具体遗漏，也未定位到某个私有 NGX/driver API；
不把无可见 Dispatch 单独当作具体内部机制或所有 PIX/NGX 组合均不支持的证明。
NVIDIA 的 [RTXPT 官方 Known Issues](https://github.com/NVIDIA-RTX/RTXPT/blob/main/README.md#known-issues) 也记录 PIX 与 NVAPI/Streamline 的兼容性限制，
并推荐 Nsight；该外部说明不能替代本项目的实际 replay 验收。关闭 DLSS 不能作为本 M2 DLSS replay 门禁的通过方法。

工具：PIX 2610.28 从微软官方下载并验证 Authenticode，提取到 F: artifact 内独立运行，保留现有安装与原 capture；
原旧 capture 的 `save-screenshot` 明确返回没有 capture-time screenshot（`0x80004003`），因此没有采用缺失的 gold screenshot 作为原始帧证据。
此轮仅修改验证驱动、分析器和可选 PIX launcher 参数，不改变 renderer/shader/SDK，也不将 capture transport 或 replay exit 0 标成图像等价通过。

### 2026-11-08 · 用户批准记录放行（P016）

用户在上述排查结论后明确要求“记录放行”。本轮 PIX/NGX replay 图像等价项记为 `WAIVED_BY_USER`，不再阻塞继续本轮 M2。
原始技术结果仍为 **FAIL**，RMS≤1/P99≤2 门限不变；全部 capture/readback、转换祖先、SHA、失败和 negative controls 保留，分析器结果不改写。
放行依据为同帧实际 GPU SR 重建有效、而 PIX 2603.25 与 2610.28 的记录/回放均保留 seed 的证据；具体 PIX 内部遗漏仍未知。
范围仅为本文件封存的 DE72 Engine / 1E795 Editor、Streamline 2.14.1、RTX 5070 / 617.42 和上述 PIX 组合，不构成未来版本的技术 PASS。
Nsight 或后续工具链支持可作为独立补证，不再是本轮 M2 继续的强制前置；其余验收未被放行，M2 整体仍 Partial，M3 未开始。

## 正式修复边界与实现

用户先要求排查原因，随后明确授权“修复刚定位的问题”。不将硬编码 GI 名字、每帧创建 null descriptors 或关闭 batching 的诊断探针留在生产代码。
修复应在现有 Material snapshot → RHI binding 边界表达明确的空 buffer 语义，按反射类型绑定有效 null SRV/UAV；
保留 required-but-missing 的诊断能力，并同步处理 root binding cache、descriptor owner/fence、GI 开关和 teardown。
不能简单把所有缺失必需资源静默填空，或把 root CBV 地址 0 当作有效 null descriptor。

正式实现保留 `SetBuffer(nullptr)` 到 MaterialDrawState：无效 handle + 反射 buffer SRV/UAV 类型表示显式空绑定；有效但过期的 handle 仍报错。
从未赋值的资源仍不自动补空。本地空绑定保留原有优先级。DX12 在 shader snapshot 发布时从实际 DXIL 反射缓存 structured/raw/typed view 类型，
descriptor manager 懒创建并持有最多十种不可变 null staging descriptors，通过已有 recording owner/copy cache/Fence 路径绑定和保活。
native root cache 仍比较实际 descriptor handle，避免不同 shader 共享 root layout 时误复用不同 null view。未支持的显式 null array/view 类型明确拒绝。
DeferredLighting 的 RG/legacy 路径在 Surfel 停用时显式清空六个旧 buffer；DDGI 继续使用其已有 nullptr setter。
未修改 shader、SDK、root layout、jobs、batching 或渲染顺序；没有增加全局 owner 或 artifact schema。

正式修复产物：`F:/AiluEngine/TestArtifacts/streamline_m2_fix_20261107/`。
`RhiValidation --case BIND-NULL --gbv --warmup 0 --iterations 1` 的 `bind-null-gbv-02` 退出 0，完整 InfoQueue callback 证据 errors=0。
同一前端/原生命令列表 real → null → real 三次绘制，五种 SRV（structured/raw/float/sint/uint）192 通道逐值匹配 28/0/28；
null UAV 不修改先前真实 UAV，随后真实 UAV 写入 12。另检查 local-null/global 优先级、未赋值 negative control 和旧 snapshot 不变性。
第一轮 `bind-null-gbv-01` 的 UAV oracle 失败（errors=0）：测试给 GPU 输出设置了 persistent CPU upload，读回重新选择该数据版本；
修正测试为纯 GPU 输出及两个独立 UAV 后通过，保留失败产物，未因此修改引擎实现。完整 `cmake --build --preset build-debug` 退出 0。

`alpha-gbv-01` 已在默认配置完成：1,291 frames、GBV errors=0/warnings=290，945 次 Evaluate 全成功，三档/HDR/Bloom/运动数值通过，Editor/driver 退出 0。
封存 Engine `47CD0CC14AB6A54D95971E221F0F17BF1E12CD04C53B73EE0BD925249919B73C`、
Editor `1E79530DC9EADD99C2CCCD14C03A774ED8B21E5E5A54D5EF0E2795F73EEA8FCE`；后续状态修复不得与这一 pair 混称。

## active GI 复验发现的几何状态缓存缺口

`gi-toggle-gbv-02` 的 Surfel 两次启停、DDGI 添加/移除和 GI-off TAA/DLSS/FSR 流程均完成，Editor/driver 退出 0，但严格 GBV 仍为 **FAIL**：
1,173 frames、errors=1,062/warnings=292；全部 errors 都是 ID 538，`PostprocessOverlayDepth` 的 `ib_object_513` 为 SRV 状态 `0xC0`，
Indexed Draw 要求 INDEX_BUFFER `0x2`。分析器正确拒绝此轮，不以 driver 退出 0 覆盖验证错误。

源码确认：`D3DContext` draw replay 在 `IsIndexBufferActive()` 命中时跳过 `ib->Bind()`；`D3DIndexBuffer::BindImpl()` 才调用 `RequireState(kIndexBuffer)`。
RG/compute/DXR 将同一资源用于 SRV 后，IA view identity 仍相同，state 却已改变，后续 Draw 无法通过 view cache 推断所需 state。
VB cache hit 具有同一结构性缺口。修复是在 cache hit 上补充 VB/IB `RequireState`，继续保留 IA native view 缓存，不全量重绑或禁用 batching。
BIND-NULL 回归增加两次同 list 的几何 buffer SRV round-trip；`bind-null-gbv-03` 的像素/UAV/空绑定/几何状态检查全部通过，完整 GBV errors=0，退出 0。
完整 Debug 构建和两个 smoke 在最终源码上退出 0。

新封存 Engine `DE72D3E286865D07A319D2EF859573DC4D48DDB1009133B84469BD3B90908ACF`，Editor SHA 不变，完整 SDK 清单为 `binary-hashes-state-fix.json`。
`gi-toggle-gbv-03` 使用同一 GI driver/fixture/default jobs/batching，完成 Surfel 两次启停、DDGI 添加/移除、GI-off TAA/DLSS/FSR：
1,125 frames、GBV errors=0/warnings=292；Editor/driver 退出 0，无强杀，workspace-integrity 全部 Restored。
11 组捕获、56 连续帧的 finite/非黑 final output/实际 GI pass 和时域模式检查通过（`gi-toggle-analysis.json`）；不认证 GI 质量。
最终 pair 的完整 AlphaTest Q/B/P 复验 `alpha-gbv-02` 于 2026-11-08 完成：1,303 frames、GBV errors=0/warnings=290，952 次 DLSS Evaluate 全返回 0。
三档 HDR/Bloom、静态/运动连续帧数值通过，Editor/driver 退出 0，无强杀，workspace-integrity 全部 Restored。
已检查最终 contact sheet，所选帧无明显黑屏或整图损坏；完整视觉验收不据此标 Pass。初版 `alpha-gbv-01` 保持独立 binary 边界。
最终分析器仍拒绝 `gi-toggle-gbv-02`（EXPECTED_FAIL），没有放宽 errors=0 门禁。

完整材质/蒙皮/透明/UI、PIX replay 和 M0/M1 缺口仍未验收。M2 不标 Passed，M3 未启动。

## 诊断结束时的恢复与验证（正式修复前历史）

`D3DGraphicsPipelineState.cpp` 已与排查前备份逐字节一致，git diff 为空；lighting shader 未修改。
为避免 Copy-Item 恢复旧时间戳导致增量构建跳过，恢复后显式更新时间戳，再运行 `cmake --build --preset build-debug`，退出 0。
恢复后 Engine SHA `4CF990C94E03B6B6976D36212CD87391782572768925699B10E9AEE8E125026C`；
`StreamlineDx12BridgeSmoke`、`CameraTemporalHistorySmoke` 均退出 0。
四轮工作区恢复检查均通过，无遗留测试 Editor。诊断成功不代表正式生产修复已经落地。
