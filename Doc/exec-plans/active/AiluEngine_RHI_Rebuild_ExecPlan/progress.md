# AiluEngine RHI 全面重构 — Progress / Resume State

> **计划状态**：IN_PROGRESS · **M0–M10**：PASSED · **当前阶段**：M10 / PASSED · **下一阶段**：M11 / TODO（未启动）

## Current Milestone

- 2026-11-01启动、2026-11-02关闭：本轮仅执行 `M10 — Binding Layout / Binding Set / Bindless Integration / PASSED`（D079），前置M9已通过，起点 `f7f8219c` / master。
- T10.1–T10.4全部关闭。实现提交 `1be19854`；最终Engine SHA256 `83C5CABF494B519AED66EC98ED096449FBA8A56BFBEF85422983C75369EC1C06`。严格 `validation-summary.json` PASSED / failures为空。
- 工作树初始干净（`git status --short --ignore-submodules=all`）；普通status遇到DirectXTex子模块权限限制，未修改第三方。证据根 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M10/2026-11-01/` 按任务启动日保留，验证跨11-01/11-02。
- D075：沿用本轮用户关键正确性要求，BIND-01..10 的适用 CPU/native/GPU、Debug/GBV、必要生产回归及一次实际 Editor/黄金图/恢复为门禁；完整性能矩阵不重跑，D036 原门限/FAIL/环境限制保留。1k+ 绑定的缓存/分配有界性仍为正确性检查，不把单次采样冒充冻结性能比较。
- 复用M1 immutable descriptor、producer/recording owner/Fence与M9 view cache，无第二套生命周期；公共Layout/Set、反射/root blob校验、typed view/sampler/bindless、旧API适配及Graphics UAV修复已落地。
- 最终同83C5 DLL：CPU149，Binding Debug/GBV各133/7GPU、PS UAV19/3GPU、mixed-library28、八项生产用例、Debug/Player/离线cook、实际Editor严格M0黄金图、真实RenderThread DXR/Compute/DXR12帧、9文件初始哈希恢复及进程0通过。BIND-LIBRARY只做真实CPU反射，无GPU dispatch，不能冒充DXR dispatch验收。
- 原07E8/740E与各失败目录按实际版本保留，不重标最终DLL；完整性能矩阵未重跑，D036历史FAIL/阈值/限制保留。本轮停止，未进入M11。以下M9为已关闭历史。

### M9 已关闭基线（历史记录）

- 2026-11-01 本轮：`M9 — TextureView / BufferView / Subresource Identity / PASSED`（D074），T9.1–T9.4 关闭。起点 `bad91cb5` / master，工作树干净（忽略不可访问的 DirectXTex 子模块）。本轮仅 M9，未进入 M10。
- Implementation Commit：`33ae30b9`；最终 Engine SHA256 `54577AEB42DF767768F1E16FA730B31675B8D86F878DF14203792F4D0639A962`。`validation-summary.json` 为 PASSED，failures 为空。Texture、Buffer 与验证三个子代理并行，主代理交叉审查、统一构建/运行与证据收尾。
- 本轮沿用用户关键正确性验收要求：VIEW-01..12 的适用 CPU/native/GPU、Debug/GBV、必要生产回归与单次实际 Editor/黄金图/恢复为门禁；不重跑完整性能矩阵。D036 冻结阈值、历史 FAIL、环境限制原样保留，资源泄漏、无界增长、ownership/Fence 与功能错误不能延期。
- 证据目录：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M9/2026-11-01/`。CPU254、最终 native 各69/19GPU、最终 View266/4GPU/3真实Fence、mipgen81/8cases/2445094texels、Debug/Player及实际Editor/M0黄金图/9文件初始哈希恢复通过。
- 版本边界：11项生产GBV矩阵属于 F992D48E DLL；最终仅 mipgen adapter delta，由保存旧DLL的 RED、最终54577 native Debug/GBV、完整 View/Fence 增量、8组 mipgen GBV及实际Editor/严格M0黄金图覆盖。原失败/旧DLL不重标，未宣称所有11项都在最终DLL重跑。以下 M8 为已关闭历史。

### M8 已关闭基线（历史记录）

- 2026-11-01：`M8 — Buffer Descriptor, Memory & Upload/Readback / PASSED`，T8.1–T8.4关闭；本轮仅 M8，M9 未启动。
- Implementation Commit：`b4c540ff`，起点`ee44511b` / master。最终Engine SHA256 `8796B637B05E6E0152040622D0A8BCA11FF0D4841E1B52F64CA03333324F795C`。`validation-summary.json`严格汇总PASSED，失败列表为空。
- 验收版本：九项生产矩阵与native2136/160GPU为F5A1C217 DLL；最终只有pending Resize分配长度一行生产delta，已由完整动态fixture49检查、最终Debug/Player、同新DLL实际Editor与M0黄金图覆盖。原版本证据保留，不重标为最终DLL。
- D061：按本轮用户要求，仅执行关键正确性验收以加速迭代：BUF-01..10 的适用 CPU/GPU、Debug/GBV、最小运行回归仍为门禁；大规模性能/完整16轮黄金图不作为本轮关键验收前置。D036 原冻结性能阈值、历史 FAIL 和未查明来源继续保留，不宣称性能通过。新增正确性失败必须修复后才能关闭 M8。
- 起点工作树干净（`git status --short --ignore-submodules`）；常规 status 遇到 DirectXTex 子模块权限限制，未修改依赖。证据目录 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M8/2026-11-01/`。以下 M7 字段保留为已关闭阶段基线，不是 M8 的当前状态。

### M7 已关闭基线（历史记录）

- Milestone：`M7 — Texture Resource Descriptor & Native Resource Consolidation`；原轮次只实施M7，保持已验收。
- Current Subtask：T7.1–T7.4全部关闭，TEX-01..10、Debug/Player编译、严格M0黄金图、真实RenderThread/DXR、实际画面与恢复通过。
- Implementation Commit/Branch：主实现 `32cf7973`、CPU raw边界 `dab927ab`、截图验证脚本 `8ad14a75`；起点 `e9a74abd` / master。最终Engine SHA256 `07F31C7887E38AD32ECC0702EDA1F148C8A40CF019A8E6ED40D3EBA44E1F4AAE`。
- Status：`PASSED（功能、Debug/Player编译、16轮严格M0黄金图及真实多线程DXR通过；13项性能FAIL按D036延期）`。profiler ON，只Debug；证据根 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M7/2026-11-01/`，最终 `validation-summary.json`。
- 验证版本：13项生产矩阵为32cf，后续仅3行CPU拒绝入口+测试补丁由dab的593检查/60拒绝增量闭环；native-delivery、旧采样、formal-presented和DXR均为最终07F31C DLL。8ad仅改验证脚本，不变更生产二进制；禁止重标早期失败或旧版本证据。

## Progress

| Milestone | Status | Gate / 证据 | Commit |
|---|---|---|---|
| M0 Baseline + Hash/Pool | PASSED | 实现、37 次风险/恢复回归、16 次正式性能、完整 Debug/恢复全部达标 | `9b614a91` |
| M1 Descriptor lifetime | PASSED | 功能/模型/核心GBV、完整Debug、16轮运行/图像及8轮前台通过；9文件恢复；用户接受剩余性能延期（D027），原FAIL保留，profiler保持ON | `d872917e`、`1253e555`、`e7daecd3` |
| M2 Barrier correctness | PASSED | 功能/Debug/GBV/16轮运行图像与恢复通过；用户接受性能延期（D031），原12项FAIL及遗留问题保留 | `5d5353ab` |
| M3 State lifetime / submit | PASSED | 100k有界、20项功能/Debug、16轮运行图像、32项Submit及实际DXR/多线程通过；原性能11项FAIL按D036全局规则延期 | `507ec1b1`、`418fbeb9`；验证 `4c370dc3` |
| M4 Packet safety | PASSED | 19类/CPU、25项功能、16轮运行图像、真实DXR/RenderThread与9文件恢复通过；性能12项FAIL按D036延期 | `1acbeba3` |
| M5 Common types / format | PASSED | FMT-01~09、纯类型/旧资产、native Debug/GBV、8项回归、16轮黄金图及真实DXR/RenderThread通过；12项性能FAIL按D036延期 | `f79a8a95`、`ab0e45ab` |
| M6 Sampler | PASSED | SMP-01~10、纯类型206、native各283/119GPU、旧资产/8项GBV/16轮M0黄金图/DXR与恢复通过；13项性能FAIL按D036延期 | `32ad7fd9`、`25fefea7` |
| M7 Texture | PASSED | TEX-01..10、336纯类型、native各269/92GPU、13项GBV+593增量、16轮M0黄金图、真实DXR/恢复通过；性能13项按D036延期 | `32cf7973`、`dab927ab`；验证 `8ad14a75` |
| M8 Buffer | PASSED | BUF-01..10、CPU222/119、native各2136/160GPU、九项GBV+最终动态49、Debug/Player及单次M0 3D黄金图/恢复通过；性能D036/D061 | `b4c540ff` |
| M9 View | PASSED | VIEW-01..12、CPU254、最终native各69/19GPU、View266/4GPU、mipgen81与11项GBV分版本证据、Debug/Player、实际Editor/M0黄金图/恢复通过；D036/D074 | `33ae30b9` |
| M10 Binding | PASSED | CPU149、Binding各133/7GPU、PS UAV19、library28、最终8用例/Debug/Player/cook/实际Editor严格M0黄金图/真实DXR12帧及9文件恢复；性能D036 | `1be19854` |
| M11 Pipeline | TODO | `PSO-*` | — |
| M12 Commands / sync | TODO | `SYNC-*` | — |
| M13 Device / context | TODO | `DEV-*` / 原 `BND-*` | — |
| M14 RG & assets | TODO | `RG-*` | — |
| M15 Closure | TODO | `FINAL-*` | — |

## Current Milestone Checklist (M10)

- [x] T10.1：反射、Graphics/Compute/Global/Bindless/DXR/ImGui 调用与 Shader ABI 审计，222条声明清单及14行实际compiled/hydrated mapping分开保存。
- [x] T10.2：无 SDK 依赖的 BindingLayout/Set、stage/type/space/count/push constant 校验与 canonical key；CPU149、native schema/typed set fault injection通过，旧 API保留。
- [x] T10.3：最终83C5 typed view/sampler/bindless、owner/Fence、1025实际Draw、并发256 publications与真实Fence通过；graphics PS UAV独立RED/GREEN与mixed-library owner回归通过。
- [x] T10.4：BIND-01..10关键正确性、最终Debug/Player、native Debug/GBV、八项生产回归、实际Editor/M0黄金图、真实RenderThread DXR/Compute/DXR12帧、9文件恢复与最终diff审查通过；只关闭M10。

### M10 实施与验证记录

- 最终验收（D079）：实现 `1be19854`，最终83C5 DLL。`build-library-01`含Engine/Editor/Player/fixture，`build-debug-closure-retry`完整Debug均0；profiler/player cache ON。`cpu-types-closure`149/0，`binding-delivery4-debug/gbv`各133/7GPU、native1025Draw+1Dispatch、8线程256publications/真实Fence与cache有界，均Exit0/errors0/独立分析PASS。
- 最终八项同83C5用例见 `final-functional-suite.json`：BIND-LIBRARY28（实际DXC lib反射，无GPU dispatch）、BIND-GRAPHICS-UAV19/3GPU/64storage+16attachment texels、VIEW-INTEGRATION266/4GPU/3Fence、DESC-BINDLESS8、DESC-IMGUI432pixels/3platform、RG-UAV4帧零误差、CMD-WORKER8/3584words、BUFFER-DYNAMIC49全部通过。旧07E8/740E矩阵单独保留，不冒充最终版本。
- `editor-delivery3-3d` Exit0/foreground与截图前后true，实际画面已查看，120warmup+120samples，704×384/format26 payload SHA256 `2b98050b…`与M0严格一致。两次先发异常分别由精确struct proxy识别及DXR library入口owner过滤修复；未修改AssetRegistry异常清理或渲染算法。
- `editor-runtime/dxr-state-session`真实RenderThread+graphics jobs，DXR→Compute→DXR各4帧native输出，共12帧均finite/nonblank、每阶段engine frame gap全1；Node/Editor正常退出、无强杀。三阶段代表画面已查看；设置/相机、runtime3文件及repo9文件恢复。非Monte Carlo逐像素等价或SDK/Player运行全覆盖声明。
- `shader-cook-closure`83C5离线冷/暖cook及包导出PASS。`delivery-manifest.json`固定42个源码文件与最终DLL；初始/最终9文件哈希完全相同，任务进程0，严格SummarizeRhiBinding PASSED/failures[]。
- 最终1k观测：Debug/GBV前端录制1.6922/1.7503ms，descriptor copies0/ring allocations0/cache hits4/peak5/overflow0。只作有界性与单次观察，完整M0性能矩阵未重跑；原性能FAIL/阈值/D036不变。
- 最后完整构建首轮 `build-debug-closure`与隔离Editor并行，但插件仍从repo加载，触发BlenderLiveLink.dll LNK1168文件锁；Editor正常退出释放后 `build-debug-closure-retry`通过。原失败保留，不把并行构建文件锁当生产编译错误。以下为本轮早期按版本保留的实施历史。

- 公共 `RHI/Types/Binding.h` 已实现 namespace/stage/type/count/flags、push constant、完整字段 canonical key、反射兼容与 typed set 结构校验。`build-cpu-01` 与 `cpu-types-01` 退出0，149项检查通过；这是纯CPU合同证据，尚非生产GPU验收。
- `build-focused-01`：Engine/Player 编译链接通过；RhiValidation fixture 直接构造未export的 FrameAllocator 导致 LNK2019 ctor/dtor 与 LNK1120，测试接缝待修，原日志保留。新增descriptor方法因同源码编入exe/DLL出现C4273，正在统一原有export策略。
- 交叉审查补充：Graphics/DXR snapshot stale handle 跳过会残留旧root，RT texture downcast与错误资源类型需拒绝；bindless owner源须跨Engine DLL/测试module唯一，不能依赖各module局部计数。这些仍属M10关键正确性，不延期。
- 证据根 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M10/2026-11-01/`，初始9个工作文件哈希已保存为 `initial-workspace.json`。现阶段未标记PASSED，无M11改动。
- `build-focused-02` 全部目标退出0。首轮 `binding-debug-01` Exit1、Debug errors0、无超时，第15项独立GPU oracle失败；原CSV/日志保留。fixture整行声明多个uint导致旧文本类型补充无法识别SetInt，现拆成项目既有的逐行声明，并增加constant layout/snapshot/actual-expected诊断，尚待GREEN证据，不改生产Shader解析器或放宽oracle。
- 第二轮审查继续补强两项：artifact反射root slot需对照真实序列化root signature（只验证slot唯一不足）；Compute/DXR旧1024-byte setter/默认内部常量路径需范围检查，合法大外部CBV仍允许。二者为绑定schema/内存正确性，修复后重新统一编译与关键验证。
- `build-focused-03` Engine/Player/fixture及相关smoke全部退出0，最终纯CPU仍149/0。`binding-debug-02` 的12通道legacy优先级GPU oracle全部精确通过，证实逐行uint fixture修正；第49项后直接native录制遇到未发布registry handle而拒绝（Exit1/errors0/no timeout）。正在核对fixture绕过frontend同步点的问题，生产stale校验保持；尚无最终GPU验收。
- fixture修复与失败边界：04改用正常worker native callback，05补手工ResolvedCommandBinding缺失的反射type；原失败目录全部保留。06确认warmup/repeated RGB0/alpha1而native确实1025 draws/1 dispatch；debug_messages中1026条ID211缺IB，与warmup1+repeated1025一一对应。07/08按Mesh::Apply源码确认fullscreen可无VB（SV_VERTEXID），只要求实际IB同步创建/Ready并独立GPU读回indices[0,1,2]；不改Cull、期望像素或生产校验。
- 最终 Debug 首轮 GREEN：`binding-delivery2-debug`，124 checks / 6 GPU cases / 256 concurrent publications / 真实held Fence / 1025 native draws + 1 dispatch，Exit0、errors0、AnalyzeRhiBinding PASS。native schema篡改、typed Compute/Graphics、磁盘artifact hydrate、覆盖优先级、旧快照、过期handle/跨module owner、大外部CBV及setter边界均通过。DLL `07E8FC8A…`；本轮后续GBV与生产回归尚待完成。
- 1k绑定观测：1025 draws后descriptor copies0、ring allocations0、cache hits4、ring peak5、overflow0；前端录制2.2518ms。只是本次正确性/有界性观测，不作为M0冻结性能比较通过。`shader-cook-final`独立离线 ShaderCookSmoke PASS，确认冷/暖cook、cache与包导出兼容，未创建GPU device。
- `binding-delivery2-gbv` 同DLL07E8FC8A，各124/6GPU/256并发/真实Fence/1025Draw+1Dispatch，Exit0/errors0，独立分析PASS。前端录制1.6308ms；最后两份run无缺IB警告，初始IB false→同步创建并GPU indices[0,1,2]的前置证据单独保存。完整build-debug与必要生产/Editor/DXR回归进行中。
- `build-debug-final`完整Debug退出0，Editor/Blender plugin编译链接通过；Player已由focused03编译通过，profiler/player CMake cache均ON。07E8 DLL八项生产GBV（View266/4GPU/3Fence、Bindless8、ImGui432pixels/3platform、RG4、Worker8/3584words、dynamic49、ring容量/取消、Resize8）及适用独立分析全PASS。
- 新正确性阻塞：`editor-delivery-3d`在CommonRenderPipeline构造时先0xE06D7363、后AssetRegistry/Material异常清理AV，Exit -1073741819，尚无有效截图/黄金图；9文件已恢复。`editor-firstchance-01`隔离07E8 DLL/PDB定位真正first throw，不能把二次AV当根因或归入性能延期。
- 最终源码审查确认graphics UAV旧adapter未闭环：默认9999仍选MainSRV，legacy Storage又强制ComputeRoot。只对D3DGraphicsPipelineState的UAV2D/RWTexture3D改走M9 typed StorageView(compute=false)，其他路径不动；正准备独立PS UAV 2D/3D数值RED/GREEN。07E8原DLL/fixture另存`pre-uav-runtime`，既有124与八项矩阵按07E8保留，不重标最终增量版本。
- graphics PS UAV RED/GREEN已完成：旧07E8 `graphics-uav-red-gbv`像素19项都匹配但整体Exit1/errors3（两个ID646 SRV→UAV范围类型错误、GBV1358布局错误）；新740E `graphics-uav-green-gbv` Exit0/errors0，19项/64 storage texels/16 attachment texels/3GPU及独立分析PASS。不把旧像素PASS冒充契约安全。
- `build-uav-proxy-01` Engine/Editor/Player/fixture与 `build-debug-delivery`完整Debug均0；740E `binding-delivery3-debug/gbv` 各133/7GPU通过（新增32-byte struct proxy实际外部CBV数值回归），最终七项生产GBV与独立分析全通过。`shader-cook-delivery`也通过740E；历史07E8矩阵另存pre-delta-functional-suite。
- Editor首异常07E8已由CDB精确定位：`g_perSceneData`为唯一同名whole-buffer struct proxy（3348-byte variable / 3360-byte padded cbuffer），不是独立member；按Name/唯一变量/offset0/STRUCT/size<=cbuffer精确skip而保留root与真实冲突校验。
- 740E `editor-delivery2-3d`仍先C++EH再清理AV。`editor-firstchance-02/cdb-binddesc.log`定位真正第二先发异常：共享`ray_trace/path_tracer_environment.hlsli`独立Compute entry BuildEnvironmentCDF（Version0x50063/type5/ParameterCount0）的无register `_EnvironmentDistributionOutput`被错误合并入DXR root。按DXR library owner过滤非ray入口，保留ray+LIBRARY helpers并严格拒绝真正ray/helper非法register；新真实mixed-library回归待编译/验证。所有CDB/诊断Editor已退出，两个原失败目录保持原状；740E匹配runtime已另存pre-library-runtime。

### M9 已关闭 Checklist

- [x] T9.1：确认维度/范围/format/aspect/counter 与默认范围，公共 ViewDesc/identity 无平台 SDK 依赖；调用审计见 view-callsite-audit.md，最终纯类型 254 项通过。
- [x] T9.2：Texture/Buffer normalize/validate/native converter/cache；完整 Equal、device/resource generation/native version 身份、并发创建和 owner/Fence 协议；native各69/19GPU、integration266/4GPU/3Fence及counter32轮通过。
- [x] T9.3：旧 CreateView/GetView/binding 作为 adapter，Material/Compute/Depth/Cube/Mip/ImGui 关键回归通过；mipgen严格selector兼容冲突以RED/GREEN修复，实际Editor黄金图未变。
- [x] T9.4：VIEW-01..12、Debug/Player、native Debug/GBV、必要生产回归、最终增量、实际 Editor/严格 M0 黄金图及9文件初始哈希恢复；严格 summary PASSED。本轮停止，不进入 M10。

### M9 实施与验证记录

- 最终验收：实现 `33ae30b9` / DLL54577AEB；build-mipmap-02（含Player/native smoke）与最终完整 build-debug 退出0。最终native-mipmap-{debug,gbv}各69/19GPU，delta-view-gbv266/4GPU/3Fence/8线程1024hits，mipmap-green-gbv81/8cases/17generated mips/2445094texels，均errors0。10未派发尾mip继续明确标NOT_NUMERICALLY_VALIDATED。
- 修复前 mipmap-red-gbv：保存的F992 DLL在首128³调用因legacy selector非法mip失败，Exit1/errors0，无超时；修复后GREEN通过。editor-delivery-3d最终Exit0/foreground与截图前后核验true、实际画面已与M8对照查看，120warmup+120samples、native704×384/format26 payload与M0严格一致（2b98050b…）。9个初始受保护文件哈希精确恢复；任务进程0。delivery-manifest固定当前source/binary及版本边界，SummarizeRhiView严格核验后PASSED。
- Editor 首轮 `editor-3d-critical` 在初始化 C++ 异常后析构二次 AV（Material listener/AssetRegistry mutex）失败，未产出截图/黄金图，原日志与恢复记录保留。独立 CDB 副本在 VoxelGI 后捕获 first-chance EH，符号/命令诊断超时，不作为完整根因栈证据。
- 源码确认 Clouds 的 128³/32³ GenerateMipmap 无条件绑定 mip5..8；新 selector 严格检查使未活跃槽中的不存在 mip 抛异常。仅 D3DTexture.cpp 的 mipgen adapter 修正为真实 NumMipLevels、无链返回、四槽全部合法绑定（inactive复用最后active）、3D第二批条件>5；不修改 shader/dispatch几何/颜色。新增 VIEW-MIPMAP 做旧F992 DLL RED与修正版 GREEN；全部旧证据按原DLL身份保留，不能重标为新DLL。
- Mipgen delta 前 F992D48E DLL：`build-focused-final`（M9两个 smoke、RhiValidation、Player）和 `build-debug-before-mipmap` 全部退出0；profiler ON。CPU254/0；`native-delivery-debug/gbv` 各69检查/19GPU/0 error，`final-view-gbv` 266检查/4GPU/3真实Fence/8线程各1024hits、counter32轮有界与native退休通过。
- `final-functional-suite.json` 共11项同F992D48E DLL生产GBV退出0/errors0。Texture integration1769与CPU593、RG4帧/Resize8帧零数值误差、Worker8轮3584GPU words、ImGui432pixels/3platform visits、Bindless8textures、dynamic49、BASE-01及FramePool12全部通过。实际Editor/严格黄金图与最终汇总尚待完成，不先写PASSED。
- 公共 ResourceView/TextureView/BufferView 分离物理资源与访问解释；Texture/Buffer backend converter/cache 使用完整 Equal、device/registry/native 身份并发互斥。旧 main/具体 View 复用 canonical cache；旧 index 与裸 ImGui handle 仅保留兼容桥。
- Swapchain 使用同一 cache 借用 Context 所有的外部 RTV descriptor，ResizeBuffers 前清空 cache 释放 backbuffer COM 引用；没有新增独立 swapchain descriptor owner。
- build-debug-01 因 D3DTextureView.cpp 将 tuple 当 pair 的 first/second 编译失败，已用 structured binding 修复；原日志/exit 保留。build-debug-02 完整构建通过，但其后追加 counter slot generation 与严格 native 校验，不作为最终 DLL 验收。
- 独立 MSVC 首次命令 /Fo 引号错误保留；修正后公共类型编译成功，253 项中 capability fixture 漏 texture_2d 位失败 1 项。补 fixture 位后 253/0 通过，不放宽生产能力限制。最终测试增加 View generation 反例，后续以最终 CPU log 为准。
- Counter 重建审查发现同 desc 保存全部历史 native 版本会增长；已改为原 slot generation 刷新，旧借用 handle 失效，已录制版本仍由 M1 lease/native retain 保护。验证增加 32 次重建、缓存数量恒定与旧 GPU payload 独立 oracle。
- RhiValidation.exe 自编译 DescriptorManager.cpp，用于独立 allocator 测试；integration 不得访问 exe 本地未初始化的 D3DDescriptorMgr::Get。已使用现有 D3DContext::ValidationDescriptorAllocator 接缝，所有 pressure/ReleaseSpace 操作指向实际 Engine-owned allocator，未初始化第二个 manager。
- 第一轮生产 integration GBV 261 项/4 GPU oracle/3 Fence 重建、32 次 counter 刷新及三个 native witness 退休通过；其后只在 fixture output 使用独立 StateId 范围，避免 exe/DLL inline ID 源的潜在碰撞，并增加旧 selector 边界断言，最终须重编复验。
- 最终交叉审查将四类 legacy texture BindImpl/TargetCPUHandle(index) 收敛到 cache 的精确 mip/layer/aspect 实现；cache handle 增加非 owning O(1) 索引，唯一所有权仍为 entry。旧 CalculateViewIndex 以 u64 计算并拒绝跨 10000 分区、main SRV 9999、非法 mip/face，不再 u16 静默覆盖。大范围旧 selector 使用者须切新 API，M15 再删除旧 ABI。
- focused-03 因 fixture 调用私有 FlushResourceBarriers 编译失败；RequireState 自身已完成批次刷新，已移除重复调用，不扩大生产 API。focused-04 post-build 复制 DLL 遭并行 native 测试占用失败，改为串行后 focused-05（含 Player）通过；原失败保留，后续构建/运行不重叠共享二进制。

### M8 已关闭 Checklist

- [x] T8.1：创建、usage/memory、默认 view、counter、上传和回读审计；见 `buffer-creation-map.md`，发现 dormant legacy UAV 位、异步栈捕获、Map 后读取、frame-age pool 复用与 DrawIndexed ABI 顺序问题。
- [x] T8.2：公共 u64 `RHI::BufferDesc` 与 limits/range/canonical key，DX12 factory；MSVC/clang 独立纯类型各222 checks通过。生产接线尚待最终编译/GPU验证。
- [x] T8.3：Upload/Readback/counter owner、command-local immutable Upload versions、实际 Fence/CPU lease、Constant pool frame-slot 复用；最终readback GBV190、pool39、dynamic46通过。
- [x] T8.4：BUF-01..10、最终完整 Debug/Player、九项生产GBV与delta49、同最终DLL单次M0 3D黄金图、源/二进制证据和9文件恢复通过；M9未启动。

### M8 实施记录

- 2026-11-01 起点 `ee44511b` / master。仅M8，允许子代理并行；不读取M9任务或实现View cache。公共物理desc无stride/format/counter；旧DTO保留默认views到M9，池key必须包含规范化后的物理+view事实，避免同resource不同default view误复用。
- D062：审计源码确认旧read-only structured调用（FrameResource等）仍保留constructor默认create-UAV位；旧backend实际上忽略此位。Legacy adapter规范化为无UAV而非盲目拒绝现有调用；新物理usage严格校验。Constant旧默认Storage/SRV/UAV同样未代表真实Upload能力，显式归为Uniform+CopySource/CpuUpload。
- D063：旧Indirect确实使用独立count buffer；兼容adapter显式补counter，physical desc不增加字节/不在Upload时改target。AS独占usage和固定native state，拒绝普通copy/upload/UAV，专用DXR build路径保留。
- D064：Readback池持有weak lease，GPU copy和Map中callback共同持有strong lease；最后owner释放前不复用、不按帧龄推断完成。异步捕获source/fence/callback/lease的值，回调仍在JobSystem worker，Map期间消费，异常也Unmap；CommandReadBack共用相同完成协议。
- D065：CpuUpload更新不能对共享GPUBuffer rename；每个native list保留并选择(handle,generation)版本资源，v1→v2→v1回切和并行录制分别验证。GPUOnly仅缓存最近generation，旧版本再次出现重新Copy。新增缓存随既有command Fence/cancel清空，没有第二套registry。
- D066：ConstBufferPool以真实frame slot等待后的ResetFrameSlot发布可复用节点，替代age>2；logical requested每lease更新。Vertex/Index继续高层包装，物理分配共用factory；动态重建保留旧mapped resource直到初值复制完，Index resize按旧有效范围保存初值。
- 编译01失败：D3DBuffer.cpp尾部缺括号（源编辑错误，已恢复原尾部并复核）、UploadBuffer.cpp类型限定命中嵌套namespace（已改全局限定）。原log/exit保留；不能作为编译通过。focused02进行中，最终所有后续改动仍需最终build。
- 后续编译接线：focused02/04暴露fixture直接调用未导出DX12 virtual和ConstBufferPool/template helper的LNK2019；改用GraphicsContext基类虚派发，窄导出已有必要API，test-local frame helper读取真实context帧数。focused05/06均通过，06包含Player；完整Debug03通过但之后新增export，最终完整Debug仍以build-debug-final为准。
- 旧兼容CPU早期87检查后AS策略冲突的FAIL保留观察，不作为最终证据；最终cpu-delivery-types/legacy为222/119，均0 failures。独立MSVC/clang公共类型各222通过，见buffer-types-summary.json。native-delivery Debug/GBV各2136 checks、160 GPU cases、0 errors，含stride4/16/64、Typed/Raw、Append/Consume8→0、非零StartIndex2/BaseVertex1的64精确红像素Indirect Draw和128在飞资源读回。
- 最终生产套件final-functional-suite.json：BUFFER-DYNAMIC(46)、BUFFER-READBACK(190，64轮/4096次lease周转)、BUFFER-POOL(39)、FRAME-POOL12、RG-UAV12、BASE-01四轮、DESC-BINDLESS8、CMD-WORKER8、RESIZE-CHURN8，九项runtime均0且GBV errors0；六项旧case独立numeric_analysis全部PASS。RG/Resize共20帧误差0，Worker3584 words通过。
- 动态wrapper两次真实gate重建，native销毁witness确认旧Vertex/Index资源在实际Fence前仍存活，完成并释放recorded refs后销毁；增长/缩小保留旧有效数据。池原slot最终submitted96、blocked94、return completed96，真实NewFrame等Fence而非伪造frame-age；常量1byte写入保留padding sentinel并GPU读回165。
- CpuUpload前缀更新增加requested-byte CPU shadow，保持后缀并为每个recorded version发布完整不可变快照；四种小常量尺寸的partial-update regression通过。新shadow仅在第一次SetData分配，随原GPUBuffer owner析构，不新增全局owner。
- D067 最终审查关闭pending Index Resize容量越界：旧实现分配retained_bytes但立即公布new_size；连续异步Resize或随后CPU写入会越过暂存区。最终生产delta仅将vector长度改为new_size*sizeof(u32)，保留旧前缀并零初始化新增空间。delta-dynamic-gbv49检查通过，新增两次安全capacity断言、提交前Resize12→20与尾部CPU写、完整80字节GPU精确读回。
- 版本证据：原九项套件/2136 native/222+119 CPU来自F5A1C217 DLL；最终pending-resize一行生产delta与增强fixture由新DLL增量验证，D3DBuffer.before-pending-resize.cpp保留原源码，严格汇总器验证只有该行变化。最终DLL用于delta49与Editor/黄金，不重标九项原证据，不把旧46冒充最终49。build-resize-tests和build-debug-resize-final均0，Profiler ON。
- 最终关闭：delta49与Editor同DLL8796B637；Baseline3D warmup120+samples120、704×384 R11G11B10_FLOAT、finite，payload SHA256 `2b98050b1d6627b5188dfe707ef6b90639a50404523fc1ac902a5b6a393dbe0e`与M0逐字节一致。实际截图73row、前台前后均true且已view_image；Editor退出0、无forced stop，9文件恢复true，本轮残留进程0。
- `SummarizeRhiBuffer.py`核验三组最终构建退出、CPU/native检查完整性、九项GBV/六项独立数值分析、原/最终DLL与一行源码delta、真实Fence和native销毁、M0黄金与恢复、当前source/binary哈希后输出PASSED。实现提交b4c540ff；未实施M9、未改原性能门限。

## M7 Checklist（已关闭）

- [x] T7.1：创建/owner/调用链审计，见texture-creation-map.md；普通旧mip0=1，真正array0拒绝；旧relative union无有效计算者。
- [x] T7.2：物理TextureDesc/Extent3D/strict validation/canonical key，MSVC与clang各336 checks、无graphics SDK搜索路径独立头编译通过。
- [x] T7.3：native factory统一2D/Cube/3D/RT，DX12设备/格式/Usage/MSAA校验；无歧义native Debug/GBV各269 checks/92 subresources/0 errors通过。
- [x] T7.4：TEX-01..10与13项生产GBV、最终593/60/25 CPU增量、旧采样、完整Debug/Player、16轮严格黄金图、8张实际UI与6张native显示、真实RenderThread 12帧DXR/Compute及9文件恢复通过。13项性能按D036延期，M8不启动。

### M7 实施记录（已关闭）

- 2026-11-01：由M6 PASSED启动本阶段；初始工作树干净，证据F:/AiluEngine/TestArtifacts/RHI_Rebuild/M7/2026-11-01/。
- 新RHI描述仅存physical extent/dimension/layers/mips/samples/typed format/usage及显式cube/mutable许可；严格拒绝无效组合，factory设备caps+DX12限制后再创建，不新增资源owner。
- LegacyTexture保留旧sampled mip>1=fullchain、mip0=1；CubeArray包装仍1mip。普通2D的array0是旧未使用sentinel；显式数组0层拒绝。relative尺寸由新RDG::RelativeExtentDesc显式解析，保留旧DTO字段到M14/M15。
- Attachment DTO与物理key分离；FrameResource池及旧临时RT池采用canonical物理比较，每lease刷新pass/readability/RT-sRGB。临时池补强碰撞、rehash稳定节点指针及EndFrame后最终Fence复用/清理。
- 旧临时池静态RED：pool-static-red/static-red.json证明RGBA32F ordinal2与RG16F ordinal34原压缩hash同值33587208，原查找无完整equal/有效Fence；不声称旧GPU测试已运行。
- 初次build错误：Texture.cpp缺GraphicsContext include；已修。build02测试Ref误写auto*；已修。build03 RhiValidation编译通过，但之后测试与CPU边界仍有修改，不能作为最终完整Debug。
- 初轮native-debug：269检查/92 GPU subresources，4项MSAA颜色oracle FAIL但debug_errors=0。native-diagnostic确认全部count1/2/4/8实际64,127,191,255，旧期望64,128,191,255；float .5的UNORM量化允许127，原FAIL保留。测试改用无歧义G=0端点，仍逐像素精确，不放宽容差；native-exact-debug/native-exact-gbv均269 checks/92 subresources/0 errors通过；这些factory证据对应未改变的factory源，完整最终二进制仍将复核。
- 新TEXTURE-POOL和TEXTURE-INTEGRATION fixture与独立分析器已接入；分析器5项/12项控制通过，不等同生产GPU通过。
- 发现旧CPU SetPixel按sizeof(Color)写小格式、3D非立方分配误用width作height且尾mip可变0；属于M5留至M7的明确边界，正修复打包/拒绝及真实3D footprint上传，随后新增GPU读回。

- 生产GBV初轮TEXTURE-POOL 41 checks、TEXTURE-INTEGRATION 1769 checks/1709 float4 pixels、TEXTURE-CPU 590 checks/57拒绝/25subresources/1948bytes与FORMAT-LEGACY 13artifact+4ordinary/59mips/4depth/5拒绝均runtime/analysis=0。
- 最终线程复核发现新增pool读取接触旧普通CPU Fence计数与GPU getter共享缓存写：已改_frame_count/_fence_value原子发布，GPU getter直接native读取；审查确认frame acquire后捕获一次最终Fence保守充分，重复Release不重置。完整build-debug-final.exit=0，build-tests-player-final.exit=0（含Player）；随后最终版本重跑。

- 32cf7973最终功能矩阵13项runtime/analysis均0（final-functional-suite.json）。随后对CPU raw入口增补3行边界：SetPixelData的BC零pixel-size拒绝、旧CPU CubeMap压缩/超上限拒绝；避免普通BC4-byte dummy分配被8-byte block上传读越界。保留32cf DLL配新fixture的cpu-raw-red-gbv预期退出1、errors0，在危险上传前负向断言停止；当前cpu-raw-green-gbv退出0/analysis0，593 checks/60拒绝/25subresources/1948bytes。原13项及590/57版本保留原标识，最终CPU证据以raw-green为准。
- 增量完整Debug及RhiValidation/SamplerSmoke/Player编译再次通过（build-debug-raw-guard.exit=0、build-raw-guard-tests.exit=0），无header/ABI改动，额外源差仅上述拒绝入口和对应fixture/analyser。最终CPU分析器13组控制通过，含旧57拒绝覆盖不足被拒；原12组控制不覆盖。

- 最终关闭：formal-presented 16/16运行与analysis通过，四组每组3次统计ON+1次运行时OFF、冻结warmup/samples不变；16个DDS实际payload hash逐字节对应M0。8张Editor截图均有截图前/后实际前台true，并逐张view_image；另外6张DXR/Compute debug/present输出已查看。
- 真实多线程：dxr-state-session包含DXR→Compute→DXR各4连续native帧（各steps=[1,1,1]），共12帧finite/nonblank/nonuniform；RenderThread实际存在，Node/Editor退出0，无forced stop；settings/相机及12项文件备份恢复通过。
- 最终恢复：9个workspace-before保护文件SHA完全一致，本轮Editor/RhiValidation/Sampler/native测试进程Count=0；其他阶段runtime未修改，profiler ON。严格summarize_m7.py验证source/binary/版本覆盖、构建/功能/原始DDS/前台/恢复完整后输出PASSED。
- 正式性能比较仍13项FAIL：2 descriptor CPU、1个3D RG record与10个RSS/peak/private，原值与门限见formal-presented/performance-comparison.json/.csv，D036延期；冷启动原始行见cold-start-observations.json。没有性能或内存归因修复声明，未进入M8。

## M6 Checklist（已关闭）

- [x] T6.1：核查Texture/Material默认与覆写、Standard Lit/Compute/DXR动态索引、固定s0–s7与PCF；确认旧反射SamplerDesc继续作为资产适配入口。
- [x] T6.2：独立纯C++类型、206项纯类型检查、owner隔离handle、2048不可变cache及强碰撞/8000次并发访问通过。
- [x] T6.3：动态/静态共用精确native映射、caps、旧API桥接；最终native Debug/GBV各283 checks/119 GPU queries、错误0，固定static字段与序列化ABI保持。
- [x] T6.4：旧资产/采样、Debug/Player编译、8项功能、最终16轮M0黄金图、真实DXR/Compute与恢复通过；13项性能FAIL按D036延期。M6关闭，M7不启动。

### M6 实施记录

- 2026-11-01：启动M6；源码确认旧SamplerDesc为ASTRUCT且通过TextureImportSetting/AssetTextureBinding序列化，不能直接typedef替换；保留authoring DTO，native缓存仅接受RHI::SamplerDesc。
- 新接口严格拒绝NaN/Inf、无效枚举和超caps请求；旧适配器保留历史finite/clamp策略。普通颜色默认不启用comparison，固定shadow sampler保持Less，新增比较采样由显式新接口申请。
- 原有D3DDescriptorMgr还持有大量CBV/SRV分配设施；采样器堆/cache抽为其直接拥有的小型D3DSamplerCache，以便独立native测试，沿用GPU idle后销毁，无逐项释放/驱逐。
- baseline-runtime保留旧二进制；原有2026-10-25 SamplerSmoke.exe启动退出-1073741511（入口与当前DLL不匹配），没有进入测试，不能作为修改前GPU通过证据。将重建测试并对照冻结黄金图与旧映射语义。

### M5 Checklist（已关闭）

- [x] T5.1：100/50/12旧枚举，原73有效native映射/26遗漏；初轮752行，最终inventory-closure覆盖99文件/819行并关联实际创建/拒绝证据，旧值冻结b412ed0b。
- [x] T5.2：69 typed格式、metadata/component kind、block footprint与flags；MSVC/clang各1660检查通过，无Windows SDK搜索路径的单头编译通过。
- [x] T5.3：native Debug/GBV各640检查，284能力行、20明确Unsupported维度、4depth实际资源/DSV/SRV、32像素读回；错误0。
- [x] T5.4：完整Debug/Player、FMT-01~09、4普通RG8+13artifact/59mip/4depth/5reject、8项GBV、16轮黄金图、真实DXR/Compute12帧及9文件恢复通过；性能12项FAIL按D036延期。

### M4 Checklist（已关闭）

- [x] T4.1：19种命令矩阵、Name/Destroy补全；静态RED/GREEN及CPU构析通过，见gfx-command-type-audit.md。
- [x] T4.2：未使用Reset全部删除；28478次构析、7200峰值并发/扩容、1次构造异常与1次重复归还通过，live=0。
- [x] T4.3：最终CMD-WORKER Debug/GBV、CMD-POSTSUBMIT及CMD-RESIZE-STOP Debug/GBV均runtime/analysis=0；自动capture取消/同步借用拒绝与恢复通过。
- [x] T4.4：完整Debug、25项功能、16轮正式运行/黄金图、12帧实际DXR/Compute及恢复通过；录制/分配统计与原阈值比较已记录，12项性能FAIL按D036延期。

### M3 Checklist（已关闭）

- [x] T3.1：Native生命周期与锁序审计；修改前BASE-07增长曲线。
- [x] T3.2：Native销毁事件 + Fence收集；LIFE-01~05最终独立通过，22项ST/BASE-01 GBV回归通过；checkpoint A（本次提交）。
- [x] T3.3：只处理touched状态的Overlay、异常停止协议、133组差分、4档微基准及BASE-07原M0的16项比较通过；checkpoint B（本次提交）。
- [x] T3.4：Debug、ST/GBV、RG/Readback/Resize/线程/DXR与恢复通过，性能比较已完成；原11项FAIL按D036延期，M3验收关闭。

### M2 Checklist（已关闭）

- [x] T2.1：ST01/02 RED 和 OrderedBarrierTrace，记录实际 API/调用链与特例。
- [x] T2.2：Queue exact boundary；ST01/02/03 与四类子资源组合通过。
- [x] T2.3：ST04–ST10、UAV/Aliasing/批处理、固定 heap 与 NativeResource 独立身份。
- [x] T2.4：完整Debug、生产RG/非RG、GBV、Barrier计数、独立提交和恢复完成；性能12项FAIL、Resize尾部与环境限制按用户决定接受延期（D031），阶段验收关闭。

### M1 Checklist（已关闭）

- [x] T1.1–T1.4：实现 `e7daecd3`；功能/模型/核心 GBV、Debug、16轮运行/图像、8轮前台、9文件恢复；D027 接受性能延期，profiler 保持 ON。

### M0 Checklist（已关闭的历史）

- [x] 确认 HEAD、Windows SDK、DXC、编译配置和独立 fixture 启动命令。
- [x] 选定 Raster/PostProcess、RG/UAV、动态 Resize/Churn 三类独立 fixture，并采集首轮基线；不等同于 Editor 交互视觉验收或性能基线。
- [x] 对 `BufferDesc` Hash 失败先行测试；`red-buffer-hash.log` 为退出 1。
- [x] 对资源池强制 Hash 冲突补二次 Key Equality；Buffer/Texture 的强制碰撞 RED→GREEN。
- [x] Buffer/Texture 不同资源规格的 CPU Key/碰撞回归，以及真实 GPU frame slot Fence 前后复用验证；不包含未来 M8 的全部 View/Usage 矩阵。
- [x] 编译+运行+最小测试证据完整；默认配置恢复通过。
- [x] M0 实现提交 `9b614a91`，证据闭环，设置 PASSED；本次未开始 M1。

### 早期独立 fixture 的 API 依赖 / 测试基线（历史，BASE 扩展见 M0-G 与最终 Validation）

- 启动：`Application::Initialize` + `kHiddenCompat`；显式关闭音频和多线程录制；引擎资源与 `ShaderInterop.h` 复制到每次 F 盘独立项目，所有写入留在该目录。
- RG/Compute：`RenderGraph::{CreateResource,AddPass,Compile,Execute,EndFrame}`、`RenderGraphBuilder::{Read,Write}`、`ComputeShader` 与 `CommandBuffer::Dispatch`；使用真实 transient texture，三 Pass 为 Fill UAV → Consume SRV/UAV → CopySrc capture。
- 生命周期：`FrameResourceManager::{NewFrame,AllocBuffer,AllocTexture,FreeBuffer,FreeTexture}`；补现有类的 DLL 导出，沿用原 owner/frame slot/Fence 机制，不另建池或修改 Barrier/Descriptor 策略。
- GPU 在途：仅 Debug 的 `D3DContext::GetValidationQueue` 供独占 fixture 插入未完成 Fence wait；正常命令仍走 `GraphicsContext`。记录实际 submitted/completed 值；10 秒看门狗只负责异常解锁，不作正确性判据。
- Resize/Readback：`ResizeSwapChain` → 帧边界 `ApplyPendingSwapChainResizes` → 核对原生 backbuffer 尺寸；`ImageCaptureService` 逐帧 DDS + 独立 Python 全像素 oracle。
- 运行入口：`Test/RunRhiValidation.ps1`，参数 `-Executable ... -OutputDirectory <fresh F: dir> -Case RG-UAV|RESIZE-CHURN|FRAME-POOL -Seed 17 -Iterations N [-EnableGBV]`；后接 `python Test/AnalyzeRhiValidation.py <output>`。当前只覆盖单线程录制，不据此宣称异步/多 List/Descriptor 在途验收完成。

### M4 最终验收与性能（D038 / D036）

M4 PASSED；M5保持TODO。`validation-summary.json` 是本阶段汇总，完整实现与ownership审计见 `gfx-command-type-audit.md`、`command-ownership-audit.md`。

- 最终完整 `cmake --build --preset build-debug` 退出0（`build-debug-delivery.log`）；定向targets、末尾独立smoke运行与Python路由复核均通过。只Debug，profiler保持ON；未执行Release或ASan，不将Debug计数/GBV冒充ASan覆盖。
- `formal/formal-performance-suite.json`：Empty/3D/Compute/Resize各3轮统计ON+1轮运行时NoStatistics，共16/16运行与独立图像分析通过；Editor预热120/采样120，Compute/Resize预热30/采样120，分辨率/seed17及M0协议保持。
- 四组所有native黄金图均与冻结M0字节哈希相同；8次Editor前台/截图检查通过。实际复核Empty与9网格3D截图并对照M3，未见本阶段图像回归。capture transport、像素分析与截图复核分别记录，不宣称新增原生输入/DPI/所有Editor UI验收。
- `editor-runtime/dxr-state-session`：实际RenderThread开启、9个mesh/11实体，精确DXR→Compute→DXR pass各4帧，共12个原生浮点帧均finite/nonblank；每组engine_frame steps=[1,1,1]。另有6个Debug GI/FinalBlit PNG，已复核三种模式的几何、天空和显示结果；随机采样图不作逐位golden。Node/Editor退出0，无强停，设置/相机及12项source/runtime配置恢复。
- `recording-pool-comparison.json`：下表为native recording CPU毫秒。after是3轮p50/p95各自的中位数；Editor before来自M3三轮，Compute/Resize before来自本阶段保存旧DLL的单轮。无新阈值，也不把顺序差异直接归因于M4。

| 场景 | Native p50 before→after (ms) | Native p95 before→after (ms) | packet acquire/frame中位数 | packet peak |
| --- | --- | --- | --- | --- |
| Empty Editor | 3.20155 → 3.30030 | 3.35894 → 3.52861 | 289 | 594 |
| 3D | 3.94695 → 3.98425 | 4.11483 → 4.17958 | 342 | 619 |
| Compute 65 pass | 3.36945 → 3.42240 | 4.23742 → 3.98445 | 391 | 457 |
| Resize 65 pass | 4.13085 → 3.47730 | 4.72377 → 4.09501 | 391 | 457 |

- 各轮post-warmup packet live=0、capacity=5000、payload增长=0；acquire为逻辑packet分配，capacity为raw payload槽，不代表全进程malloc。旧DLL没有packet专用计数，不伪造before计数为0。NoStatistics只关闭Context/descriptor聚合，Debug packet诊断仍启用。
- 原冻结比较退出1，完整结果 `formal/performance-comparison.json/.csv` 仍FAIL：Empty/3D descriptor CPU=0.12895/0.14165ms，上界0.08825/0.09000；另10项RSS/peak/private超界。总CPU/GPU queue及其余已冻结项没有新增FAIL。按D036延期，不改阈值、不宣称性能已修复；预热首帧约72s/60s的异常也单独留待调查。
- 采样前后同一Unity进程存在，未操作用户应用，没有逐帧竞争GPU负载记录或随机化A/B；不把RSS/private差异全部归为驱动或本次改动。历史Type/Material allocator警告保留，packet/state有界不证明全引擎无泄漏。
- `final-restoration-check.json` 九文件哈希精确一致，`final-runtime-state.json` 无本次遗留进程，`final-profiler-state.txt` 为ON。末尾分析器禁止checkout字节码写入，本轮新pyc移至F盘python-cache；smoke target自行复制所需DLL并直接运行通过，Engine SHA256仍为D40FE726…C438DA0。

### M4 最终功能矩阵（实现1acbeba3）

- `build-tests-acceptance.log`、`build-debug-acceptance.log`：定向targets及完整Debug均退出0；profiler ON，未运行Release。
- `cpu-smoke-acceptance.log`、`jobgroup-smoke-acceptance.log`：最终Engine二进制复测退出0；pool构析28478/28478、acquire/release28479/28479、live0、peak7200/capacity7304；JobGroup guarded 10000次正常退出。
- `acceptance-functional-suite.json`：25/25 runtime=0且analysis=0；含CMD-WORKER Debug/GBV、CMD-POSTSUBMIT GBV、CMD-RESIZE-STOP Debug/GBV，及Overlay、提交故障、完整状态正确性、100k Debug + 10k GBV生命周期、BASE01–03、RG/UAV/Import、Resize、FramePool、DESC四项与3轮BASE07。
- CMD：每个CMD-WORKER运行3轮，串行与反序完成的并行录制依序提交，Python各检查1344原始GPU字；Stop每轮6在读+2排队owner精确销毁，未提交批次异常不增加Fence且可重试。真实capture自动取消为Idle并可重新capture，同步借用中Clear拒绝后恢复，各1次探针析构。
- 组合Resize/Stop：Debug/GBV各3轮，在旧backbuffer真实GPU in-flight时Stop取消6在读+1排队packet，native引用在未完成Fence前保留，pending Resize等待完成后更新尺寸；各14430旧backbuffer半浮点像素由独立Python检查。
- 100k结束state_entries/resident=2、pending=0、retired=100000；该结果只证明本阶段状态表及事件有界，不证明全进程无泄漏。
- `analysis-controls.json`：GPU链字、capture stale writer、同步借用拒绝、postsubmit callback计数及Resize像素五项篡改副本均退出1，原有效样本不改动。
- `oidn-shutdown/run-summary.json`：旧OidnGpuRenderGraphSmoke退出2（Unsupported），无强制停止/崩溃、保护文件恢复；不再复现M0的late CommandGroup→已释放CommandPool崩溃。仅证明当前未配置GPU denoiser的正常退出路径，GPU denoising功能仍Not Configured。
- 全部最终GPU结果的Engine SHA256为`D40FE726A164E616CA265D8E75D6D3F17B04CC7EF86D327CEB016E9F8C438DA0`；第一批run-summary的GitSHA仍为4497a2b9（当时dirty实现），随后固定为1acbeba3。`implementation-manifest.json`和runtime binary-manifest对应实际源码/二进制，不能仅以旧GitSHA否认这些运行使用新DLL。

### M4 实施过程 / 初轮证据（保留历史）

- 最终源码审查又确认两项门禁并修复：失败FrameDebugger session原未被生产清理（中间fixture手动Finalize掩盖）；同步GetCommands借用遍历未持mutation scope。现使用原CancelCapture在join后exchange/delete失败session，不发布坏Ready；同步私有helper持完整scope。fixture移除人工Finalize、验证自动Idle/新capture恢复，并在同步callback阻塞时验证Clear被拒绝。完整最终build/运行证据尚待补齐。
- 中间矩阵已有CMD Debug/GBV、postsubmit、Overlay Debug/GBV、submit故障6项runtime/analysis通过；为验收上述最终修复已停止中间suite，未完成state-gbv仅保留中断产物，不计通过。最终重新用acceptance-*新目录，旧final-*不覆盖。

- `build-debug-01.log`、`build-tests-02.log`、`build-debug-final.log`：完整Debug及定向targets通过；后续仅修测试的非法前置条件，RhiValidation正在补编。
- `command-coverage-red.log`：基线4497a2b9的实际GfxCommand头/源在静态检查退出1（缺BuildAS分派）；当前19项精确Name/具体析构检查退出0。未宣称原Reset路径已运行复现UB。
- `cpu-smoke-final.log`：退出0，construct/destruct=28478，acquire/release=28479（含1次throw），live=0，peak=7200，capacity=7304；function/UploadParams/Vector/String实际持有非空状态，DXR两类各10000循环。
- `jobgroup-smoke-final.log`：guarded 10000次退出0；JobGroup保证未改变，不据此升级其captured state契约。
- 初轮失败均保留：CPU smoke 0xC0000005因测试未Init LogMgr；JobGroup smoke 0x80000003因测试未Init TimeMgr而profiler ON；均补测试初始化后通过。`cmd-first/crash.log`为测试恢复时在空packet列表调用SetViewport，违反现有前置条件，改为RecordNativeCallback后Clear；并发拒绝已成功，未顺手改viewport业务。本阶段仍等待最终CMD/回归/正常退出。
- 修改前隔离原DLL的Compute/Resize各30预热+120样本及黄金图分析通过；`baseline-runtime/binary-manifest.json`记录二进制身份，不用当前版本冒充before。

## Decision Log

- D079（M10，2026-11-02）：最终83C5同DLL的关键正确性、完整Debug/Player/cook、八项用例、实际Editor严格M0黄金图、真实RenderThread DXR/Compute12帧、9文件恢复和进程0全部通过，严格summary无失败；M10 PASSED。性能按D036，未重跑完整矩阵。原07E8/740E与失败证据保留，初始化异常清理AV不在本修复范围；本轮停止，不进入M11。

- D075（M10，2026-11-01）：本轮只执行M10，按用户关键正确性要求验收；BIND-01..10适用CPU/native/GPU/Debug/GBV、生产回归、单次Editor/M0黄金图、真实DXR/Compute及恢复为门禁，完整性能矩阵不重跑。D036历史阈值/FAIL/限制保留，ownership/Fence/无界增长仍阻塞。
- D076（M10）：沿用现有property ID、Shader变体、RootSignaturePool与M1/M9 owner/Fence；公共layout与backend root mapping分离，Set只在native录制时消费。Artifact格式3/ABI4显式失效旧缓存，并对照真实root blob验证后再发布hydrated map。
- D077（M10）：只对旧CPU shadow setter/默认internal fallback做1024-byte范围门禁，不误禁合法大外部CBV。普通descriptor数组、ALL native visibility下的stage alias及非固定sampler声明显式unsupported，不静默降级。
- D078（M10）：初轮GPU失败中，逐行uint类型、native publication、ResolvedCommandBinding layout type和fullscreen异步IB均为fixture前置问题；必须用实际调用/source和独立GPU证据修fixture，保留RED，不弱化production校验、改期望或宣称零Debug errors即像素正确。

- D074（M9，2026-11-01）：VIEW-01..12 的适用关键正确性、Debug/Player编译、native Debug/GBV、11项生产GBV与最终View/mipgen增量、实际Editor/严格M0黄金图/9文件恢复全部通过，summary无失败；M9 PASSED。性能完整矩阵未运行，原FAIL/阈值按D036保留；原mipgen floor调度与初始化异常清理边界按D073/Known Follow-ups保留。只关闭M9，不开始M10。
- D068（M9，2026-11-01）：本轮用户重新授权实施，当前阶段从已通过 M8 推进到 M9，但不进入 M10。按关键正确性验收，不运行完整性能矩阵；D036 继续有效。
- D069（M9，2026-11-01）：ViewHandle 是资源自身 cache 的借用身份，包含 device、registry index/generation、native version 和 cache index。复用 Registry/M1 descriptor/Fence，不增加第二套资源 owner/全局 registry。默认范围由显式 helper 构造，不在新 ViewDesc 引入 -1/9999 sentinel。
- D070（M9，2026-11-01）：CpuUpload immutable 版本不得被共享 cache 静默重定向。公开 ViewHandle 固定精确 native version，版本不一致拒绝；旧动态 binding 通过同一 converter 创建临时 staging descriptor，复制进既有 M1 recording 后释放 staging，native resource 保留到命令完成，避免永久缓存逐命令版本。
- D071（M9，2026-11-01）：外部 counter 重建后首次同 desc 请求原位刷新 cache entry，ViewHandle 增加 view generation；旧 handle 失效而已经录制的 descriptor/native 保持到 Fence，避免历史 counter 版本无界累积。显式 Upload View 在命令尚未选择其他版本时绑定创建期 snapshot；已选择不同版本时拒绝，不自动跟随 SetData。
- D072（M9，2026-11-01）：旧 selector 必须拒绝跨类型分区/保留主View编号，不能以u16截断；无效 mip 用于 mipgen 未活跃 binding 的历史做法在 caller adapter 修正，不放松新 ViewDesc 或 selector 边界。legacy binding 统一按实际 cached ViewDesc 精确转换状态；热路径handle查找使用cache内部非owning索引。
- D073（M9，2026-11-01）：Mipgen本轮只修合法View绑定。现有 floor dispatch 使128³/32³第二批及小纹理若干尾mip零派发，不修改原算法/采样质量；focused oracle只对实际派发生成的mip验收，其余显式标NOT_NUMERICALLY_VALIDATED，后续独立解决，不宣称完整 mipgen 算法正确。
- 2026-11-01 D061–D066：M8关键正确性门禁、legacy有效用途、独立counter/AS、Readback lease、command-local版本和Constant frame-slot复用；详细依据与取舍见上方M8实施记录。
- D060（M7，2026-11-01）：TEX-01..10与适用功能/Debug/Player/旧资产采样、16轮严格M0黄金图、8实际Editor画面、真实RenderThread 12连续DXR/Compute帧及9文件恢复全部通过；严格汇总验证源/实际DLL与分版本证据。13项纯性能FAIL按D036延期，原冻结门限/失败/环境限制保留。M7 PASSED，本轮停止，不启动M8。

- D059（M7，2026-11-01）：前台/截图证据分层不能放宽。formal-final首轮native=M0、120/120样本/Exit0但前台false，保留transport FAIL；formal-foreground一次激活后截图被其他窗口覆盖，manual FAIL亦保留。最终formal-presented在warmup截图前后实际核对HWND并DwmFlush，按Win32官方规则用成对ALT授权必要的前台请求、不修改系统策略。前两轮native=M0、实际Editor截图已查看；相同修正同步Test/RunRhiEditorBaseline.ps1，AnalyzeRhiPerformance新增字段校验且兼容旧schema，5项控制通过。C++/DLL不变，不因测试脚本重编译生产代码。

- D058（M7，2026-11-01）：BC block数据仅走显式imported subresource layout，旧SetPixelData像素stride为0的路径拒绝；旧CPU CubeMap缺block布局入口，压缩/超上限明确拒绝，不把native BC cube能力冒充旧wrapper支持。32cf旧DLL安全负向RED退出1/errors0，增量GREEN593/60/25及Debug/Player通过。这里只加3行拒绝和对应回归，不改合法普通格式或统一factory。

- D053（M7，2026-11-01）：物理TextureDesc明确extent/layers/mips/sample/format/usage与cube/mutable许可；RHI不接受mip0，Normalize不修正非法值，完整链由显式helper计算。native factory只负责校验/创建，不接管Registry/Fence；分配成功后才替换旧native/views。
- D054（M7，2026-11-01）：source确认旧普通mip0=1、mip>1=full，保留在Adapter；真实array0非法，普通2D旧array0是无效字段而非零层。ImportedPixelData首次upload前接受exact partial chain，验证tight footprint与范围；CubeArray旧wrapper仍1mip，3D/MSAA新native能力不伪装为旧RT View支持。
- D055（M7，2026-11-01）：Attachment/CPU可读/name不属于物理pool key，每lease刷新。旧temp池补完整equal、rehash稳定节点、pending final-frame fence；CPU取消立即归还lease但physical复用延后，CMD测试先断言归还再等待。frame/CPU Fence原子、GPU完成读不写共享缓存；只捕获一次Fence避免持续追逐新submit。
- D056（M7，2026-11-01）：旧CPU写色明确支持常用8-bit UNORM和float32分量，其他格式拒绝，不做隐式gamma；非法坐标/mip/face拒绝且不改像素。修复3D非立方CPU分配/尾mip、单层及全已填数据漏上传与placed offset错误，使用设备footprint。原字节/资产ABI不变。
- D057（M7，2026-11-01）：native初轮MSAA四项FAIL来自合法UNORM .5→127而oracle假定128；按Microsoft 0.6ULP转换范围分析后改G=0精确端点，其余.25/.75仍唯一编码。原FAIL保留，未更改生产转换或增加容差。最终factory Debug/GBV均通过。

- D052（M6，2026-11-01）：SMP-01~10适用门禁、Debug/Player编译、206纯类型、最终native各283/119GPU、旧资产/采样、8项GBV、最终16轮严格M0黄金图、真实RenderThread 12帧DXR/Compute及恢复全部通过。正式比较13项纯性能FAIL按D036延期，原阈值/FAIL/环境限制保留；没有功能或生命周期豁免。M6 PASSED，本轮停止，不启动M7。
- D046（M6，2026-11-01）：保留旧反射Render::SamplerDesc为authoring/serialization适配器，RHI::SamplerDesc成为native/cache唯一真值，ECompareFunc由RHI单一定义并保留0..7原数值。旧API保留历史finite/clamp，新API校验原输入后规范化；None mip明确拒绝，用LOD区间表达限制；Min/Max按FL12_0保证能力，FL11_1可选子集保守拒绝。static/dynamic共用映射，保留固定s2透明黑/s5白/s6 Less黑/s7 aniso16；inactive字段规范化可能引起root-signature缓存cold miss。
- D047（M6，2026-11-01）：sampler heap/cache从D3DDescriptorMgr抽为其直接拥有的D3DSamplerCache，以独立native fixture测试真实实现；不新增全局device owner/逐项退役/驱逐。handle检查cache owner，2048满后仍允许hit但拒绝新增，GPU idle后统一销毁；保留M10裸index迁移边界。
- D048（M6，2026-11-01）：修复长期未重建SamplerSmoke的测试前置条件：独立draw显式NewFrame；shader/资源/缓存使用F盘副本。DDS分析器兼容DirectXTex合法legacy116与DX10 RGBA32F，并校验完整payload/finite；正负控制通过。旧exe入口失败、旧fixture空allocator崩溃、旧分析器只认DX10和首次回归runtime漏拷fixture hlsl均保留原证据，不冒充生产Sampler失败。
- D049（M6，2026-11-01，调查中）：formal-final的3D两轮同为53c9d2…而M0/M5为2b98050b…；1483/270336像素变化，集中模型ROI，不能豁免为噪声。固定8项static有效字段一致，但无效字段规范化改变serialized root bytes；仅对固定palette保留历史native字段，不改canonical desc/cache/general mapper；新增104字段+数组数量+serialized root bytes共106项断言，待A/B结果。没有修改黄金图阈值。
- D050（M6，2026-11-01）：复用M5 StablePath脚本时漏改其硬编码共享runtime，首轮M6正式采样临时覆盖M5 editor-runtime的Editor/DLL/config/cache；已停止父脚本，等待当前子run正常退出，利用M5同哈希acceptance副本、原DXR配置备份和首轮保存的原cache完整恢复，shared-runtime-restoration.json记录5项SHA一致。M5原capture/analysis不改动。M6 runner硬编码路径已改为M6，后续最终证据用formal-abi与abi-runtime，旧formal-final保留中间失败。
- D051（M6，2026-11-01）：D049由25fefea7关闭。固定palette仅恢复旧inactive native字段后，formal-abi/perf-3d-01的native hash恢复2b98050b…，与M0/M5逐字节一致；通用描述/cache/一般映射及有效采样字段未改，未放宽任何阈值。证明该ABI保持修正足以关闭观测差异，不进一步断言驱动内部编译根因。新增106 ABI检查使native Debug/GBV各283项通过，119GPU queries/errors0。
- D050恢复收尾补充：最新M5 accounting-raster-check实际使用52853D Engine/31F03E Editor，已从保留的accounting-runtime按两项精确SHA恢复，最终记录shared-runtime-final-restoration.json；早期98D7/F76恢复步骤仅为历史。配置恢复自M5 DXR原备份，Engine配置与当前同一runner语义一致；Editor备份保留运行后解析的主题路径及1.8333 aspect，不能将重建的启动配置空路径/1.75当作原运行后状态。M5原始capture/分析/运行记录从未覆盖，首轮原cache已整体移回。

- D045（M5，2026-11-01）：D044已由旧98D7 DLL的真实RED（新增断言exit1、native errors0）与最终52853D DLL的GREEN关闭。五项记账增量4/4/64/4/4、59mip读回、native GBV640、RG/Resize GBV及追加3D/M0黄金图通过；完整Debug/Player重建通过。修正仅恢复基类记账顺序，TotalMemSize无生产调用者，格式表/映射/成功上传Native调用不变；保留原16轮正式/12帧DXR证据及原SHA，不重复或改标测量。M5 PASSED，M6未启动，D036继续适用。

- D044（M5，2026-11-01）：最终检查发现M5提前校验跳过GpuResource::UploadImpl，但基类析构无条件减_mem_size；拒绝路径因此失配。恢复四个Texture UploadImpl的原基类记账顺序，再做格式校验（仍早于任何native allocation），不重构全局统计。补负向counter断言，重建并跑最小影响回归后再关闭；原16轮成功路径/颜色/性能证据保留，不冒充新失败路径已验证。

- D043（M5，2026-11-01）：全部适用FMT-01~09、完整Debug/Player编译、CPU/旧资产、native Debug/GBV、8项功能、16轮正式运行/M0黄金图、真实RenderThread的12个连续DXR/Compute帧及恢复通过；预关闭复核发现D044，最终阶段关闭由D045完成。2项descriptor CPU+10项进程内存仍FAIL、冷启动原因未定，按D036延期，不新增正确性豁免；本轮停在M5，M6不启动。

- D039（M5，2026-11-01）：冻结Ailu::RHI/Types的69个typed EPixelFormat，数值不作为资产ABI；100个EALGFormat及50/12个高层枚举的原顺序/名称/存盘值保持。Render/LegacyFormat负责显式typed桥接；30个typeless/plane/R1/packed等native-only值可继续解码与native转换，公共创建明确Unsupported，Unknown单列InvalidFormat。未引入第二资源owner或通用Result框架。
- D040（M5，2026-11-01）：源码已有typed depth resource+隐式DSV/局部SRV switch；新契约要求sampled depth的typeless resource+显式typed DSV/SRV。只在现有创建/视图边界替换映射，typed clear/PSO/资产格式保持；dimension/usage/format不支持在分配前诊断拒绝，保留GPU registry/descriptor/Fence协议。sRGB reinterpretation只允许明确pair和mutable请求，M7/M9前不添加新Desc系统。
- D041（M5，2026-11-01）：FormatInfo仅固定格式事实，真实caps由device CheckFeatureSupport查询；D3DContext持有840项固定缓存并在LoadPipeline后绑定、Destroy完成时清空borrowed device。_sampled/_filterable保守对应SHADER_SAMPLE，_shader_load与UAV_TYPED_LOAD/STORE分开；copy由成功维度支持推导，DX12无独立copy位；可映射不等于硬件支持。
- D042（M5，2026-11-01）：旧GetPixelByteSize遗漏RG8等格式仍被普通Texture2D/cube/3D的CPU allocation/RowPitch及artifact构建使用，不能只迁移imported布局。将byte/channel helper改为LegacyFormat中的metadata薄adapter，保留BC=0、unsupported=0/-1及唯一native-only RGB10A2 typeless=4兼容例外；IsShadowMapFormat不动。冻结旧头独立RED证实RG8=0（期望2），新增4种普通RG8真实上传/读回；先停止尚未完成的首轮正式Editor采样并恢复9文件，重建后使用新目录完成最终矩阵。sRGB可写authoring设置/旧资产语义不机械替换，留M7协调。

- D038（M4，2026-11-01）：功能/ownership门禁、完整Debug、25项矩阵、16轮正式运行/图像、真实DXR/RenderThread及恢复全部通过，M4标记PASSED。12项原冻结性能FAIL与首帧长耗时按既有D036延期，未新增正确性豁免；仅关闭M4，M5未启动。

- D037（M4，2026-11-01）：本轮按用户指令仅实施M4，允许子代理分担packet/pool、Worker ownership和GPU验证，统一集成。保留placement-new/具体析构和现有双级录制；删除无调用Reset，不引入variant/虚命令层。WaitHandle完成包含callable捕获释放，Worker join全批后读取异常；所有list先发布Fence再执行提交回调。D036继续适用，只Debug、profiler ON。

- D036（全局，2026-11-01）：用户明确要求“性能问题不阻塞后续，这个写入文档中，后续阶段也适用，之后统一处理”。本RHI重构计划当前及后续所有Milestone（包括最终收尾）统一执行：性能问题不阻塞阶段验收或推进，之后集中优化/调查，无需逐阶段再次申请延期；仍按要求测量、保留M0冻结阈值、实测PASS/FAIL及环境限制，并汇总Known Follow-ups。CPU/GPU耗时、descriptor CPU和进程RSS/peak/private指标适用；已确认的泄漏、无界生命周期增长、Fence/ownership错误、功能/构建/回归失败仍阻塞。此决定取代D035的性能阻塞和D027/D031仅限单阶段的适用范围；M3功能验收证据齐全，标记PASSED，T3.4关闭，本轮不实施M4。

- D032（M3，2026-11-01）：本次指令启动且只实施M3。先独立验收退役，再移除深拷贝；采用Native `ID3DDestructionNotifier`，回调仅向无Native强引用的Context-owned共享inbox发布精确ID，在submit锁内以保守已提交Fence收集。复用命令池/registry/SDK原有强引用和完成协议，不新增高层析构回调或每次WaitForGpu；不改M2 Barrier语义。设计/覆盖细节见 `state-lifetime-audit.md`。
- D033（M3）：100k长跑用完整Debug Layer，全部LIFE分支再以10k GBV执行；两者均程序/独立分析0，errors=0。100k GBV两轮错误838，Engine内原生对照及后续不链接Engine的独立原生对照均复现，作为仪器/环境限制保留，不声明已定位SDK/驱动根因，也不把长GBV失败改为PASS。真实100k生命周期有界验收没有缩短，所有原始失败保留；无性能门禁豁免。
- D034（M3）：Overlay复用同一Resolve/CommitFinal算法，仅GetOrCreateState读穿基表并复制touched ResourceState；PrepareCommit在GPU执行前预留新node容量，成功Signal后以node transfer/无抛出move提交。Execute/MarkExecuting之后异常停止后续提交，执行中owner保持Native引用；不回滚真实GPU、不隐式WaitForGpu。执行前失败丢弃delta并归还prelude，允许重试。
- D035（M3，2026-11-01，历史检查点，性能阻塞现由D036解除）：所有实现/适用功能、32项Submit CPU比较通过，但根contract F的原冻结比较仍11项FAIL。当时M3保持IN_PROGRESS，T3.4不勾选，不复用D027/D031，不放宽阈值、不进入M4，等待新的明确用户决定。性能超界不等同于已证明的状态表泄漏或全部由M3引入。

- D031（M2，2026-11-01）：用户明确指示“性能问题先留待后续优化，M2 可以标记通过，保留实测失败和遗留问题，更新 progress.md，先不要进入 M3”。M2标记PASSED；原12项性能FAIL、冻结阈值、Resize尾部与Unity环境限制保留至Known Follow-ups。此决定关闭D030所记录的M2性能阻塞，不代表实测性能通过或问题已修复，不自动豁免后续阶段，不启动M3。


- D030（M2，2026-11-01）：功能、Debug/GBV与全部运行/图像证据通过，但原性能比较12项FAIL；不自动复用M1 D027例外，M2维持IN_PROGRESS。新增Empty RSS失败、Resize尾部及Unity环境限制保留，不修改M1已接受延期的范围，也不提前做M3。


- D028（M2）：严格 boundary exact transition，保留 local 宽读兼容；不引入入口状态重定位或 M3 Map/Submit 优化。
- D029（M2）：UAV/Aliasing 是 barrier 合并的硬边界；whole/partial 重叠不可穿越；global UAV 统一按批处理顺序发出。Aliasing 两端 native COM 引用沿现有 `_barrier_resources` Fence 保活。


| ID | 日期 | 决策 | 原因 |
|---|---|---|---|
| D027 | 2026-10-31 | 用户明确指示“可以标记通过，性能我之后再进行优化”；M1标记PASSED，剩余descriptor CPU与进程内存性能指标转为已接受follow-up | 功能/模型/GBV/Debug/运行与图像证据已通过；原性能比较FAIL、阈值、环境限制及未解释内存差异保留。只豁免M1剩余性能门禁，不改写实测数据、不开始M2、不取消后续正确性验证 |
| D025 | 2026-10-31 | 用户要求复测性能且 profiler 保持开启；Debug preset 显式 ON，采样后不再切 OFF 重建 | 取代 D012 的恢复 OFF 要求及 D024 的临时收尾配置；每组运行时关闭统计对照保留，冻结阈值和阶段门禁不变 |
| D026 | 2026-10-31 | 本次 Editor 复测在任务专属 F 盘目录复用固定 executable 路径，逐轮复制独立项目并重置同一 shader seed；仅修改任务产物中的 runner | 每轮新 executable 路径触发 editor.exe 防火墙询问并挡住前台。已核实并点击取消，不授予网络权限；原第三轮失败与中断期间异常退出单独保留，不计有效样本。前两轮通过证据原样复用 |
| D015 | 2026-10-31 | M1 采用 CommandList-local cache 和 allocation-front owner retirement；pending front 可保守阻塞后方已完成空间 | 分配与提交顺序可以相反；显式 CapacityExceeded 比覆盖或隐式 Heap 切换安全 |
| D016 | 2026-10-31 | 主 UI 提前取 GPU handle 以显式 UI recording owner 保护，录制时交给主 CommandList；不引入线程局部 current-command | ImGui secondary SwapBuffers 在返回前等待自己的 Fence，主 reservation 保持至该调用结束及主队列完成；不修改第三方 backend |
| D017 | 2026-10-31 | bindless 更新采用新槽，旧槽保守覆盖释放时所有现存 recording owners 和已提交 Fence；槽持有 native resource 而非上层资源 Ref | Shader 间接索引无法逐 draw 精确枚举；避免全堆扫描和上层资源循环引用 |
| D018 | 2026-10-31 | D017 还必须覆盖原生录制前的 CPU 索引准备期：Context 持有 producer owner，Present/EndFrame packet 将其交给最终原生列表；未执行 packet 在 Stop 时取消 | 生产 Buffer/Texture rename 测试在所有旧原生列表完成后才创建 B，旧整数 payload 仍须保持有效；仅 snapshot native owners 不充分 |
| D019 | 2026-10-31 | 以共享不可变 copy + pending-use count / max submitted Fence 替代 D015 的 local-only cache；每个 owner 保有 use claims，提交/取消逐项归还，无 Lease→Owner 引用环 | Compute 诊断每帧 copy 3→129，descriptor CPU 约 0.04→0.60ms；不放宽冻结门禁。诊断与编译重叠，总帧时间不作归因。只有共享 cache 的完整重测才能关闭 M1 |
| D020 | 2026-10-31 | 池化 command 的默认 recording 存储仅在唯一持有、GPU 已完成且没有 retirement snapshot 引用时复用；外部 alias 或 pending owner 禁止就地复用 | 防止稳定 recording token 被新一轮录制篡改；保留 use-claim vector 容量降低创建/提交成本 |
| D021 | 2026-10-31 | Texture rename 退役后先置 index=-1，再分配新槽 | 满堆新分配可失败，不能保留已退役 index 供析构二次释放；真实 RT 满堆回归通过 |
| D022 | 2026-10-31 | 性能修正复用 owner 的 extracted map node、claim buffer 和唯一持有且 retired 的 reservation 记录 | node.mapped 必须清空避免自引用环；任何外部强 alias 阻止 reservation/owner 复用；扩大/交接 claim storage 确定性模型与最终 direct 四项 GBV 均通过 |
| D023 | 2026-10-31 | 性能修正改为容量不足才 Collect，帧边界仍显式收集，空 Ring 保留 monotonic head/tail 并安全丢弃尾部空隙 | 源码原 Reserve 每次 miss 都 Collect，空 Editor 额外 copy 57→62、wrap 0→13；不能提前使本帧可复用 immutable copy 失效，不能用统计门禁倒逼恢复不安全缓存 |
| D024 | 2026-10-31 | 原性能冻结数值保留，当前不自动放行；其他前台3D应用运行时停止性能/前台重试 | 未修改M0当前RSS也超旧界，实际映射NVIDIA DXCache5GiB；最新Editor焦点失败证据表明样本环境不可比。先恢复OFF并保存证据，不修改其他应用或全局驱动缓存 |


| D001 | 2026-10-31 | 按 16 个顺序 Milestone 拆分，旧 M0–M4 安全前置 | 大规模修改下仍需阶段可回归 |
| D002 | 2026-10-31 | 公共 `Ailu::RHI` 类型平台无关，DX12 映射在后端 | 防止新接口重演 DX12 倾向 |
| D003 | 2026-10-31 | 当前只是静态检查，不声称测试通过 | 缺少执行环境证据 |
| D004 | 2026-10-31 | M0 池键存原始 Desc 并逐字段比较；Hash 只选桶 | 当前创建链直接传 Desc，保守地拒绝不同规格复用，避免本阶段引入新规范化 API |
| D005 | 2026-10-31 | FrameResourceManager 归还推迟到所属 frame slot 的 Fence 等待后 | `NewFrame` 原先在上一帧 GPU 完成前即把 pending free 标为可用；按帧龄强制可用同样不安全 |
| D006 | 2026-10-31 | M0 明确要求的 Release 构建作为阶段专项验证执行 | 仓库默认构建仍使用 `build-debug`，不运行 `build-develop` |
| D007 | 2026-10-31 | 用户明确取消后续修改的 Release 验证门禁 | Release 构建耗时过长；后续只要求 Debug 构建与当前阶段适用测试，已有 Release 结果保留为历史证据 |
| D008 | 2026-10-31 | T0.1 使用最小独立 RG/UAV/Resize fixture；T0.2 追加真实 Fence gate 的池复用用例 | 避免把 TAA UI 模式切换、OIDN shutdown 缺陷混入 RHI 基线；保留原失败，不修改其生产策略 |
| D009 | 2026-10-31 | fixture 同步复制匹配的 `dxcompiler.dll` / `dxil.dll`，资源副本保留 ShaderInterop 相对 include 结构 | 首轮独立运行发现输出目录混用了 DXC 1.7 与 DXIL 1.8；配套 DLL 是可重放 GPU fixture 的运行依赖 |
| D010 | 2026-10-31 | 在现有 Context/CommandBuffer/Descriptor allocator 添加默认关闭的 Debug 聚合统计和只观察 Barrier 的测试开关；不改分配/状态策略 | M0 需区分真实 submit CPU、状态表、Barrier 与 capture 墙钟；小 Ring 容量仅注入独占测试 allocator |
| D011 | 2026-10-31 | `GetThreadName(id)` 使用已有 `s_thread_name_mutex`，与 SetThreadName 的锁一致 | `BASE-07` 在初始化日志路径实测崩溃，读路径可插入 unordered_map 却未持锁；是完成稳定基线的直接阻塞，未扩展修改其他 Utils 行为 |
| D012 | 2026-10-31 | 性能采样临时 `cmake --preset debug -DAILU_ENABLE_ENGINE_PROFILER=ON`，仍仅用 build-debug 构建 | 真实 Editor 的 `--profile-capture` 在 profiler OFF 时拒绝启动；原值 OFF 存于 `remaining/original-profiler-config.txt`。采样二进制需单独保留，完成后必须恢复 OFF 并重新做普通 Debug 验证 |
| D013 | 2026-10-31 | 用三轮实测 `max+(max-min)` 冻结各工作负载阈值；统计关闭对照验证原生图像，不宣称零开销 | Compute/Resize 噪声明显，不能凭空采用固定百分比；固定 Debug/串行/timestamp probe 配置后才能比较 |
| D014 | 2026-10-31 | Descriptor 事件记录完整堆区间和 A/B 录制归属；旧 finding/oracle 与新日志同时保留 | 防止把原始 GPU handle 当 heap index；最后两个恢复 OFF 的 GBV 用例已检查新事件格式 |

## Surprises & Discoveries

- M6旧SamplerSmoke长期未重建，原exe入口不匹配；重建后raster fixture在FrameAllocator::Allocate访问异常。源码确认旧fixture绕过scene frame loop且未调用FrameResourceManager::NewFrame，active_allocator为空；只修测试前置条件，并加隔离资源根，不改生产frame lifecycle。原始失败与日志保留在M6证据根。

### M3 ongoing

- 完整Debug首次在EditorMain链接失败：inline ReadValidationStatistics引用未导出的PendingRetireCount。已把Context统计读取移回Engine DLL并导出既有Context诊断入口，不导出整套tracker；`build-debug-v2.log`及`overlay-final-build.log`完整/target均0。profiler保持ON。

- T3.3首轮build因fixture直接调用私有Close被拒绝，已改用既有Debug FinishValidationRecording，不扩大生产接口；首轮运行在random列表因对committed资源调用有端点AliasingBarrier被debug 528拒绝，已改为合法global null/null Aliasing边界。`overlay-build-01.log`和`overlay-first-state-overlay`原样保留；这两项是测试接缝错误，不作为实现PASS证据。

- 修改前隔离M2二进制 `baseline-base07` 程序/分析均0，最多16活跃资源，末尾10006历史状态。不得把活跃资源池缓存和历史ID泄漏混为一谈。
- 首版 `lifetime-debug-02` 完整100k+LIFE-02/03/04/05通过且errors=0，1k/10k/100k均回落实测resident=2，retired=1000/10000/100000、pending=0；该早期CLI固定内部100k，result.iterations=1，最终fixture已改为显式参数，须用最终版本复验。
- `lifetime-gbv-01/03` 两轮在10k之后同样触发debug 838（Execute时列表未关闭）及设备移除；cleanup随后异常退出，不能计通过。
- `native-control-gbv-01` 在循环中绕过QueueTracker/retire observer/RHI pool，直接Native allocator/list/barriers/Execute/Signal/Wait，也在75392创建附近同样debug 838/232；该进程仍初始化Engine，单凭它不能完全排除初始化影响。原生对照两次同资源Transition合批产生1008 warning，后续fixture已分开发出；warning与838错误分开记录。
- 补充 `NativeStateChurnControl`（EXCLUDE_FROM_ALL，不链接Engine或调用任一RHI类型）：`standalone-native-gbv/result.json`记录created=75449、errors=2、engine_loaded=false、GBV=true、device_removed_hr=0x887A0001；debug日志同样只有838/232，此前每批Close=0且真实Fence完成，最后CSV为75440/4714。当前RTX 5070的该GBV长跑错误可在完全独立于M3的进程复现；根因仍未定位。构建 `standalone-control-build.log` 退出0，诊断运行按实际FAIL/退出1保留，没有崩溃或改写为PASS。
- 独立最终验证拆成100k Debug长跑与10k GBV全部生命周期分支；不把100k GBV改写为PASS。所有失败目录与crash原样保留。首次测试链接失败因对非导出DX12 final方法的静态调用，改由GraphicsContext虚接口调用；生产API未为测试扩大导出。

- `Render/AlgFormat.h` 包含 DXGI 并定义转换；DX12 后端之外不得继承此布局。
- `SamplerDesc` 在 `Texture.h` 而非独立类型文件；Material、DescriptorManager、反射文件受影响。
- `Render::ETextureUsage` 已被 Material 使用，`RHI::ETextureUsage` 应有独立语义，不可全局文本替换。
- `RenderGraph::CreateResource` 也仅靠 Hash 判断同名 Desc 是否变化；已改成字段比较。`Texture.gen.h` 的行号宏因正常 AiluHeadTool 构建自动更新，未手工编辑生成文件。
- `FrameResourceManager::FrameCleanup` 原先按帧龄将活跃条目直接标为可用；移除这条绕开 lease/Fence 的路径。后续 FRAME-POOL 已完成真实 GPU 在途验证。
- 仓库 CMake 根目录没有 `enable_testing()`，`ctest --test-dir F:\AiluEngine\build\debug -C Debug -R RhiResourcePool` 返回 `No tests were found`；当前回归通过直接执行测试程序取得，不能报告为 CTest 通过。
- 默认 `git status`/`git diff --check` 会因 `.git/modules/Engine/Ext/DirectXTex` 读取受限失败；使用 `--ignore-submodules=all` 核对主工作树，未修改 submodule。
- 本机 Windows 10.0.26220.9757、RTX 5070/驱动 617.42、Visual Studio 18 2026、CMake 4.3.2、已安装 SDK 10.0.26100.0、仓库 DXC 1.7.2308.7；尚未确认 Debug Layer/GBV 运行能力。
- Release 测试程序最初缺少 Engine/FBX SDK/DXC 运行 DLL，退出 `-1073741515`；按现有 Test smoke 的 CMake 复制模式补齐后，直接运行通过。错误日志保留。
- `DescriptorPageGrowthSmoke.exe` 最初是 2026-10-25 旧产物，入口点不匹配退出 `-1073741511`；重建目标后，在独立项目副本运行两次，分别启用 Debug Layer 和可选 GBV，均退出 0。GBV 仅证明可启用，此用例没有 shader 工作负载，不能代替后续资源/Barrier 的 GBV 验收。七个可能触及的仓库文件恢复哈希均通过。
- `ToneMappingSmoke` 自建隔离项目并把捕获写入 F 盘：本次 40 个主 DDS 捕获与两个 pre-exposure 捕获传输完成，`AnalyzeToneMappingSmoke.py` 对 40 个主捕获数值分析通过；未做 Editor 交互或三次重复性能测量。
- `TaaGpuAcceptance --rg` 在第一帧触发 ImGui `Platform_CreateWindow` handler 断言，进程手动终止；`OidnGpuRenderGraphSmoke` 初始化后以 `-1073741819` 退出。两者均未提供 RG 基线；不能推断是本次 P0 修改导致。隔离项目与失败日志已保留，受保护工作树文件哈希未变。
- TAA 的源码调用链已确认：旧运行 config `isMultiThreadRender=true` → `ImGUILayer` 构造未启用 Viewports，Win32 初始化未装平台窗口 callbacks → 测试初始化后切为单线程 → `ApplyViewportConfig` 启用 Viewports，首次 `NewFrame` 断言。它不构成新独立 fixture 的启动依赖；未在本次扩大修改 UI。
- OIDN `crash.log` 实际落在 `Application::Finalize` → `D3DContext`/`GpuCommandWorker` 析构 → `CommandGroup::~CommandGroup` → 已 shutdown 的 `CommandPool::DeAlloc`；不是日志中笼统的“初始化后某处崩溃”。新 fixture 在 owner 仍有效时显式 `EndFrame` 排空并等待 GPU；生产 shutdown 缺口留为 M4 验证输入。
- 首次 `RhiValidation` 链接缺 `FrameResourceManager` 导出；补现有类 `AILU_API` 后通过。frame pool fixture 对最终 `D3DContext` 类型直接调用会发生未导出符号链接错误，已改用现有 `GraphicsContext` 虚接口；仅 Device/测试 Queue 使用 backend 内联 accessor。
- `rg-fixture/rg-uav-01` 因 DXC/DXIL 不匹配和资源副本缺 ShaderInterop include 失败，退出 1 且错误信息保留；修正 fixture 依赖后重跑通过。首版分析脚本仅接受 DX10 DDS 头，但 DirectXTex 实际输出 legacy `D3DFMT_A32B32G32R32F=116` 的 128 字节头；核对编码器并补合法头解析后，全像素分析通过，原失败分析另存保留。
- `observations.csv` 的 `frame_wall_ms` 包含 Fence wait、capture 和首帧 PSO 准备开销，只是 fixture 墙钟记录，不能作为 submit CPU / GPU frame time / 常规帧率基准。旧试跑中的 `cpu_ms` 列同样是该墙钟值，不用于性能结论。
- `BASE-02/03` 的首版 observer list 未关闭即归还池，触发 allocator Reset 错误；`base-02-01` / `base-03-01` 失败日志保留。已在 fixture 归还未提交 list 前调用测试 Close 入口；修正后子资源 oracle 与 GPU 提交通过，GenericRead 仅保留可说明的队列缩窄失败。
- `BASE-03` 独立物理状态 oracle：兼容 PixelSRV 首用没有物理 Barrier，queue Commit 却从 GenericRead(2755) 缩为 PixelSRV(128)，下一 List 发出 before=128 而 oracle=2755；同 List GenericRead→PixelSRV→UAV 的对照通过。此项是逻辑 oracle，未将其当作 GPU implicit promotion/decay 验收。
- `BASE-04` 小 Ring 容量 4，在 A 已提交但 Fence 被 gate 阻塞、B 已结束录制未提交时发生旧槽覆盖；`BASE-05` 同条件释放 SRV/UAV 后立即取得相同槽。两项 GPU 读回均从 seed=17 的预期值变成替换数据 117；退出 3，D3D12 Error/Corruption=0，作为 M1 的 EXPECTED_FAIL，不修分配算法。
- `BASE-07` 首轮在初始化 `GetThreadName` 路径访问冲突；补既有锁后，8 线程/160000 次名称查询为 0 失败，固定触及 1/4 个资源的 1k/10k 状态历史基线完成。当前样本显示 10k 历史下 submit/resolve 明显增加，作为 M3 全表复制的测量输入，M0 不优化该算法。
- Compute 性能采样器首轮 2 warmup + 3 sample 通过，CPU/GPU timestamp、实际提交/Barrier/Descriptor/内存已落盘；首帧 PSO 准备约 9.7 秒，必须丢弃预热。该试跑不计正式三轮性能门禁。
- 场景生成器最初以带渲染回调的 Scene 构造路径添加网格，因没有 RenderPipeline owner 而崩溃；改用现有 `Scene(name, false)` CPU 数据构造路径，`scene-fixture-02` 成功保存空场景和 9 cube + 1 light 的 3D 场景。未修改 Scene 生产实现。
- `editor-empty-smoke-01` 在启动前因 Debug 缓存 `AILU_ENABLE_ENGINE_PROFILER=OFF` 被现有 CLI 拒绝，退出 1；这不是 GPU 启动失败。后续临时 ON 的性能采样已完成，最后已恢复 OFF 并重建验证。
- `editor-empty-smoke-02` / `perf-empty-01` 虽采样完成，但没有前台/截图证据，均不计正式性能。Win32 枚举窗口并将调用线程临时 attach 到前台线程后，后续各轮激活、预热期截图均通过；finally 会 detach 并恢复先前焦点。
- Editor 实际仍写回仓库 `Editor/dock_layout.json`，隔离运行时中的同名副本不能改变这个旧路径。8 次正式 Editor 运行均由 finally 用原始备份按哈希恢复；其他 7 个保护文件未变。首次汇总误把“发生过临时变更”视为“未恢复”，失败结果保存在 `performance-summary-failed-workspace-check.json`；修正为验证最终恢复，并在汇总 `restored_mutations` 中保留这 8 次事件。
- 最终 Descriptor 事件 CSV 改为显式 `owner/[begin,end)/epoch/submitted/completed`，避免早期列名将 GPU handle 与 heap index 混用。恢复 OFF 后 BASE-04/05 的 GBV 轮已验证新日志；旧 33 次 finding.json 和原始事件记录保留，行为 oracle 未改变。

## Validation

### M8 最终关键正确性（D061/D067）

- 证据根：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M8/2026-11-01/`；`validation-summary.json` / `delivery-manifest.json`、`final-functional-suite.json`是汇总入口。Windows 11 10.0.26220、RTX5070、driver32.0.16.1742；只Debug、profiler ON，未操作用户后台应用。
- 构建：`cmake --build --preset build-debug --target RhiValidation Player`（build-resize-tests）与最终`cmake --build --preset build-debug`（build-debug-resize-final）均退出0；public/legacy/native测试目标由build-focused-06编译通过。此前失败的01/02/04日志保留，不覆盖。
- 运行：`Test/RunRhiValidation.ps1 -Executable F:/AiluEngine/artifacts/out/test/bin/x64/debug/RhiValidation.exe -OutputDirectory <任务根/fresh-case> -Case <下表case> -Iterations <manifest值> -EnableGBV`；最终一行Resize delta使用独立`delta-dynamic-gbv`。旧六项按`Test/AnalyzeRhiValidation.py <case-dir>`独立分析，全部PASS。
- Editor：`RunRhiEditorBaseline.ps1`从M0 scene-fixture-02启动Baseline3D，warmup/samples各120；`AnalyzeRhiPerformance.py`核验帧/Fence/PSO/有限像素与原始DDS。只作一次功能/黄金回归，不作冻结性能比较通过声明；9文件恢复、退出0，截图已查看。
- 汇总重放：`python Test/SummarizeRhiBuffer.py <M8证据根> F:/AiluEngine/TestArtifacts/RHI_Rebuild/M0/2026-10-31/remaining/perf-3d-01`；校验源码哈希、两版DLL及一行delta、必要覆盖与恢复后PASSED。Python实际位置见各F盘命令/环境记录。

| Gate | 最终证据 | 结果 |
|---|---|---|
| BUF-01 / BUF-06 | native-delivery-{debug,gbv}，GPUOnly VB/IB，非零StartIndex/BaseVertex，Indirect Draw64精确红像素及Dispatch；legacy119 ABI断言 | PASS |
| BUF-02 / BUF-07 | native Uniform1/255/256/257；final-readback-gbv190含prefix/suffix、memory、callback；final-pool-gbv1byte/padding | PASS |
| BUF-03 / BUF-04 | native Raw/Typed/Structured stride4/16/64实际执行，pure/legacy非法组合和格式/范围拒绝 | PASS |
| BUF-05 | native Append8→Consume0及payload集合，生产独立counter/state9值reset、三个合法CopyCounter offset和非法输入拒绝 | PASS |
| BUF-08 | CPU222/119，u64>4GiB只验证desc不分配，size0/溢出/范围/CBV padding检查；非法输入不静默截断 | PASS |
| BUF-09 / BUF-10 | final-pool-gbv39真实Fence94<96、返回完成96；native128、readback并行版本/4096 lease；delta-dynamic49含两次旧native销毁witness和pending Resize | PASS |
| 关键旧回归 | FRAME-POOL12、RG-UAV12、BASE-01四轮、DESC-BINDLESS8、CMD-WORKER8、RESIZE-CHURN8；六个numeric_analysis | PASS |
| 旧渲染结果/恢复 | editor-3d-critical与M0 payload SHA完全一致；实际前台截图、9文件恢复、本任务进程0 | PASS |

### M7 最终验收（D060 / D036）

证据根：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M7/2026-11-01/`；完整汇总 `validation-summary.json`，精确源/binary为 `delivery-manifest.json`，冷启动原始行 `cold-start-observations.json`。

| 层级 | 证据与结果 | 版本 / 边界 |
| --- | --- | --- |
| 编译 | 完整build-debug与显式测试/Player编译均exit0；profiler ON | build-debug-final、build-tests-player-final、build-debug-raw-guard、build-raw-guard-tests；无Release/Player运行 |
| 纯类型 | MSVC/clang各336，无graphics SDK路径独立编译；Format1660、Sampler206及100旧artifact解码回归通过 | Rhi*TypesSmoke.log、types/；不代替GPU |
| Native TEX-01..07 | native-delivery-debug/gbv各269检查、92 GPU subresources、错误0 | 1D/2D/3D、array/cube、mips、depth、usage、MSAA1/2/4/8、copy/resolve/footprint；当前07F31C DLL |
| 生产矩阵 | final-functional-suite.json共13项runtime/analysis0；三新fixture、旧格式、RG/resize/import/framepool/ImGui/bindless/worker/CMD/submit | 32cf ownership/factory代码；不重标为dab DLL |
| 最终CPU增量 | cpu-raw-red-gbv预期exit1/errors0；cpu-raw-green-gbv exit0/analysis0，593检查/60拒绝/25subs/1948bytes | dab同源编译；原final-texture-cpu的590/57版本保留 |
| TEX-08/09/10 | 3轮真实swapchain/relative RG/外部import，1769检查/1709 float4像素；临时池41检查+真实gate/Fence+强碰撞/扩容 | 所有图像/数值与owner断言通过；不是新通用external-state/View API |
| 旧资产/采样 | FORMAT-LEGACY：13artifact+4ordinary/59mips/4depth/5拒绝；legacy-sampler-final：5张Raster、GPU采样、authoring/persistence与clean shutdown PASS | 旧格式序数/磁盘结构不变；最终Sampler使用独立sampler-runtime与当前DLL |
| 黄金图与实际UI | formal-presented 16/16运行/analysis，16实际DDS payload=M0；8Editor截图前后前台true且逐张实际查看 | Empty/3D/Compute/Resize每组3 ON+1 OFF；原formal-final及formal-foreground失败保留 |
| 多线程/DXR | 真RenderThread，DXR→Compute→DXR共12native帧，各组steps=[1,1,1]，finite/nonblank/nonuniform；6显示PNG已查看 | numeric_analysis PASS；Node/Editor exit0、ForcedStop=false；Monte Carlo图不要求逐位黄金 |
| 恢复/清理 | 9保护文件SHA一致，本轮进程0，其他阶段runtime未修改，profiler ON | final-restoration-check、final-runtime-state、foreign-runtime-state与DXR workspace-integrity |
| 性能 | 原冻结比较13项FAIL，按D036延期 | 2 descriptor CPU+1 RG record+10 RSS/peak/private；不是实测性能PASS或已证明泄漏 |

最终source覆盖：32cf7973主实现+dab927ab CPU拒绝；8ad14a75只改验证脚本。delivery-manifest保留production/harness分别的版本，原dab manifest另存。严格汇总器拒绝旧57拒绝覆盖冒充最终60、拒绝截图一次激活冒充截图时前台，也拒绝把缺失或非性能失败当D036豁免。

### M6 最终验收（D052 / D036）

最终依据为validation-summary.json、abi-runtime/binary-manifest.json、abi-native-debug/、abi-native-gbv/、abi-legacy-sampler/、formal-abi/、editor-runtime/dxr-state-session/和final-restoration-check.json。以下早期失败/中间结果保留时间链，不替代最终二进制证据。

- 最终Engine SHA256：`D2ACB6F561A258D6C8047B682EB35507337C76BE02F5E2100F57F5A74AFA169C`，16轮最终正式运行及DXR记录均精确匹配；源代码为32ad7fd9 + 25fefea7。初轮8项功能仍保留其D228 DLL标识，未重标为最终DLL。
- `abi-legacy-sampler/analysis.json`与abi-legacy-analysis.log：最终DLL再次通过六组compute颜色、五个4x4 raster DDS/PNG、材质/纹理旧字段序列化和缺字段默认值、继承/instance/覆写、Camera bias及clean shutdown，退出0。
- `formal-abi/formal-performance-suite.json`：16/16 runtime/analysis=0；Empty/3D各120预热+120采样，Compute/Resize各30预热+120采样，各组3ON+1运行时NoStatistics。全部native黄金图与M0逐字节相同，8次前台/截图检查通过，最终Empty/3D显示已实际复核。首轮最终3D A/B先于其余矩阵执行并原样复用，不把顺序样本当随机A/B。
- `formal-abi/performance-comparison.json/.csv`：原比较退出1，13项FAIL全部为性能：Empty/3D descriptor CPU为0.12690/0.13995ms，上界0.08825/0.09000；3D RG record为1.44330001ms，上界1.43824995；另10项RSS/peak/private超界。总CPU/GPU queue等其余冻结项未新增FAIL。按D036统一延期，不修改阈值、不宣称性能实测通过。
- `editor-runtime/dxr-state-session/numeric_analysis.json`：真实RenderThread、9 mesh/11实体，DXR→Compute→DXR各4帧，共12个原生浮点帧finite/nonblank，每组engine_frame steps=[1,1,1]；六个DebugGI/FinalBlit PNG已逐一复核。Node/Editor退出0、无强停，设置/相机与12项source/runtime恢复。随机采样图不作逐位golden，不宣称新增全场景PCF画质/斜向aniso/FSR/DLSS或Player运行验收。
- `final-restoration-check.json`九文件精确哈希一致；final-runtime-state.json无本次遗留进程，final-profiler-state.txt为ON。M5共享工作runtime恢复以shared-runtime-final-restoration.json为准（52853D/31F03E及原配置备份/原cache），其历史capture/分析不改。Unity进程在采样前后存在，未操作用户应用；无逐帧外部GPU竞争记录，不将内存差异归因为本次改动或驱动。

| SMP | 最终覆盖 |
|---|---|
| 01/02 | 8种min/mag/mip原生及实际GPU，aniso1/4/16映射/中心采样；不等同斜向画质 |
| 03/04 | Less/LessEqual/Greater独立PCF/ReverseZ数值，5种寻址及U/V越界、static三色和dynamic边界 |
| 05/06 | LOD/bias/finite/非法输入拒绝，8种fixed static/dynamic parity与104字段+数量+root bytes精确ABI |
| 07/08 | 强制Hash冲突/完整Equal、8000次并发访问、owner拒绝；真实未完成gate下填满2048/拒绝新增/旧采样读回 |
| 09/10 | 最终旧资产/六组compute/五帧raster、16轮严格M0黄金图；actual CreateSampler参数dump与Debug/GBV errors0 |

以下为实施过程的原始记录：

- `build-types.log` / `types-msvc.log`：`cmake --build --preset build-debug --target RhiSamplerTypesSmoke`及运行退出0；206 checks/0 failures，公共头未引入Windows/DXGI/D3D12。
- `build-debug-01.log`：完整`cmake --build --preset build-debug`退出0；Profiler ON。Player为EXCLUDE_FROM_ALL，其单独Debug构建也已通过，见build-legacy-player.log。
- `native-final-debug/`、`native-final-gbv/`：最终并发补充版本各177 checks/119 GPU queries/0 failures/0 debug errors；真实gate未完成时填满2048、overflow拒绝，再解锁Fence读回原采样，static/dynamic parity与独立PCF/LOD/filter oracle通过。初版native-debug/native-gbv各176项证据保留，不重标。
- `legacy-sampler/`是保留的原始退出-1073741819失败；compute采样已完成，raster录制前缺active allocator，后由下方fresh复测关闭；不重标旧目录。
- `build-legacy-player.log`、`legacy-sampler-framefix/`与`legacy-sampler-analysis-fixed.log`：Player Debug、fresh SamplerSmoke及独立图像分析均退出0；六组compute颜色、五个4x4 raster DDS/PNG、旧资产roundtrip/缺字段默认值、Material继承/instance/覆写、Camera bias和clean shutdown通过。`analysis-controls/results.json`包含真实legacy116/synthetic DX10等价正向，以及NaN/截断/错格式拒绝；原失败保留，D048关闭。
- `types-clang-syntax.log`：clang22独立语法检查通过，只提供VC STL/clang builtin/UCRT C runtime搜索路径，未提供Windows graphics SDK头目录；没有宣称真实Linux编译。
- 首轮`final-legacy-gpu-gbv`runtime/analysis均0；随后`final-rg-uav-gbv`因acceptance-runtime漏拷RhiValidation.hlsl编译fixture失败，native errors0。补齐两个现有hlsl后在`verified-*`fresh目录继续其余七项；原final-functional-suite.json保留失败，不覆盖。
- `verified-functional-suite.json`：其余7/7 GBV runtime/analysis均0；加首轮已通过的FORMAT-LEGACY，共8/8适用回归通过、native errors0。RG-UAV/Resize/RG-Import各12轮、ImGui/secondary windows、Bindless1000、Worker16与BASE01提交6轮覆盖现有生产路径。`analysis-controls/full-analyzer-controls.json`的有限颜色篡改、shutdown缺失、GPU错误三种负控全部正确拒绝。
- 正式采样`run-formal.ps1`执行中：Empty组4/4（3ON+1运行时NoStatistics）已通过运行/图像分析，native黄金图均与M0哈希一致；桌面Empty截图已复核。3D/Compute/Resize及最终阈值比较尚未完成，不预填通过。当前证据由formal-final/formal-performance-suite.json逐轮落盘，可按脚本续跑而不覆盖已完成样本。
- 上条首轮formal已停止：3D01/02有可重复native黄金图差异，pre-abi-image-diff.json保留量化，截图与M5已实际对照但不能代替严格native门禁。formal-final为32ad7fd9中间证据；修正后改用formal-abi，不覆盖/重标旧样本。重建日志build-static-abi-debug.log、build-static-abi-tests.log；单轮3D恢复M0前不继续正式矩阵。
- `abi-native-debug/`、`abi-native-gbv/`：25fefea7各283 checks/119 GPU queries/0 errors；8个旧static的104字段+数量+root bytes均一致。完整Debug/Player与定向smoke构建通过。
- `abi-3d-analysis.log`：最终ABI单轮3D运行、前台、120预热+120采样与数值分析通过，M0_GOLDEN_MATCH=True；该轮保留为最终formal-abi/perf-3d-01，不重复采样。后续最终矩阵由run-formal-abi.ps1续跑，原formal-final不用于最终比较。旧8项功能来自32ad7fd9同一ownership/cache实现；ABI修正仅固定static序列化，最终binary另做283检查/旧smoke/正式黄金图/DXR针对性复核，保持证据链和原SHA，不重标旧数据。
- 最终formal-abi：Empty组4/4、3D统计ON三轮已通过运行/分析且严格M0 hash一致；最终25fefea7桌面3D截图已与M5复核。3D NoStatistics及Compute/Resize仍执行中，暂不预填最终性能比较。

### M5 最终验收（D045 / D036）

- D044最终交付：build-debug-accounting.log及build-tests-accounting.log均exit0；accounting-red在原98D7 DLL上复现缺失基类记账，accounting-green在52853D DLL上通过5项独立增量及59mip/4depth/5reject。accounting-native-gbv 640检查通过，accounting-functional-suite两项RG/Resize GBV通过；accounting-raster-check为追加120样本3D运行，黄金payload逐字节等于原正式/M0、前台截图/恢复通过。6项分析器控制均预期exit1。此后只改文档，无生产逻辑变化。
- 验证链：16轮正式测量与12帧DXR保留98D7DE750B0430AA2DA5E84851EE9D6019E17FBC6774595E6248775090997F4D；最终交付为52853D52F29DD02328433D5FF5CB2916820EAD192CCEF30A4850591ED516E480。ab0e45ab相对f79a8a95仅移动四次基类记账及补测试；成功路径GPU操作/格式/caps表无改动，原测量可继续评估格式迁移，追加复核不冒充重新完成16轮性能。

- 最终汇总validation-summary.json：FMT-01~09均PASS；正式16轮（12统计开+4统计关）runtime/analysis全0，3120行原始帧native errors=0，统计开启行packet_live=0；四组黄金payload全部逐字节等于M0，8轮Editor前台/截图均True。代表Empty/3D及DXR debug/present已实际查看，见visual-review.json；不把Monte Carlo帧当作逐字节golden。
- DXR/线程：editor-runtime/dxr-state-session/numeric_analysis.json PASS；真实RenderThread存在，DXR→Compute→DXR各4个native帧，三组engine_frame_steps均[1,1,1]，像素finite/nonblank；Node/Editor均exit0、无强制终止，设置/相机与12项source/runtime备份恢复。
- 最终恢复final-restoration-check.json九项Hash一致；final-runtime-state.json无本次残留进程。原正式Editor/DXR与acceptance-runtime的Engine SHA256为98D7DE750B0430AA2DA5E84851EE9D6019E17FBC6774595E6248775090997F4D；最终交付另见上述D044验证链。
- 性能formal-final/performance-comparison.json/.csv仍FAIL 12：Empty/3D descriptor CPU三轮p50中位数0.12815/0.13625ms（原上界0.08825/0.09000），另10项进程RSS/peak/private超界；四组总CPU/GPU queue及Compute/Resize descriptor CPU通过。原界不改，D036延期。
- 冷启动cold-start-observations.json保留8轮Editor首行；最大warmup CPU/native-record为74.952/62.955s。native包含PSO等待，首帧细profile未留存，cache/driver状态未受控，原因未定；不以剔除warmup声称冷启动已解决。Unity在采样前后存在，未作逐帧竞争负载或随机化A/B归因。
- 验证边界：Windows SDK10.0.26100.0/v145/RTX5070；profiler ON。FSR、Streamline、OIDN_GPU均OFF/Not Configured；Player仅Debug编译，不声称Player运行或打包验收；无真Linux运行/第二vendor实机。历史Type/Material allocator警告保留，不将bounded缓存或本次通过写成全引擎无泄漏。

以下为M5执行过程记录；标明中间版的结果不替代上述最终证据。

- 最终源码验证：build-debug-metadata.log完整Debug、build-tests-metadata.log的RhiLegacyFormatSmoke/RhiFormatDx12Smoke/RhiValidation/Player均exit0。legacy-cpu-metadata.log新增69typed metadata、30native-only及2invalid通过；native-final-debug/gbv各640检查通过。final-functional-suite.json八项GBV runtime/analysis全0；其中final-legacy-gpu-gbv为4普通RG8+13artifact、59mip、4depth、5reject，native错误0；final-rg-uav/resize/import各12轮通过，ImGui/Bindless/Worker/BASE01提交通过。inventory-delivery为最终盘点；analysis-controls-final四种缺失/错误篡改全部得到预期exit1。正式采样将写formal-final，不复用中止的formal目录。
- D042补充：metadata-red/冻结b412ed0b旧头独立编译通过，实际运行exit1并输出RG8 bytes=0 expected=2；这是修复前RED，不是DX12测试失败。D042前8项GBV运行/分析全部通过，但最终阶段验收将以新普通RG8覆盖的final-*矩阵为准。formal/perf-empty-01为主动停止的中间采样，缺少profile.csv/非PASS不可计入正式结果；intermediate-formal-stop.json记录原因，其workspace-integrity九项均Restored=true。
- 证据根：F:/AiluEngine/TestArtifacts/RHI_Rebuild/M5/2026-11-01/，Windows/RTX5070/Debug/profiler ON；环境gpu-environment.json、process-environment-before.json。
- 构建：`cmake --build --preset build-debug` 首轮和最终均exit0（build-debug-01/final.log）；格式测试用同preset加--target RhiFormatTypesSmoke RhiLegacyFormatSmoke RhiFormatDx12Smoke RhiValidation，最终exit0。Texture.gen.h由正常生成器更新行号宏，无字段/ABI手工改动。
- FMT-02/03/05/08：types-msvc.log与types-smoke/，MSVC/clang各1660 checks、0失败；clang单头-H及-nostdinc/-nostdinc++只提供VC STL/clang builtin路径通过，无DXGI/D3D12/Windows SDK头。非Windows API预处理分支通过，未宣称真Linux工具链。
- FMT-01/06：legacy-cpu-02.log，162个原ordinal静态断言、69双向/30Unsupported/Unknown Invalid、高层50/12预设和48组颜色空间/storage、100个手工旧v3 artifact经真实decoder及逐字节roundtrip通过。首轮隔离CPU目录遗漏WinPixEventRuntime依赖导致进程未进入main（空legacy-cpu.log），补齐并修正CMake复制后通过；不是生产格式失败。
- FMT-01/03/04/05/07：native-debug/result.json与native-gbv/result.json各PASS 640 checks，284原生能力独立oracle行、20个明确不支持维度、4depth实际资源/DSV/depth-stencil SRV、RGBA8/RGBA16F clear-copy-Fence读回32像素，Debug Error/Corruption=0。完整69项元数据与9通道映射见native-*/format-table.csv；设备结果见format-capabilities.csv；不以映射成功替代设备支持。
- FMT-05/06生产路径：legacy-gpu-debug/result.json及numeric_analysis.json通过，13次artifact→CreateTextureFromArtifact→生产Upload→Fence→原字节oracle，55个mip（BC包含5x7/2x3尾部）、4depth生产DSV、5项非法创建分配前拒绝、正常上传恢复；native错误0。5条生产LOG_ERROR为预期负向诊断；不是DX12错误。GBV及正式回归仍在执行。

### M3 / T3.1–T3.2

证据根 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M3/2026-11-01/`，所有GPU运行串行，无构建重叠。

- `lifetime-final-build.log`：`cmake --build --preset build-debug --target RhiValidation`退出0；首轮链接失败与早期build日志原样保留。尚非最终完整Debug构建。
- `baseline-base07`：原M2 binary，`RunRhiValidation.ps1 -Case BASE-07 -Iterations 10000`及AnalyzeRhiValidation.py均0，末尾10006 entries。
- `lifetime-final-debug`：`-Case STATE-LIFETIME -Iterations 100000`；runtime/AnalyzeRhiStateLifetime.py均0，20项分支检查，1k/10k/100k均state_entries=resident=2、pending=0，累计retired=1000/10000/100000。
- `lifetime-final-gbv`：相同case `-Iterations 10000 -EnableGBV`，runtime/独立分析0，19项分支检查。包括真实gate的延迟提交/inflight/cancel、旧新Native/同ptr重包装、零ID拒绝无状态污染、独立Collect fence模型、owner退出后迟到通知、真实COPY queue阻塞与64-u32读回、4次pending readback/resize全像素验证。两轮errors=0；fixture断言和独立数值分析分开保存。
- 失败GBV：`lifetime-gbv-01/03`、`native-control-gbv-01`，见Surprises/D033；未作为有效PASS样本。
- 独立退役runtime与SHA256清单：`lifetime-runtime/binary-manifest.json`。`lifetime-regression-state-correctness`为22项ST/38 subresource Transition检查，`lifetime-regression-base-01`为合批/分批/COPY queue真实64-u32 payload；均GBV、runtime/独立分析0、errors=0。protected files哈希保持不变。退役独立验收通过，checkpoint A后进入T3.3。

### M3 / T3.3–T3.4 ongoing

- checkpoint A=`507ec1b1`；Overlay生产路径已移除full-copy及第二次逐List全局Commit，保留旧copy仅供测试差分。新增预执行容量准备、成功Fence后无分配merge及执行失败后的queue stop/pinned owner协议。
- `overlay-v3-state-overlay`：133组差分、1800个三档微基准样本、两线程64次真实提交，runtime/分析0。`overlay-v3-state-submit-failure`为执行前拒绝且重试成功、执行后无Fence停止/保活、显式drain后64-u32实际GPU读回，runtime/分析0；`overlay-v3-state-correctness`为22项ST及独立Barrier oracle+Overlay差分，runtime/分析0。
- 最终fixture微基准补齐4/16/1k/10k四档 × touched 1/4 × 3轮 × 100正式样本（每组10预热）；`final-overlay-debug`、`final-overlay-gbv`均runtime/独立分析0，每轮133组差分、2400 timing样本、64次真实并发请求。GBV微基准只作功能/诊断，正式CPU比较用非GBV数据。
- `final-submit-failure-gbv`的执行前后故障协议及真实64-u32数据通过，errors=0。最终20项串行矩阵执行中：`run-final-functional.ps1`、`final-functional-suite.json`；不得将尚未完成的条目标PASS。`final-runtime/binary-manifest.json`保存实际Engine/Editor/fixture版本。
- 根contract F仍要求全部适用性能门禁；将跑原4×(3 ON+1 OFF)正式矩阵，保留M0原冻结比较。新增Submit p95和BASE-07边界只从已存在M0三轮噪声导出并在M3正式采样前保存，不凭空宣布百分比PASS，不自动沿用M1/M2例外。
- 最终20项全部完成，`final-functional-suite.json`中runtime/analysis均0，GBV适用条目errors=0。36帧RG-UAV/RG-IMPORT/Resize全像素通过；Descriptor/Ring/Bindless、64次实际worker Stop、ImGui三轮/secondary windows、4轮FramePool Fence均通过。三轮BASE-07末尾固定4 touched、6 entries、unique_touched=4、new_states=0、pending=0；`base07-performance-comparison.json`对M0的Submit/Resolve p50/p95共16项全部通过。
- `analysis-controls.json`：注入多1个历史状态/错误overlay cardinality均被独立分析器拒绝（1）；`submit-oracle/expected-pass.json`用原M0输入通过，注入1000ms Submit后拒绝（1）。这些是标明的合成oracle副本，不作真实M3性能样本。
- 非GBV微基准三轮p50中位数：16状态/touched1 full=0.01570ms→overlay=0.00735ms；1k/touched4 0.51490→0.02010ms；10k/touched4 5.24455→0.02165ms。额外4状态/全部4 touched的极小表 full=0.01635→overlay=0.01880ms，额外约2.45us来自overlay读穿/Prepare查找与node合并的固定元数据工作；不宣称所有负载均更快，也不以该微基准冒充场景收益。BASE-07全部M0界通过；正式4场景结果见下方最终记录。
- 正式性能中途记录：首轮程序退出0、native golden匹配，但Foreground/Screenshot=false，分析FAIL；完整保留至 `failed-formal-empty01-foreground/`。旧阻挡HWND已销毁，无法追认窗口标题；复核时当前前台为Windows Update通知横幅，`foreground-notification-elements.json`记录其内容。只调用明确的DismissButton收起横幅，未更改更新安排或重启；`notification-dismiss.json`记录。重放同协议，后续有效样本保存到 `formal/`，首轮无效数据不混入三轮中位数。
- `formal-suite-v2.log` / `formal/formal-performance-suite.json`持续记录正式16轮进度。已查看有效Empty/3D桌面图与M0：SceneView网格、九个Cube、天空、材质与native golden一致；3D Workspace栏空白仍属此前M1已保留的startup/widget-cache差异，没有修改UI源码，也不声明全Editor交互已验收。
- DXR准备期协议为 `run-dxr-multithread.ps1` + `dxr-state-acceptance.mjs`；约束全部性能采样结束后才启动。真实线程名验证RenderThread、配置启用graphics jobs，准确选择RayTrace GI DXR/Compute的第4号输出 `RayTraceGI_PathTraceRaw`；12帧linear DDS、Debug GI/FinalBlit PNG及状态恢复分层验收。session位于实际exe旁 `editor-runtime/dxr-state-session/`；后续实际执行结果见下方最终记录。

### M3 / T3.4 最终运行与门禁结果

- 实现提交：退役A=`507ec1b1`，Overlay B=`418fbeb9`；完整 `cmake --build --preset build-debug` 的最终记录 `build-debug-final.log`退出0。`final-runtime/binary-manifest.json`与本次实际DXR Engine SHA256一致，生产代码在正式采样前已冻结；之后仅补分析器/文档，没有重新构建打断采样。
- 正式协议：`run-formal.ps1`/`formal-suite-v2.log`，Empty/3D各120预热+120样本，Compute/Resize各30预热+120样本、seed17、65pass；各3轮ON+1轮运行时OFF，共16轮、1920正式样本，全部runtime/逐轮analysis=0。8轮Editor前台与预热期截图通过；4组native golden逐字节匹配M0，PSO预热检查/错误检查/统计关闭空字段/每轮9文件恢复通过。原无效前台轮独立保留，不进入三轮中位数。
- `submit-baseline.json`在正式采样前从M0原数据冻结；`CompareRhiSubmission.py`退出0，`submit-performance-comparison.json/.csv`的32项Submit/Resolve p50/p95全部PASS。BASE-07的16项亦包含其中，真实历史10k后固定4 touched只保留6 states、new=0、pending=0。

下表是三轮各自p50/p95的中位数，单位ms。Queue elapsed含idle；这些是同协议Debug serialized数据，不是普通异步FPS或GPU busy收益。

| 场景 | Submit p50 M0→M3 | Submit p95 M0→M3 | M3总CPU p50 | M3 GPU queue p50 | M3 descriptor CPU p50 / 原界 |
|---|---:|---:|---:|---:|---:|
| Empty | 4.31520→2.62695 | 4.480855→2.775995 | 13.34500 | 13.556464 | 0.12385 / 0.08825 FAIL |
| 3D | 4.48865→2.74725 | 4.976745→2.912240 | 15.09500 | 15.296752 | 0.13745 / 0.09000 FAIL |
| Compute 65pass | 7.57710→5.35785 | 9.031345→5.506140 | 17.20410 | 17.336928 | 0.04685 / 0.05130 PASS |
| Resize 65pass | 14.74025→5.39695 | 17.681220→5.594110 | 19.25780 | 19.393280 | 0.04670 / 0.05320 PASS |

- 原完整比较：`CompareRhiPerformance.py <M0 remaining/performance-summary.json> <M3 formal>`退出1，`formal/performance-comparison.json/.csv`保留11项FAIL：上述2项descriptor CPU；Empty的process peak RSS；3D的RSS/peak；Compute与Resize各自RSS/peak/private commit，共9项内存。四组总CPU/GPU queue、Submit/Resolve等其余原scope通过。完整数值不改写、不以局部Submit PASS代替全局PASS。
- 实际Editor DXR/多线程：全性能采样结束后运行 `run-dxr-multithread.ps1`，退出0；`editor-runtime/dxr-state-session/run-summary.json`的NodeExit/EditorExit=0、ForcedStop=false、RenderThread=true。原生线程名记录确认真实RenderThread，配置启用graphics jobs；九个真实mesh，DXR→Compute→DXR三种模式均准确选中对应pass/resource。`AnalyzeRhiDxrState.py`退出0：12帧RGBA32F finite/nonblank，三组engine frame steps均[1,1,1]、每组4个不同payload，另6张Debug GI/FinalBlit PNG完整。手工查看三个Debug GI及return FinalBlit，九Cube/天空/阴影连续一致；Monte Carlo图不作bitwise golden，也不宣称该轮做过DXR GBV/PIX。
- DXR状态恢复：original/restored settings逐字段一致、camera控制字段未变，12/12文件恢复通过。`negative-dxr`在副本注入全黑一帧后被独立分析器拒绝（退出1），`analysis-controls.json`记录；不把capture transport完成当作图像通过。
- 最终 `final-restoration-check.json`：9个源配置/布局/日志/材质文件的hash逐字节等于测试前快照；`final-profiler-state.txt`为ON；`final-runtime-state.json`无遗留Editor/RhiValidation/NativeControl进程。未运行Release、未进入M4。
- 环境：`performance-environment-before/after.json`无Unity/Editor/RhiValidation残留，RTX5070/driver617.42一致，GPU抽查before=0%、after=5%；不是逐帧后台负载记录或随机化A/B。未在本轮新增同机M0内存控制，不能将RSS/private差异全部归因于状态表、M3或驱动缓存。FSR/Streamline/OIDN/PIX/RenderDoc实际SDK路径本轮Not Tested；外部完成协议由LIFE-05真实COPY queue+独立Fence覆盖，不冒充SDK验收。

### M3 用户验收关闭与全局性能延期（D036）

- 用户要求性能问题不阻塞后续，后续阶段同样适用，之后统一处理。README全局规则、contract F和当前M3验收记录已同步；原完整性能比较仍为11项FAIL，阈值、数值及原始产物均未更改。
- M3实现及适用功能/Debug/Submit/实际DXR与恢复证据已齐全，按D036关闭T3.4、标记PASSED；下一阶段M4保持TODO，本轮未读取或实施M4。
- 本次仅修改四份计划文档，验证文档状态、规则优先级、性能待办和恢复入口的一致性，并执行 `git diff --ignore-submodules=all --check`。无源码或配置变更，沿用 `4c370dc3` 已记录的构建/运行证据，不重复编译、GPU或性能测试，不改F盘实测产物。

### M2 实测检查点（2026-10-31–2026-11-01；D031前阶段状态为IN_PROGRESS）

证据根目录：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M2/2026-10-31/`。代码检查点 `5d5353ab`；起点 `e8c5d266`。跨午夜沿用启动目录，不覆盖M0/M1。

- RED：生产行为修改前 `red-state-01` 退出1、Debug errors=0。ST01/02 before=128、独立actual=2755；ST09-resource/global顺序均失败。首轮RED构建因已有backend方法非DLL导出失败；补resource UAV/Aliasing方法AILU_API，global沿虚接口，`red-build-v2.log`通过。
- Debug：`cmake --build --preset build-debug` 退出0（`build-debug.log`）；最小目标 `--target RhiValidation` 的最终 `final-state-build.log` 亦通过。未执行Release、未切profiler OFF。最终仅160列换行，不改变测试编译token。
- 最终状态矩阵：`RunRhiValidation.ps1 -Case STATE-CORRECTNESS -Iterations 1 -EnableGBV` → `final-state-gbv`；`AnalyzeRhiStateCorrectness.py <dir>`。runtime/analysis均0，22项检查、38条transition-subresource记录，Debug Layer/GBV errors=0。含同/跨List真实before、四种Queue/Local子资源组合、未访问mip保持、依赖UAV dispatch的64 word独立读回、真实Append Counter独立StateId、跨Resize新ID/在途读回、合/拆Submit、UAV/Aliasing顺序、空/越界/重复require、固定Upload heap、AS实际创建态。AS测试不冒充完整DXR dispatch场景验收。
- 失败保留：`green-state-01/02` 最初错误地预期多mip总发ALL barrier；实际合法发4条逐subresource，physical before/commit无误。修正测试粒度后通过，未修改生产粒度凑测试。`green-state-03`的20项检查先通过，再补固定Heap/AS为最终22项。
- 独立分析器负对照：`analysis-negative-control` 保留matches=1但注入错误before，分析退出1并指明ST01/02错误；`expected-rejection.json`符合预期，原最终ST证据未改。
- 六组GBV回归：`regression-suite.json` 的BASE-02、BASE-03、RG-UAV、RG-IMPORT、RESIZE-CHURN、DESC-RING runtime/analysis全部0；BASE-03已是PASS而非EXPECTED_FAIL。三组RG各12帧，共36帧全像素最大误差0；Resize覆盖63×33/127×65。Descriptor受控容量耗尽是测试预期，不是性能运行overflow。
- 正式性能：`pwsh -NoProfile -File <root>/run-formal.ps1`；Empty/3D各120预热+120样本，Compute/Resize各30预热+120样本、seed17、65pass；每组3 ON+1运行时OFF，共16轮，串行、无构建重叠。`formal/formal-performance-suite.json`全部runtime/analysis=0；8轮Editor前台和预热第61帧截图通过，4组native golden逐字节匹配M0，PSO采样期稳定，无D3D12/ASSERT错误。人工查看Empty/3D与M1桌面图，网格/材质/立方体一致；不是全部Editor交互验收或普通异步FPS结论。
- 二进制/协议：`source-runtime/binary-manifest.json`；复用M1同一初始shader cache seed，固定M2独立Editor runtime路径；各轮具体CLI见command.txt/run-summary。默认Profiler编译ON，关闭统计仅用运行时选项。

下表为三轮p50的中位数，单位ms。GPU queue包含idle，不是GPU busy；CPU scope不能相加。

| 场景 | CPU frame | GPU queue | descriptor CPU | 原descriptor上界 | descriptor判定 |
|---|---:|---:|---:|---:|---|
| Empty | 16.37720 | 16.684064 | 0.12700 | 0.08825 | FAIL |
| 3D | 17.97165 | 18.271536 | 0.13825 | 0.09000 | FAIL |
| Compute 65pass | 21.83770 | 22.033696 | 0.04720 | 0.05130 | PASS |
| Resize 65pass | 33.96465 | 34.350272 | 0.04720 | 0.05320 | PASS |

- 原冻结比较：`Test/CompareRhiPerformance.py <M0 remaining/performance-summary.json> <root>/formal`退出1，`formal/performance-comparison.json/.csv`为FAIL：2项Editor descriptor CPU、10项进程RSS/peak/private commit，共12项。四组总CPU/GPU queue和Compute/Resize descriptor CPU通过。没有改阈值/重设基线，没有沿用D027为M2放行；M1是9项内存失败，本次新增Empty working-set超界也保留，不能只归于环境。
- Barrier对照：`stage-metrics.json` 中M0/M1/M2每帧Transition中位数均为74/86/5/5，UAV均2/2/64/64，典型场景增量0。ST01/02修复各新增1条宽读→首次窄读boundary，确保局部链入口真实一致；未强制所有RequireState发barrier。
- Resize尾部调查：GPU queue p95三轮中位数M1=44.16409ms，M2=49.04505ms；单轮max的三轮中位数48.98406→53.61482ms，整体最差62.02269ms。`resize-tail-analysis.json`保留两阶段每轮8个最慢帧；M2最差帧CPU=61.41890ms、submit=22.89130ms、queue resolve=18.00570ms，仍5 Transition/64 UAV，history到329项（全程末尾359）。长队列时间伴随CPU/submit长帧，不能据此证明GPU busy变慢；也不能仅因barrier数量相同就宣布无回退。现有全表复制/历史条目增长未改（M3），本阶段未做随机化A/B/逐Pass GPU计时，根因及可比性未解决，保留后续调查。
- 环境限制更正：宿主记录 `performance-environment-before/after.json` 显示3个Unity进程在测试前后均存在（11:51/11:55启动，早于本阶段），GPU时点抽查4%/5%。此前临时“未检测到Unity”来自受限进程视图，已撤回；以保存的宿主记录为准。没有逐帧记录Unity负载，不声称完全隔离，不操作用户Unity，也不为凑过线反复重跑。
- 收尾：`final-restoration-check.json` PASS，9文件相对首轮精确备份哈希全部相等；最终ST+六组回归+16性能共23轮恢复记录全部通过。`performance-environment-after.json` profiler=ON，Editor/RhiValidation无遗留进程。Type/Material既有Allocator警告保留，不宣称全引擎无泄漏。

### M2 用户验收关闭（D031，2026-11-01）

- 用户在获知原性能12项FAIL和Resize尾部/环境限制后，明确同意M2标记通过，性能留待后续优化。本阶段以功能通过、剩余性能问题接受延期的方式关闭；原数值、失败判定和门限不改。
- 关闭前只读复核：`final-state-gbv/numeric_analysis.json`为PASS/22项；`formal/formal-performance-suite.json`16轮runtime/analysis均0；`final-restoration-check.json`为PASS；`formal/performance-comparison.json`仍FAIL/12项。上述结果与实现 `5d5353ab` 及验证记录 `bf48cd42` 对应。
- 本次仅更新README、progress和M2验收文档，不改源码，不重复构建/GPU/性能测试，不改F盘实测产物；`stage-result.json`中的IN_PROGRESS是D031前历史检查点，当前阶段状态以本progress为准。M3未读取、未实施，仍TODO。

### M0 / M1 历史验证（原始结果保留）

| 日期/阶段 | 命令/机器 | 结果 | Log/截图/CSV | 判定 |
|---|---|---|---|---|
| 2026-10-31 / M1 T1.1 RED | `Test/RunRhiValidation.ps1`，M0 archived restored-off-runtime，BASE-04/05 seed=17，GBV | 两次退出 3，GPU 读 117；errors=0 | `F:\AiluEngine\TestArtifacts\RHI_Rebuild\M1\2026-10-31\red-base-04/05\` | EXPECTED_FAIL，非修复通过 |
| 2026-10-31 / M1 T1.1 model | `cmake --build --preset build-debug --target DescriptorLifetimeModelSmoke`，直接运行 exe | 退出 0；八槽 pending/reverse-submit/cancel/multi-use/adopt/failed-Signal；seed17，50000 步、12584 次分配、4240 次受控溢出，独立 slot oracle 无覆盖 | 同目录 `model-build-02.log`、`model-test-02.log`；首轮抽样覆盖不足失败日志保留 | CPU 模型通过，非 GPU 验收 |
| 2026-10-31 / M1 Ring CPU + GBV | `Test/RunRhiValidation.ps1 -Case DESC-RING -Iterations 1 -EnableGBV`；`AnalyzeRhiValidation.py` | runtime/analysis=0；八槽实际 allocator peak=8、最终 used/owners=0；pool cancel/cache/generation 通过。四槽 GPU A/B 正/逆序均读回 17，受控容量失败各 2 次，无 overlap，errors=0 | 同目录 `ring-gbv-01/{ring-api.json,forward,reverse,numeric_analysis.json}` | Ring 本轮功能通过；Worker Stop 尚未运行 |
| 2026-10-31 / M1 Ring build | `cmake --build --preset build-debug --target RhiValidation DescriptorPageGrowthSmoke DescriptorLifetimeModelSmoke`；完整 `cmake --build --preset build-debug` | 退出 0；首轮取消挂钩误放高层 CommandBufferPool 导致 C2039，已移至 RHI pool 后构建通过，失败日志保留 | 同目录 `ring-build-01..04.log`、`ring-full-debug.log` | Debug 编译链接通过 |
| 2026-10-31 / M1 staging 并发回归 | M0 `run-descriptor-baseline.ps1 -EnableGBV`，隔离项目副本 | 两次 16 页/16369 descriptors，copies=26283/22343，failed=0，GPU errors=0；7 个保护文件恢复通过 | 同目录 `page-growth-gbv/{validation.txt,restoration.json,run-summary.json}` | PASS；无 Shader 工作负载 |
| 2026-10-31 / M1 Ring 分片隔离检查 | `BASE-05 -Iterations 1 -EnableGBV` | 退出 3，GPU 读 117、旧 SRV/UAV 复用、errors=0 | 同目录 `ring-only-base-05/` | bindless 原缺陷仍可复现，不宣称 M1 通过 |
| 2026-10-31 / M1 首轮 bindless 修复 | `BASE-05`，GBV；`DESC-BINDLESS -Iterations 64` + 独立分析 | 全部退出 0，SRV/UAV 新槽、旧 GPU 数据 17，错误=0；生产 Buffer/Texture rename 与 future-recorded CPU payload 均读回原值 17/0.25 | 同目录 `bindless-gbv-01/`、`bindless-matrix-smoke/` | 首轮通过；后续共享 cache 仍须重测 |
| 2026-10-31 / M1 local-cache 最后风险矩阵 | `DESC-RING`、`DESC-BINDLESS -Iterations 10000`、`DESC-WORKER -Iterations 64`，均 GBV + 独立分析 | 全部退出 0；真实 Ring 容量 49151 耗尽受控；10k native Texture view、313 次提交，pending peak=32、最终 active/pending/owners=0；64 次真实 Stop，各 6 个 JobSystem 录制者取消、未提交、used=0、只保留当前 producer owner=1 | 同目录 `descriptor-suite.json`、`ring-final-gbv/`、`bindless-10k-gbv/`、`worker-stop-gbv/`，二进制 `risk-runtime/` | local-cache 功能证据，非最终共享 cache 证据 |
| 2026-10-31 / M1 性能诊断 | `PERF-COMPUTE -Warmup 30 -Iterations 120` | GPU 数值/黄金图 PASS；copy=129、hit=0、descriptor CPU p50=0.60005ms。与编译重叠，不计正式 CPU/GPU 帧性能；据 copy 数修正 cache 策略 | 同目录 `compute-perf-diagnostic/` | 性能问题必须修正，不放行 |
| 2026-10-31 / M1 shared CPU model | `DescriptorLifetimeModelSmoke.exe` | 退出 0；50k bitmap oracle、shared pending/cancel/reverse Fence union/adoption、retirement snapshot owner 复用全部通过 | 同目录 `shared-model-test-02.log`；首轮测试临时 owner 漏 cancel 的失败日志保留 | 模型通过，生产 GPU 重测待办 |
| 2026-10-31 / M0 原始基线 | `cmake --build --preset build-debug`，Windows 10.0.26220.9757，RTX 5070/617.42 | 退出 0；Engine/Editor/FontRasterCacheSmoke 链接 | `F:\AiluEngine\TestArtifacts\RHI_Rebuild\M0\2026-10-31\baseline-debug-build.log` | 编译通过，非 GPU 验收 |
| 2026-10-31 / P0 RED | `RhiResourcePoolSmoke.exe buffer-hash|buffer-pool|texture-pool`（逐项执行） | 三项均退出 1，分别复现恒零 Hash 与 Buffer/Texture 常量碰撞错配 | 同目录 `red-*.log` | 失败先行成立 |
| 2026-10-31 / P0 GREEN | `cmake --build --preset build-debug`；逐项执行上述测试及 `invalid-case` | 编译退出 0；三项退出 0；未知 case 退出 1 | 同目录 `final-debug-build-retry.log`、`final-*.log` | CPU/编译通过，Fence 仅源码检查 |
| 2026-10-31 / CTest 探测 | `ctest --test-dir F:\AiluEngine\build\debug -C Debug -R RhiResourcePool` | `No tests were found` | 命令输出 | 不计为测试通过 |
| 2026-10-31 / 修改后 Release | `cmake --build --preset build-release`；逐项执行 `RhiResourcePoolSmoke.exe` | 构建退出 0；三个正常 case 退出 0；未知 case 退出 1 | 同目录 `release-build-final-formatted.log`、`formatted-release-*.log`、`baseline-build.md` | 已有历史证据；后续不再要求 Release |
| 2026-10-31 / 最终 Debug | `cmake --build --preset build-debug`；逐项执行 `RhiResourcePoolSmoke.exe` | 构建退出 0；三个正常 case 退出 0；未知 case 退出 1 | 同目录 `debug-build-final-formatted.log`、`formatted-final-*.log` | Debug 编译/CPU 回归通过 |
| 2026-10-31 / DX12 Debug Layer | `cmake --build --preset build-debug --target DescriptorPageGrowthSmoke`；`run-descriptor-baseline.ps1 -OutputDirectory ...\descriptor-page-smoke-retry` | 退出 0；两轮各 16369 descriptor，`failed=0`、D3D12 Error/Corruption=0 | 同目录 `descriptor-smoke-build.log`、`descriptor-page-smoke-retry/` | GPU smoke 通过；仅分页增长 |
| 2026-10-31 / GBV 可用性 | `run-descriptor-baseline.ps1 -OutputDirectory ...\descriptor-page-gbv -EnableGBV` | 退出 0；`ID3D12Debug1` 成功并在 Device 前启用 GBV；两轮分页增长通过，D3D12 Error/Corruption=0 | 同目录 `descriptor-gbv-build.log`、`descriptor-page-gbv/` | GBV 开关/环境通过；无 shader 工作负载 |
| 2026-10-31 / Raster+PostProcess 单次基线 | `cmake --build --preset build-debug --target ToneMappingSmoke`；`ToneMappingSmoke.exe <fresh F: output>`；`python Test/AnalyzeToneMappingSmoke.py <output>` | 构建/程序/分析均退出 0；40 个主捕获通过，最大误差 0.0150，浮点最大误差 0.00000605；Debug Layer 无错误 | 同目录 `tone-mapping-build.log`、`tone-mapping-01/`，含 `numeric_analysis.json` | 捕获+数值通过；未做三次重复/Editor 视觉验收 |
| 2026-10-31 / RG 候选失败 1 | `cmake --build --preset build-debug --target TaaGpuAcceptance`；`run-taa-baseline.ps1 -OutputDirectory ...\taa-rg-01 -Mode --rg` | 第一帧 ImGui `Platform_CreateWindow` 断言；手动终止，退出 -1；未采集有效图像 | 同目录 `taa-gpu-build.log`、`taa-rg-01/` | FAIL，测试入口/初始化待查；7 个保护文件恢复通过 |
| 2026-10-31 / RG 候选失败 2 | `cmake --build --preset build-debug --target OidnGpuRenderGraphSmoke`；`OidnGpuRenderGraphSmoke.exe <fresh F: output>` | 初始化后访问冲突，退出 `-1073741819`，无有效帧结果 | 同目录 `oidn-rg-build.log`、`oidn-rg-01/` | FAIL，未归因于本次修改；5 个保护文件未变 |
| 2026-10-31 / 独立 RG/UAV 首轮 | `RhiValidation --case RG-UAV --seed 17 --iterations 12 --output <fresh>`；`AnalyzeRhiValidation.py` | 12 帧，每帧 3 Pass，Fence 单调且完成；全 RGBA 像素最大误差 0；D3D12 Error/Corruption=0 | 同目录 `rg-fixture/rg-uav-02/` | GPU+capture+数值通过；非 Editor 视觉/性能验收 |
| 2026-10-31 / 独立 Resize/Churn 首轮 | 同入口 `--case RESIZE-CHURN --iterations 12`；分析脚本 | 12 次 backbuffer/RT 尺寸切换，63×33 / 127×65；12 帧全像素误差 0；D3D12 Error/Corruption=0 | 同目录 `rg-fixture/resize-churn-01/` | 同步排空后的真实 Resize 通过；不覆盖跨 Resize 的未完成 readback |
| 2026-10-31 / frame pool Fence 首轮 | 同入口 `--case FRAME-POOL --iterations 6` | 6 轮 blocked completed=87/93/99/105/111/117，小于 submitted=88/94/100/106/112/118；Buffer/Texture 未提前复用，完成后精确复用；64 个 u32 数据均正确，D3D12 Error/Corruption=0 | 同目录 `rg-fixture/frame-pool-01/pool-observations.csv`、`result.json` | P0 frame slot Fence GPU 通过；不等于 Descriptor Ring/Bindless 验收 |
| 2026-10-31 / 当前完整 Debug | `cmake --build --preset build-debug`；`cmake --build --preset build-debug --target RhiValidation` | 均退出 0，Engine/Editor/Blender 插件/既有默认 smoke 与新增 fixture 编译链接完成；该默认构建日志未包含 Player target | 同目录 `rg-fixture/full-debug-build.log`、`final-fixture-build.log` | Debug 构建通过；未执行 Release |
| 2026-10-31 / 最终三轮普通重复 | `RunRhiValidation.ps1`；每轮各运行 `RG-UAV` 12 帧、`RESIZE-CHURN` 12 帧、`FRAME-POOL` 6 轮，seed=17；每次独立进程/项目 | 9 次 runtime/analysis 均退出 0；72 帧全像素误差 0；18 轮在途 Fence/Buffer 数据断言通过；D3D12 Error/Corruption=0 | 同目录 `rg-fixture/final-*-01..03/`、`suite-results.json` | 正确性重复通过；非 T0.4 性能样本 |
| 2026-10-31 / GBV shader/Resize/Fence | 上述三种 fixture 分别加 `-EnableGBV`，参数与普通运行一致 | 3 次 runtime/analysis 均退出 0；24 帧全像素误差 0；6 轮在途复用通过；Device 创建前启用 GBV，D3D12 Error/Corruption=0 | 同目录 `rg-fixture/final-*-gbv/` | GPU shader/Resize/pool GBV 通过；不覆盖 Descriptor Ring/Bindless 用例 |
| 2026-10-31 / CLI 与 P0 CPU 复验 | `RhiValidation --help`、未知 case、0 iterations；`RhiResourcePoolSmoke` 四个 case | help=0，未知/0 iterations=2；三个 CPU case=0，invalid-case=1 | 同目录 `rg-fixture/cli-and-cpu-results.json`、`cli-*.log`、`cpu-*.log` | 退出码契约通过 |
| 2026-10-31 / 汇总与保护 | 对上述 12 次运行重跑最终分析器，核对 exe/DLL SHA256、8 个受保护文件/次 | 同一 exe/DLL；96 帧，24 轮 pool；96/96 个文件哈希未变；M0 仍 IN_PROGRESS | 同目录 `rg-fixture/summary.json`、`source-and-environment.json`、各运行 `workspace-integrity.json` | 工作树保护通过；未测性能以 `metrics-unavailable.json` 的 null+原因明确记录 |
| 2026-10-31 / BASE-01 | `RunRhiValidation.ps1 -Case BASE-01 -Iterations 6` | 6 轮 × 合并/分开两模式、64 u32 GPU payload 均正确；Fence 单调；D3D12 Error/Corruption=0 | 同目录 `remaining/base-01-01/submission.csv` | 首轮 PASS |
| 2026-10-31 / BASE-02/03 | 同入口 `-Case BASE-02|BASE-03 -Iterations 1`，分别运行 | 2 mip × 2 array 的独立 Barrier replay/queue commit 与真实 GPU 状态测试 PASS；跨 List GenericRead 缩窄为 EXPECTED_FAIL/退出 3；D3D12 Error/Corruption=0 | 同目录 `remaining/base-02-02/`、`base-03-02/barriers.csv` | 首轮 PASS / EXPECTED_FAIL |
| 2026-10-31 / BASE-04/05 | 同入口 `-Case BASE-04|BASE-05 -Iterations 1`，seed=17 | 旧 Descriptor GPU 在途时发生覆盖/索引复用，GPU 读替换值 117；均退出 3 | 同目录 `remaining/base-04-01/`、`base-05-01/descriptor-events.csv` | 首轮 EXPECTED_FAIL，后续需重复/GBV |
| 2026-10-31 / BASE-06 | 同入口 `-Case BASE-06 -Iterations 10000` | 1000/10000 真资源 create/submit/release，最多 16 活跃；队列状态条目最终 10002，D3D12 Error/Corruption=0 | 同目录 `remaining/base-06-02/churn.csv` | BASELINE/退出 0；不要求此阶段有界 |
| 2026-10-31 / BASE-07 + 启动并发回归 | 同入口 `-Case BASE-07 -Iterations 10000` | 8 线程查询 160000 次，失败 0；1k/10k 历史、触及 1/4 个资源，各去掉 10 轮预热后 100 submit 样本；D3D12 Error/Corruption=0 | 同目录 `remaining/base-07-03/`，含 `thread-name-lookup.json`、`submit-samples.csv` | BASELINE/退出 0；此前启动崩溃保留在 `base-07-02` |
| 2026-10-31 / BASE-08 | 同入口 `-Case BASE-08 -Iterations 12` | Resize 请求时 readback Fence 尚未完成；真实 backbuffer resize 后逐像素验证旧 HDR 内容；12 轮通过，D3D12 Error/Corruption=0 | 同目录 `remaining/base-08-02/async-resize.csv` | 首轮 PASS |
| 2026-10-31 / 最终风险矩阵 | `remaining/run-final-risk.ps1`，详见每轮 `command.txt` | 33 次：15 PASS、6 BASELINE、12 EXPECTED_FAIL；全部分析与预期退出码一致，D3D12 Error/Corruption=0；保护哈希一致 | `remaining/final-risk-suite.json`、`.log`、`final-base-*`、`final-*-gbv` | 风险工具与适用 GBV 通过 |
| 2026-10-31 / 真实 3D Editor 三轮 | `Test/RunRhiEditorBaseline.ps1`，120 warmup + 120 sample，1280×720 窗口/704×384 SceneView | 三轮前台/截图/样本/原生数值检查通过；9 Cube 可见，黄金图像 SHA256 一致；CPU 帧 p50 17.85–18.30ms，GPU 队列 p50 18.20–18.59ms | `remaining/perf-3d-01..03/`，包括 `editor-presented.png`、`profile.rhi-golden`、CSV/analysis | 三轮测量通过，非普通异步 FPS/GPU busy 结论 |
| 2026-10-31 / 四组正式性能 + 关闭统计 | `remaining/run-final-performance.ps1`，另补同缓存种子的 `perf-empty-05`；各轮 `command.txt` | 4×(3 ON + 1 OFF)=16 次，1920 个有效样本；黄金图像分组一致，Compute 全像素误差 0；PSO 在采样期无新完成/失败；全部布局/配置最终恢复 | `remaining/performance-summary.json` / `.csv`、`final-performance-suite.json` | PASS；阈值与限制见下节 |
| 2026-10-31 / 恢复默认配置及完整构建 | `cmake --preset debug -DAILU_ENABLE_ENGINE_PROFILER=OFF`，`cmake --build --preset build-debug`，再 `--target RhiValidation` | 全部退出 0；CMakeCache=OFF，Engine.vcxproj 的 Debug define=0 | `remaining/restore-profiler-off-config.log`、`final-debug-profiler-off.log`、`final-rhi-profiler-off-build.log` | 默认构建恢复通过 |
| 2026-10-31 / 恢复后最小回归 | CPU Buffer Hash/Buffer pool/Texture pool + unknown；RhiValidation BASE-04/05、FRAME-POOL、RG-UAV，均 GBV | CPU 0/0/0/1；GPU 3/3/0/0 与分析一致；新区间/归属日志、4 轮池 Fence、4 帧 RG 全像素误差 0；D3D12 Error/Corruption=0 | `remaining/restored-off-{cpu,gpu}-results.json`、`restored-off-*`、`final-verification.json` | 全部符合预期 |

## T0.4 冻结性能基线

原始数据与精确阈值：`F:\AiluEngine\TestArtifacts\RHI_Rebuild\M0\2026-10-31\remaining\performance-summary.json` / `.csv`。
每组 3 次统计开启 + 1 次关闭对照，每次 120 个有效样本。Editor 预热 120 帧；Compute/Resize 预热 30 帧。正式空场景为
`perf-empty-03/04/05`，早先 `perf-empty-02` 作为已验证控制轮保留。正式 Editor 从同一已保存 Shader 缓存种子开始，仍有独立目录导致的冷准备；
预热阶段不计 CPU/GPU 帧时间。全部场景各自的 4 个原生黄金捕获散列一致；Compute 两组另有独立 CPU 全像素 oracle，误差为 0。

下表为三次运行各自 p50 的中位数。GPU 为队列经过时间，含 idle/Present，不是 busy sum；CPU scope 可嵌套，不能相加。

| 场景 | CPU 帧 ms | GPU 队列 ms | Native 录制 ms | submit CPU ms | Ring copy/cache CPU ms | RAM 进程峰值 GiB | GPU usage 峰值 MiB | 状态条目中位数 | 每帧 copy/hit |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 空 Editor | 16.2393 | 16.5226 | 3.2328 | 4.3152 | 0.0784 | 5.8005 | 794.2617 | 190 | 57 / 75 |
| 9 Cube + light Raster/Post | 18.0660 | 18.3606 | 3.9294 | 4.4887 | 0.0864 | 5.6992 | 802.2695 | 205 | 61 / 110 |
| 65-pass Compute/RG | 21.6501 | 21.9085 | 3.4592 | 7.5771 | 0.0400 | 4.0587 | 49.5820 | 57 | 3 / 126 |
| 65-pass Resize/Churn | 35.3523 | 35.7005 | 3.7081 | 14.7403 | 0.0453 | 4.2164 | 51.3320 | 240 | 3 / 126 |

RAM 为包含初始化的进程峰值，每轮取最大值再取三轮中位数；GPU usage 同样使用每轮采样最大值。Ring CPU 仅覆盖持锁内
GetOrCopy 分配/拷贝/cache 路径，不包含锁等待。状态条目是已跟踪状态表，不是活跃 GPU 资源数。
串行主线程 `Application::Render` 的三轮 p50：空场景 3.2466/3.4113/3.4093ms，3D 为 3.8792/3.8806/3.9438ms；实际 RG pass 数 21–22。
独立 Compute 两组每帧 dispatch=65，UAV barrier=64。采样期间各轮 PSO completed 累计值均不再增长、失败=0；lookup/hit/miss、native library
hit/miss、状态峰值、SRV/UAV 活跃数、内存 budget、Fence、p95/max 都在原 CSV 与汇总中，不用 capture 墙钟替代。

冻结规则：后续相同配置/工作负载的三次 run p50 中位数，不得超过本次三次 run p50 的 `max + (max-min)`；超限需定位，不能自动放行。
CPU/GPU 队列上界依次为：空场景 17.39625/17.818368ms；3D 18.74125/18.979888ms；Compute 28.27210/28.386256ms；
Resize 43.33035/43.891216ms。内存与计数的具体 scope/上界见 JSON/CSV。Compute/Resize 噪声较大，保留实测极差，不凭空采用固定百分比。
关闭统计的耗时差仅作为控制观察，不作统计显著性或“零开销”声明。这些是带 timestamp submit/每帧 Fence wait 的 Debug 串行基线，不是普通 Editor FPS。

`BASE-07` 三轮固定 touched=1 的 submit p50：1k 历史为 0.4171/0.4079/0.5096ms，10k 为 4.5089/4.1983/4.1296ms；
touched=4 与 resolve/p95 的完整记录在 `remaining/state-submit-summary.csv`。最多 16 活跃资源下，BASE-06 最终状态条目 10002，
BASE-07 因额外 4 个 hot 资源为 10006；这些是 M3 的旧算法基线，不是已解决的增长问题。

### M1 最新验证补充（均在 M1/2026-10-31，不覆盖早期证据）

**本轮最终状态 / 可复查入口：** final-validation-summary.json、final-restoration-check.json（当前9文件对精确备份）、final-profiler-state.txt。所有相对证据路径以下均相对 M1 artifact root。

| 验证层级 | 最终版本证据 | 结果与限制 |
|---|---|---|
| 编译/链接 | direct-claim-full-debug.log、direct-claim-targets-build.log；restore-off-full-debug.log、restore-off-targets-build.log | profiler ON/OFF 完整 Debug与显式targets均0；没有Release验证 |
| CPU 独立协议 | direct-claim-model.log、restore-off-model.log | 50000步、12344 allocations、4480受控耗尽；owner node无自环、alias隔离、claim增长/交接、lazy collect与单调wrap通过；failed Signal为模型验证 |
| GPU/GBV与原生读回 | direct-functional-suite.json/log | 四项全0：8槽与49151槽容量、bindless满区/rename失败/10000 churn（313提交）、64次真实Stop、432 ImGui像素/3次secondary window；errors=0 |
| 性能 / 当前Compute | direct-compute-suite.json、direct-compute-01/02/03/off | 每轮120样本+30预热，运行/数值均PASS，3/hit126/wrap0，golden不变；descriptor CPU=0.0456/0.05935/0.05795，中位数0.05795>0.0513，未关闭门禁；当前环境有并行3D负载，不做归因 |
| 最终Editor / 原生capture | direct-3d-diagnostic | 程序退出0、120样本、native golden=2b98050b...匹配M0；Foreground/Screenshot=false，分析FAIL，不算最终前台/视觉验收 |
| 运行环境 | foreground-interference.json、m0-memory-maps.json、m0-settled-visual-control | 其他前台3D程序占焦点；未与其交互，移除本工具误捕获的无关前台图，只留失败元数据。M0控制RSS也超旧界，阈值未改 |
| 默认恢复 | restore-off-model.log、restore-off-buffer-hash/buffer-pool/texture-pool.log、final-restoration-check.json | OFF完整构建及CPU检查通过，9/9文件字节哈希一致；为避免干扰前台，未再启动默认OFF GPU/PageGrowth/Resize，不把ON证据冒充该项 |

本轮停止于 M1 门禁未过。formal-v2 的16轮是1253e555检查点完整差分（FAIL），不是当前优化实现的最终四组验收；当前实现不重复采集已知不可比的完整矩阵。所有中间失败和运行时保留。

### M1 中间历史（保留失败与决策背景；当前状态以上方最终表格为准）

- pooled-lazy-full-debug.log / pooled-lazy-targets-build.log 均退出0；pooled-functional-suite.json 四项程序+独立分析0，GBV errors=0（Ring/10000 bindless+满堆 rename/64 Stop/432 ImGui像素）。pooled-compute-suite.json 三轮+统计关闭控制全部运行分析PASS、golden不变，copy/hit=3/126、wrap=0，但 descriptor CPU三轮中位数0.0530ms>0.0513，性能仍未通过。
- direct-claim-model.log 的所有50k/alias/growth/lazy模型通过；direct-claim-full-debug.log 和 direct-claim-targets-build.log 构建0。当前 direct-functional-suite.json 正在执行，不并行编译；新版本没有删去任何 owner/copy合法性检查，只移除一次非内联 helper 调用。

- `1253e555` 功能检查点的 formal-v2 16/16 运行及独立每轮分析通过，四组所有 native golden 均等于 M0；但 performance-comparison.json 总体 FAIL。Empty descriptor CPU 三轮中位数 0.1556ms>0.08825，3D 0.1814>0.09，Compute 0.0619>0.0513，Resize 0.06425>0.0532。3D CPU/GPU=19.1483/19.518176ms 也超旧界；完整内存/状态/copy/wrap 差异均保留，不以单轮 PASS 代替比较门禁。
- 新性能修正 `pooled-lazy-model-02.log`：50000 步独立 oracle 通过，12344 allocations / 4480 受控耗尽；owner node 无自环、unique retired copy 复用、外部强 alias 隔离、claim growth/adopt、lazy collection、monotonic idle full-capacity wrap 均通过。首轮模型的比较表达式同时调用 Reserve(a)/Reserve(b)，运算数次序未指定，改变签名后触发错误的先后假设；已显式 A 后 B，保留 pooled-lazy-model.log 失败证据，没有放宽安全断言。
- 原 M0 二进制同环境重放 `m0-settled-visual-control`：程序/分析 0，120 样本、前台/第61预热帧截图通过，3D golden 不变。RSS max=7138160640，已超过原 6318465024；private max=5006594048。m0-memory-maps.json 直接记录未修改进程映射 NVIDIA DXCache 的 2+2+1GiB nvph 文件，说明旧 RSS 阈值包含当前环境漂移，不能归为 M1 堆泄漏；原冻结数值仍保留，尚不据此关闭性能 Gate。
- Desktop 人工检查：Empty/3D SceneView、立方体、网格和材质与 M0 捕获一致；M1 早期 3D 截图 Workspace 栏为空，同环境 M0 第61预热帧对照也为空，未证明是 M1 回归，不修改 Dock/UI 源码。原始 M0 截图该栏可见，作为既有 startup/widget-cache 跟进保留；当前配置/布局备份哈希逐字节相同。新 runner 把截图移至预热后半段，仍在正式120样本之外。
- 已保留 1253e555 对应 Engine/Editor/RhiValidation PDB 至 performance-runtime/symbols，增量链接状态至 pre-pooled-link-state；新性能代码正在完整 Debug + RhiValidation/Page targets 构建，期间没有 GPU fixture 并行。

- `shared-suite.json`：共享 cache 的 DESC-RING / DESC-BINDLESS（10000 次资源 churn，313 次提交）/ DESC-WORKER（64 次真实 Stop）全部程序+独立分析退出 0，GBV errors=0。
- `imgui-gbv-03`：三轮原生 RGBA half 红色读回共 432 像素；前两轮 Texture2D staging/native wrapper 提前释放，第三轮 RT 物理版本替换并从 RT 状态准备到 SRV；secondary platform windows 实际访问 3 次，程序/分析通过，errors=0。`imgui-gbv-01/02` 的初始化与重复 UpdatePlatformWindows 失败保留，已在后续修正。
- `claims-compute-diagnostic-02` / `claims-buffer-compute`：每轮 120 样本+30 预热，copy=3/hit=126，原生黄金 SHA256 与 M0 一致；descriptor CPU p50=0.10045/0.07435ms，仍未通过 0.0513ms 冻结上界。此为 profiler OFF 的诊断，不替代正式四组对比。
- `claims-compute-diagnostic` 缺少 runtime HLSL，失败退出 1；补齐独立 runtime 后重跑，失败目录保留。`claims-buffer-build.log` 前置脚本默认 GBK 读取 UTF-8 失败，后续脚本显式 UTF-8 并重建；非 C++ 编译失败。
- `claims-buffer-model-02.log`：共享 claim buffer 改动后，50000 步独立 bitmap oracle、12584 allocations、4240 受控耗尽及所有确定性模型通过。最终强内联/显式 adopted phase 修改仍须重测 GPU。
- 已增加 `Test/CompareRhiPerformance.py`，读取 M0 已冻结 JSON，对三轮中位数、全部原 scope 上界、统计关闭控制、黄金图、真实 CPU profiler 和工作区恢复逐项比较，不调整阈值。
- `final-functional-suite.json` 的前五项 DESC-RING / DESC-BINDLESS / DESC-WORKER / DESC-IMGUI / BASE-01 均通过（程序和独立分析 0）。随后 BASE-02 参数误传 iterations=4，被 CLI 按契约拒绝 2；未启动 GPU，不是实现失败。修正为 1 的 `final-regression-suite.json` 六项已完成：BASE-02/08、RG-UAV、12 次 resize、4 次池 Fence 通过；BASE-03 仍为 M2 EXPECTED_FAIL=3，错误数 0。
- 最新诊断 `claims-inline-compute` descriptor CPU p50=0.075ms，未达门禁；强制内联提示在固定 Debug 配置下未改善实测，已移除提示及不必要的 Compiler.h 依赖，保留显式 adopted phase。
- 新发现并修正 Texture2D SRV/UAV 和 RenderTexture SRV rename 的异常状态：退役后先置 index=-1，再请求新槽。新增真实 RenderTexture 满堆重新上传/析构/回收用例：`rename-exhaustion-gbv-02/rename-exhaustion.json` 填满 65439 个剩余槽，受控拒绝、index=-1、active_before=after=96、pending_after=0，随后 10000 churn/313 次提交，程序与独立分析均通过、errors=0。首轮测试误取独立编译测试副本的单例导致崩溃，已改用真实 Context accessor；首轮 crash.log 保留。
- 增量链接 Engine_d.pdb / Engine_d.ilk 为 3326103552 / 2405945640 字节，原文件已移动保留至 incremental-link-snapshot。重新链接保持原 Debug flags，Engine_d.pdb 重建为 285995008 字节（relinked-symbols.json），Editor.pdb=1697165312 字节；避免把符号映射差异直接归因于 descriptor heap。
- CompareRhiPerformance.py 已用真实 M0 三轮验证 PASS，并在独立副本注入 descriptor p50=100ms 验证拒绝（comparison-oracle/expected-pass.json、expected-reject.json）。
- 正式首轮 `perf-empty-01`：程序退出 0、240 帧含 120 样本、原生黄金图与 M0 一致，但 ForegroundVerified/Screenshot=false，分析 FAIL，不能计入正式验收。前台 HWND 3548786 为本次 rhivalidation.exe 的 Windows 防火墙询问（foreground-blocker.png）；已点击取消，不授予网络访问权限、不修改防火墙规则，firewall-cancel.json 记录。UIAutomation 无法枚举该 Shell dialog 子项，未保留通用自动关闭代码。新正式矩阵保留在 formal-v2，原失败目录不移动、不覆盖。


### M1 本次性能复测（profiler 保持 ON）

- 证据根目录：`F:\AiluEngine\TestArtifacts\RHI_Rebuild\M1\2026-10-31\performance-retest-2155\`。实现仍为 `e7daecd3`；`source-runtime/binary-manifest.json` 保存本次二进制哈希。没有修改 RHI/Editor 生产代码。
- 构建：`cmake --preset debug`、`cmake --build --preset build-debug`、同 preset 的 `--target RhiValidation DescriptorLifetimeModelSmoke` 均退出0，见 `configure-profiler-on.log`、`build-debug.log`、`build-targets.log`。Debug preset 与最终 CMakeCache 均 ON；不再恢复 OFF。
- CPU 模型：`source-runtime/DescriptorLifetimeModelSmoke.exe` 退出0；50000步、12344 allocations、4480次受控耗尽，独立bitmap oracle与确定性用例通过，见 `descriptor-model.log`。这些受控耗尽不等同于正常性能采样发生overflow。
- 正式重放：`pwsh -NoProfile -File <证据根>/run-formal-stable.ps1`；任务专属 `RunRhiEditorStablePath.ps1` 仅固定隔离 executable 路径并在每轮移存旧 cache、复制同一初始 seed。Empty/3D 各120预热+120样本，Compute/Resize 各30预热+120样本、seed17、65pass；每组3轮统计开启+1轮运行时关闭，共16轮，串行运行且无构建重叠。最初两轮有效 Empty 原样复用，协议见 `formal-stable/replay-protocol.json`。
- `formal-stable/formal-performance-suite.json`、`retest-summary.json`：16轮程序退出0、逐轮分析PASS；8轮Editor前台/第61预热帧截图通过。四组native golden逐字节匹配M0；D3D12错误/ASSERT检查、PSO预热检查、逐轮workspace恢复均通过。人工对照本次Empty/3D与M0桌面图，SceneView、立方体/材质/网格一致；不据此宣称全部Editor交互或普通异步FPS已验收。

下表使用原冻结 scope，时间为ms；“三轮中位数”指各轮p50的中位数。GPU queue包含idle，不是GPU busy，CPU各scope不能相加。

| 场景 | CPU frame | GPU queue | descriptor CPU | 原descriptor上界 | descriptor判定 |
|---|---:|---:|---:|---:|---|
| Empty | 16.74850 | 17.053648 | 0.12920 | 0.08825 | FAIL |
| 3D | 18.19870 | 18.535872 | 0.14020 | 0.09000 | FAIL |
| Compute 65pass | 22.44695 | 22.639008 | 0.05115 | 0.05130 | PASS，余量小 |
| Resize 65pass | 33.41830 | 33.799184 | 0.05235 | 0.05320 | PASS |

- 四组总CPU/GPU queue均通过原界；实际 `Application::Render` CPU profiler 的 Empty/3D 中位数为3.30780/3.84895ms，低于3.57590/4.00845ms原界。copy/hit 为57/75、61/110、3/126、3/126，wrap=0；不能把descriptor局部成本超界解释成复制次数膨胀。
- 统计开启轮次含预热的全局高水位：ring_peak=61、ring_used/reservations_active=13、recording_owners=1、srv/uav_pending各12、bindless_pending_peak=24，ring_overflow=0。累计submitted/retired/canceled及逐轮高水位完整保存在 `retest-summary.json`，不是仅凭当前占用证明无泄漏。
- 冻结比较：`Test/CompareRhiPerformance.py <M0 remaining/performance-summary.json> <证据根>/formal-stable` 退出1。`formal-stable/performance-comparison.json/.csv` 保留全部11项FAIL：上述2项descriptor CPU，Empty进程peak RSS、3D RSS/peak、Compute及Resize的RSS/peak/private commit共9项内存。没有修改冻结数值或改用当前环境重新定界。
- 同机M0诊断：从保存的M0 runtime复制原二进制到 `m0-control-runtime`，其Engine SHA256与冻结M0 run-summary一致；`same-host-m0-compute-01/02/03` 在相同30/120/seed17/65pass配置下全部退出0且图像分析PASS。M0 RSS三轮max中位数6573473792B，已超原3392315392B，peak中位数7629844480B亦超原4508229632B；M1对应6310629376/7354261504B，并非当前RSS差异均来自M1。M0 private max中位数1009934336B，M1为1086644224B，多76709888B（73.15625MiB）；该差异仍需定位，不能全部归因于驱动缓存，也不能仅凭三轮快照认定泄漏。详见 `same-host-m0-comparison.json`。这是顺序诊断对照，不是重置基线或随机化A/B试验。
- 失败保留：初始 `perf-empty-03` 被已核实的editor.exe防火墙询问挡住，已点击取消，不授权网络访问；证据为 `security-dialog.png`、`firewall-cancel.json`。随后中断期间的第三轮异常退出 `-805306369`（0xCFFFFFFF，原因未证实）保留在 `formal-stable/failed-perf-empty-03-exit-cfffffff`；两轮均不计正式有效样本，后续补测正常退出。
- 环境范围：前置/中途GPU抽查约2–5%，此前League游戏未运行，正式Editor各轮前台/截图通过；但最终前台已切为Unity，3个Unity进程自11:51/11:55即存在，早于本轮采样。没有逐帧记录其GPU占用，不能声称完全隔离了其他3D应用，也不能将同机M0顺序对照的差值全部归因于M1。最终23:07后GPU抽查为25%，并非正式样本；不操作用户Unity、不为凑过线继续重跑。进程记录见 `final-runtime-state.json`、`environment-limitations.json`。
- 最终恢复：`final-restoration-check.json` 的9文件哈希全部等于测试前精确快照；`final-profiler-state.txt` 为ON；Editor/RhiValidation无遗留进程。未新跑Release、未进入M2。本次没有RHI实现改动，因此没有重复此前已通过的四项GBV；不能把本次性能测试当作新增GBV覆盖。

### M1 用户验收关闭（D027）

- 用户在性能结果与主要耗时说明后明确指示“可以标记通过，性能我之后再进行优化”。M1状态改为PASSED，剩余性能/进程内存指标接受延期，原实测FAIL与阈值保持原样。
- 关闭前复核：`direct-functional-suite.json` 中DESC-RING/BINDLESS/WORKER/IMGUI四项runtime与analysis均为0；本次50k模型、完整Debug、16轮运行/图像、8轮前台及9文件恢复证据仍有效，profiler为ON。实现未改变，无需重复编译或运行GPU测试；本次验证仅检查文档状态、证据引用与git diff。
- 交付：实现 `e7daecd3`，复测/配置记录 `7fab1c08`；README、当前milestone和本进度表同步标记M1 PASSED。M2保持TODO，本轮不实施。剩余项移至Known Follow-ups，整个M0–M15计划仍在active目录。

## Blockers

- **M8无剩余关键正确性/构建/恢复阻塞**：BUF-01..10、最终Debug/Player、九项GBV+delta49、单次严格M0黄金图与恢复通过，M8 PASSED；性能D036/D061后续处理。以下M7及更早项为历史。
- **M7无剩余功能/正确性/编译/恢复阻塞**：TEX-01..10、Debug/Player、16轮严格黄金图、真实DXR及恢复通过，13项纯性能按D036延期，M7 PASSED；本轮不启动M8。

- **M6无剩余功能/正确性/构建/恢复阻塞**：D049由固定static ABI修正与严格M0 A/B关闭；最终SMP、Debug/Player、黄金图、DXR与恢复通过。13项性能FAIL按D036延期，M6 PASSED；本轮不启动M7。

- **M5无剩余正确性/功能/构建/恢复阻塞**：最终FMT-01~09、Debug/Player、8项GBV、16轮运行/黄金图、真实DXR/RenderThread及恢复通过。性能12项FAIL与首帧长耗时按D036延期；M5 PASSED，M6未启动。以下为已关闭M0–M4历史。

- **M4无剩余正确性/功能/构建阻塞**：完整Debug、CPU/25项功能、16轮运行图像、真实DXR/RenderThread及恢复均通过；性能12项FAIL及预热长帧按D036延期。M4 PASSED，M5未启动。以下M0–M3条目为历史关闭记录。

- **M3无剩余阶段阻塞**：实现、完整Debug、20项功能矩阵、16轮运行/图像、32项Submit及真实DXR/多线程与恢复已通过；原冻结比较11项FAIL按D036全局规则延期，明确数值仍见 `formal/performance-comparison.json/.csv`。M3已PASSED，M4保持TODO、未启动；后续纯性能问题同样不阻塞推进。

- M2无剩余阶段阻塞：用户按D031明确接受性能问题延期，阶段PASSED。原冻结比较仍12项FAIL，Resize尾部与环境限制未解决，作为Known Follow-ups保留；这不是性能门禁实测通过，不开始M3。

- M1无剩余阶段阻塞：功能验收已有通过证据，原剩余性能/内存门禁由用户明确接受延期（D027）。原比较仍FAIL，未声称成本或内存差异已修复；详见Known Follow-ups。profiler保持ON；M2当前状态以上文为准。

- 原始源码 Release 基线未采集；按 D007 不再构成 M0 阻塞。修改后 Release 构建已通过，但不能冒充原始基线。
- M0 无剩余实现、验证或提交阻塞。
- TAA/OIDN 旧候选仍为 FAIL；T0.1 已有独立 RG/UAV/Resize 替代入口，不再因这两个入口无法启动而阻塞。其独立问题需保留回归输入，不能改写历史失败为通过。
- `BASE-08` 的跨 Resize 未完成 readback 已由真实 gate/Fence 用例覆盖，最终四轮各 12 次通过；不再以旧同步 Resize fixture 代替该项。

## Next Step

本轮M10已PASSED并停止，M11仍TODO。下一次新实施指令才按README→本progress→M11及明确依赖恢复；无新代码/失败不重跑M10。

M10最终证据根 `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M10/2026-11-01/`：validation-summary、delivery-manifest、final-functional-suite、binding-delivery4-{debug,gbv}、closure-*、library-closure-gbv、shader-cook-closure、editor-delivery3-3d、editor-runtime/dxr-state-session、final-workspace/final-runtime-state。最终DLL83C5；pre-uav-runtime/07E8、pre-library-runtime/740E、两个旧矩阵与CDB/Editor失败仅作历史，不重标。

生产回退边界为 `1be19854`，需要回退时revert该实现提交并保护验收文档/证据及其他工作。M11沿用本轮canonical布局、精确root映射、借用view与M1 Fence，不重写现有PSO cache；D036既有性能与后续边界保留。

### M9 原交接（历史）

本轮止于 M9 PASSED，M10 保持 TODO；整个 M0–M15 计划仍在 active 目录。

1. 下一次实施指令才读取 README → 本 progress → M10 及明确依赖，只执行 M10；本轮未读取或实施 M10。
2. 无新代码/失败不重跑 M9。最终依据：validation-summary、delivery-manifest、final-functional-suite、native-mipmap-*、delta-view-gbv、mipmap-{red,green}-gbv、editor-delivery-3d、final-workspace-restoration；保留F992矩阵与54577增量的DLL边界。
3. 生产回退边界为 `33ae30b9`，需要回退时revert该提交，保护后续/用户工作、验收文档与原证据，不以早期Editor失败代替最终结果。
4. M10继续保留View的borrowed身份、精确native snapshot、counter slot generation与M1 Fence；旧selector裸index留M15清理。D036旧性能FAIL/门限、10个未派发mip与SDK/Player运行边界原样保留。

### M8 原交接（历史）

以下是 M8 关闭时的原交接，只用于证据定位，不覆盖本轮 M9 的 Current Milestone。

1. 下一次实施指令才读取README→本progress→M9及明确依赖，只做M9；本轮没有读取或实施M9。
2. 无新代码/失败不重跑M8。M8证据根与validation-summary、delivery-manifest、final-functional-suite、delta-dynamic-gbv、editor-3d-critical为最终依据，保留九项F5A1C217与最终8796B637一行生产delta的版本边界。
3. 生产回退边界：`b4c540ff`，需回退时revert该提交并保护后续/用户工作、验收文档与原证据；不得重标早期失败或把46检查冒充49。
4. Buffer默认views/精确范围cache→M9，binding→M10；已有DTO与默认view key继续兼容，不以物理desc equal复用不同默认views的wrapper。
5. D036旧性能FAIL与阈值原样保留；M8单次Editor原始profile可调查但没有完整四组比较。profiler ON，只Debug，产物F盘。

### M0 replay（已关闭阶段的历史依据）

1. M0 已关闭，不重复实施、不把整体计划移入 completed。
2. 重放依据：`remaining/{final-risk-suite,restored-off-gpu-results,performance-summary,environment}.json` 与每轮 `command.txt`。三个运行时目录不可互相覆盖：风险 `profile-runtime`，正式性能 `performance-runtime`，恢复验证 `restored-off-runtime`。性能启用 profiler ON，仅默认工作区恢复为 OFF。
3. M1 输入为下方 Known Follow-ups、`m0-baseline-tests.md` 的 M0-G 调用链/线程审查与 `remaining/descriptor-callers.csv`。不得将 EXPECTED_FAIL 冒充 M1/M2 已通过。

## Known Follow-ups

- M10：完整M0性能矩阵未重跑，单次1025 Draw只证明本次缓存/分配有界；D036旧性能FAIL、冻结阈值、环境限制继续保留。普通descriptor arrays与ALL native visibility下的stage aliases仍显式unsupported，DXR visibility保守ray mask；未来按实际需求适配，不为跨后端预建多层抽象。
- M10：旧authoring scalar类型补充仍按HLSL文本行解析，多变量同一行不承诺整数Setter识别；本轮fixture遵循现有逐行写法，未重写Shader语言/资产。大外部CBV支持，旧1024-byte CPU shadow setter/default fallback越界显式拒绝。
- M10：初始化异常后的AssetRegistry/Material析构AV仍为独立生命周期问题；本轮修复了两个合法DXR反射输入误拒绝的先发原因，并验证正常Editor/DXR退出，没有修该异常清理路径。Player只编译未做完整Player交互，DLSS/FSR/OIDN等SDK运行矩阵未扩大。

- M9 发现的既有 mipgen 调度边界：3D128/32 的第二批及3D8/2D8的小尾链使用 floor(size/8) 导致零 dispatch；本轮仅修复非法 View 绑定，未修改此生成算法。VIEW-MIPMAP 明确不把10个未派发尾mip记为数值生成通过，后续单独处理。
- Editor 初始化异常清理：本轮首失败在 CommonRenderPipeline 抛异常后的 ResourceMgr/Material 析构碰到 AssetRegistry listener mutex AV；本阶段未改变该资产生命周期顺序，也未独立给旧版注入初始化失败证明基线。修复成功后正常启动/关闭仍须通过，保留异常路径供资产/runtime专项定位。
- M9 性能（D036）：本轮只做关键正确性验证，不运行完整四组 16 轮性能矩阵；既有冻结门限、历史 FAIL、冷启动与环境可比性限制继续有效。单次 Editor profile 只能作为原始采样，不宣称性能比较通过。
- M9 兼容边界：旧 Texture selector 的每类型 10000 分区与 main SRV 9999 保留为 ABI adapter，越界现在明确拒绝；大范围访问走结构化 View API，M15 再删旧编号。ReleaseView 只移除旧 alias，canonical entries 随 native 重建/owner 销毁清理，没有逐 View eviction；不把有意存活的不同 View cache entries 称作泄漏修复。
- M9 验证边界：GPU oracle 验证指定范围、plane、counter、版本及 Fence；不代表全部 DXR 场景/SDK 专用集成画质。FSR/Streamline/OIDN/PIX/RenderDoc 专用集成与 Player 独立运行没有在本轮单独验收。既有 Type/Material allocator 警告继续保留，不据 View witness 退休声称全引擎无泄漏。
- M8性能：D061本轮不重跑完整四组16轮比较；原M7及前期冻结门限、13项FAIL、首帧长等待和环境限制继续保留，不能把单次功能Editor采样作为性能比较通过。CpuUpload immutable版本的分配/CPU shadow成本需后续统一采样优化，不能回退为共享native rename或削弱Fence正确性。
- M8兼容边界：Render::BufferDesc仍拥有默认views，pool key保留规范化后的view字段；M9再迁移完整BufferView/cache，M10处理绑定。不整除4的typed/structured物理size不发布raw bindless别名（index=-1），不静默截尾；支持格式仍由实际设备检查。
- M8范围：新版physical大小为u64；旧DTO、Vertex/Index native view及SetData前端字节范围仍有显式u32限制，溢出拒绝而不截断。AS build/SDK共享缓冲保留专用native入口，普通factory AS不可通用copy。Player只编译，专用SDK与全部DXR场景未独立重跑。
- M8→M10：通用AS factory本阶段验证创建capability/固定state；现有DXR专门owner未迁移，未验证普通GPUBuffer AS默认view的完整shader绑定。它不能当普通AllShaderResource状态使用，绑定迁移需保留AS固定state规则。本轮不把AS创建通过写成完整AS绑定验收。
- M7性能（D036）：formal-presented/performance-comparison.json/.csv原13项FAIL保留。Empty/3D descriptor CPU中位数0.12720/0.14065ms，原界0.08825/0.09000；3D RG record为1.438549995ms，原界1.43824995ms。其余10项为RSS/peak/private；14GB量级working set/peak来源未确认，不等同已证明泄漏，也不全部归为driver/后台。
- M7冷启动（D036）：原始first warmup CPU/native最高74.732/62.191s，cold-start-observations逐行保留；RayTraceGI初始化仍约60–65s。native scope含PSO等待，未做细粒度根因定位，不能将其与独立初始化耗时混算或归因Texture factory。3个Unity后台进程及非随机顺序采样限制持续记录，未操作用户应用凑PASS。
- M7兼容边界：旧Render DTO保留authoring、relative union、Clear/LoadStore字段到M14/M15；物理RHI Desc与新RG入口已分离。旧CPU CubeMap无BC block-import入口，压缩/超上限明确拒绝；普通BC采用imported布局，新native factory能力不受旧包装限制。旧RT Views仍2D/array/cube，1D/3D/MSAA新Views由M9接续；CubeArray旧包装仍1mip。
- M7验证边界：Player仅编译，未独立运行；FSR/Streamline/OIDN/PIX/RenderDoc专用集成未单独配置/验收。12连续DXR帧证明当前硬件路径/数值/线程正确，不是Monte Carlo逐位黄金或所有场景画质证明。旧Type/Material Allocator警告仍保留，不能据本阶段池有界宣称全引擎无泄漏。

- M6性能（D036）：原13项FAIL及3D RG record新增小幅越界保留于formal-abi/performance-comparison.json/.csv；13GB量级进程RSS/peak与private来源未确认，不能等同确定泄漏。旧Type/Material allocator警告保留；sampler/state/packet有界不证明全引擎无泄漏。
- M6冷启动（D036）：cold-start-observations.json保留预热原值，例如最终3D首轮CPU/native-record峰值71.581/59.433s；RayTraceGI初始化也约60–65s。native计时包含PSO等待，缺少细粒度归因，不能直接把两段等待视为同一根因或归为Sampler改动。
- M6→M10：移除/迁移legacy裸sampler index和handle→index绑定桥；旧authoring DTO与资产字段继续兼容。动态comparison新使用者须采用对应shader sampler类型，不改变默认材质采样规则。
- M6验证边界：aniso映射/定点采样及ReverseZ数值不代表斜向纹理或完整Shadow场景画质；本轮未独立验证FSR/Streamline/OIDN/PIX/RenderDoc专用集成，也未运行Player。后续测试runner路径由任务目录显式确定，避免再复用旧阶段硬编码runtime。

- M5延期性能（D036）：formal-final/performance-comparison.json/.csv原12项FAIL持续保留（2 descriptor CPU+10 RSS/peak/private）；Empty/3D分别0.12815/0.13625ms，原界0.08825/0.09000。未确认这些进程内存差异的来源，不等同于已证明泄漏，也不全部归于driver/后台。
- M5冷启动（D036）：首个warmup CPU/native-record最高74.952/62.955s，cold-start-observations.json留存。native包含PSO等待，细粒度首帧profile、cache/driver可比性和根因仍缺；独立RayTraceGI初始化不能直接解释帧内长等待。

- M5发现的旧sRGB authoring语义留M7：Texture2D/3D沿用is_linear/random_access，CubeMap存在自己的legacy设置，RenderTexture仅识别RGBA8-sRGB；sRGB(bool)可写且asset构建持久化该值。不能直接以FormatInfo替换这些设置而假定资产含义不变。本轮只统一固定byte/channel事实，没有宣称业务sRGB状态已规范化。
- M5审查的旧CPU颜色写入边界留M7：Texture.cpp::SetPixel按sizeof(Color)（float4）复制，SetPixel32也转调该路径，没有按不同pixel format打包；这些方法在b412ed0b已如此，Texture.cpp本轮未改。M5验证的是原始SetPixelData与imported字节路径，不代表所有格式都能使用这两个颜色编辑API。后续审查格式限制、打包与边界，避免把GPU格式支持误当作通用CPU像素编辑支持。

- M4延期的原冻结性能（D036）：2项descriptor CPU+10项进程内存仍FAIL，实际数值/原界见formal/performance-comparison.json/.csv；native/RG录制前后对照、每帧packet计数与容量见recording-pool-comparison.json。未宣称这些差异已优化或全进程无泄漏。

- M4冷启动/PSO性能（D036）：formal Empty前两轮首个warmup CPU/native-record为72.336/60.340s与72.065/60.072s，M3同字段首row约1.350/.155s。稳态与黄金图通过；240行validation_errors=0、packet_live=0，PSO completed255/failed0/canceled0，未发现60s timeout或ownership错误。native录制包含PSO等待，但首帧细Profiler未留存（profile.csv从120开始），根因未定；cache seed/driver内部缓存状态未受控，不归因于M4也不排除M4。独立的RayTraceGI初始化M3已55.929s、M4约62s，不能混作首帧内60s的解释。保存首行与原日志，之后统一调查，不把预热剔除写成冷启动已解决。

- M4极端OOM边界：pool增长/归还仍使用deque-backed ParallelQueue，队列分配失败可能暂时损失可用slot，析构期间OOM可终止进程；storage仍由_owned_payloads持有。当前明确constructor-throw用例通过，不等同于任意进程OOM无损恢复；这是原有边界，本轮不新增通用OOM分配器。
- M4测试发现的旧前置条件：CommandBuffer::SetViewport假设命令列表已有相应SetTarget，在空列表调用会触发Debug CRT back()断言。fixture已遵守前置条件；未改变viewport业务语义，保留供独立API检查。

- 全局性能待办（D036）：M1/M2/M3及后续阶段性能问题统一在此记录，之后集中优化/调查，不阻塞阶段验收或后续推进；原阈值、实测FAIL和环境限制持续保留。
- M3接受延期的CPU性能项（D036）：Empty/3D descriptor CPU三轮p50中位数0.12385/0.13745ms，原上界0.08825/0.09000；仍FAIL。M3没有改Descriptor owner/claim算法，延期不代表成本已修复；后续优化须保留M1安全协议。
- M3接受延期的进程内存指标（D036）：9项RSS/peak/private commit超M0；详见最终comparison。100k结束Queue State回落2项只证明本阶段表/事件有界，不能证明全进程无泄漏或进程内存比较通过。当前没有新同机M0内存对照，来源仍需调查，不全部归为驱动缓存或本次代码。
- GBV长跑环境问题：不链接Engine的NativeStateChurnControl在75449次创建时复现838/232、engine_loaded=false；原生API此前Close成功、Fence完成，见standalone-native-gbv。SDK/driver根因未定位；100k Debug+10k GBV分层证据保留，不将100k GBV失败改写为PASS。

- M2接受延期的CPU优化（D031）：Empty/3D descriptor CPU三轮p50中位数0.12700/0.13825ms，原上界0.08825/0.09000ms，仍FAIL；四组总CPU/GPU queue与Compute/Resize descriptor CPU通过。后续定位需保持现有生命周期/状态正确性，不以放宽阈值替代优化。
- M2接受延期的内存调查（D031）：10项RSS/peak/private commit超界（本次比M1新增Empty working-set失败），完整数值见 `formal/performance-comparison.json/.csv`；不把差异直接归为泄漏或全部归于后台/驱动缓存。
- M2接受延期的Resize尾部/可比性调查（D031）：GPU queue p95三轮中位数49.04505ms，M1为44.16409ms；最差帧queue=62.02269ms、CPU=61.41890ms，伴随submit/resolve长帧，仍5 Transition/64 UAV。保留 `resize-tail-analysis.json`；GPU queue包含idle、不是GPU busy，根因未定。测试前后均有3个Unity后台进程且缺少逐帧负载记录，顺序采样不是随机化A/B。后续优化与复测需记录可比环境，不操作用户应用来凑PASS。


- Vulkan 后端、完全通用的内存绑定/别名、Enhanced Barrier 优化目前都不阻塞本轮。
- M1历史输入已修复：BASE-04 Ring覆盖与BASE-05 SRV/UAV过早复用由owner/Fence协议、不可变copy与rename处理，直接GBV/独立读回和50k模型已通过；原RED证据继续保留，不再当作未修复阻塞。
- M1接受延期的CPU优化（D027）：Empty/3D descriptor CPU为0.12920/0.14020ms，原界0.08825/0.09000ms；相对M0实测中位数各增加0.05080/0.05385ms。`GetOrCopy`计时包含缓存命中Retain及miss的Reserve/Copy路径，未拆分其占比，外层锁等待不在该计时内；copy/hit未膨胀。后续按调用与分项计时定位，不削弱生命周期安全。
- M1接受延期的内存调查（D027）：原比较有9项RSS/peak/private commit超界；同机M0也复现RSS漂移，但Compute private commit的M1中位数比同机M0高73.16MiB，来源未定。保留原FAIL、阈值及Unity后台/顺序采样限制，不将快照差异直接判为泄漏或全部归于环境；由用户后续安排优化。
- M2历史BASE-03已修复：strict Queue Boundary 后，`regression-base-03`的Commit与后继Barrier oracle均PASS；ST02同list反例与真实非simultaneous纹理对照亦通过，原RED保留。
- M3：BASE-06/07 的历史状态条目增长与全表复制耗时；以固定 active/touched、真实 Fence 与 CPU submit 样本比较，不以 capture 墙钟判断。
- TAA 旧入口的 ImGui 多线程→单线程模式切换 callback 初始化问题；OIDN shutdown 在 CommandPool 已销毁后仍析构残留 CommandGroup 的问题（M4 输入）。M0 保留失败证据且未修改策略；M1 为准备期 owner 增加了 Stop 队列 drain，触及 OIDN shutdown 的相邻清理面，但未重跑该旧入口，不宣称其已修复。
- Editor 关闭时仍有 `Type.cpp` / `Material.cpp` 的 Allocator PrintLeaks 警告；原 ToneMapping 基线也有 Type 警告。相关反射/资产 owner 未在本次修改，不据本阶段的池/Fence 回归宣称全引擎无泄漏；原日志保留供资产/反射生命周期专项定位。

## Outcomes

**M10 PASSED（D079/D075/D036）**：`1be19854`落地公共BindingLayout/Set/Stages、反射与native root blob一致性、Artifact格式3/ABI4、typed view/sampler/bindless owner-generation、旧API与Fence快照适配及Graphics UAV精确Storage View。修复合法ConstantBuffer<T> proxy与混合DXR library入口owner语义；CPU149、最终83C5 Binding各133/7GPU、PS UAV19、library28、八项生产用例、Debug/Player/cook、实际Editor严格M0黄金图、真实RenderThread DXR/Compute/DXR12帧与9文件恢复全部通过。完整性能矩阵未重跑、旧FAIL/阈值按D036保留，未进入M11。

**M9 PASSED（D074/D036）**：`33ae30b9`落地公共Texture/Buffer ViewDesc、严格验证/转换、完整Equal缓存、代数失效与现有Fence/owner，旧绑定收敛到精确View范围，counter重建原槽有界，Swapchain导入RTV与mipgen未活跃槽兼容修复。CPU254、最终native各69/19GPU、View266/4GPU/3Fence、mipgen81/2445094texels、11项生产GBV分版本证据、Debug/Player、实际Editor严格M0黄金图与9文件恢复通过。最终54577 DLL、原F992矩阵边界完整；性能D036及既有mipgen调度/异常清理边界保留，未进入M10。

**M8 PASSED（D061/D067/D036）**：实现`b4c540ff`统一物理BufferDesc/Memory、DX12创建与兼容默认views，修复Readback栈/Map/lease/Fence、Upload版本选择/并行、ConstPool slot复用、DrawIndexed ABI及动态重建/连续pending Resize。CPU222/119、native各2136/160GPU、九项生产GBV与最终动态49、最终Debug/Player、单次严格M0 3D黄金图、实际前台截图与9文件恢复通过。最终8796B637 DLL、九项F5A1C217与一行delta明确，summary PASSED。性能未作完整比较，原FAIL/门限保留；未进入M9。

**M7 PASSED（D060 / D036）**：32cf7973统一公共物理TextureDesc、factory、RG relative/Attachment边界与canonical物理池/Fence；dab927ab关闭CPU raw BC入口；8ad14a75修正实际截图时前台核验。Debug/Player编译、336纯类型、native各269/92GPU、13项生产GBV与593/60增量、16轮严格M0黄金图、8真实Editor与6native显示、真实RenderThread 12连续DXR/Compute及9文件恢复通过。13项性能FAIL按D036延期，原阈值、失败及环境限制保留；未进入M8。最终07F31C DLL与分版本证据完整，生产回退边界为dab→32cf，验证脚本可独立保留。

**M6 PASSED（D052 / D036）**：32ad7fd9通用Sampler、严格验证/规范化/Hash/Equal、owner handle与2048不可变cache落地；25fefea7保持固定static root-signature ABI并关闭实际黄金图回归。Debug/Player编译、206纯类型、native各283/119GPU、旧资产/采样、8项GBV、最终16轮严格M0黄金图、真实RenderThread 12帧DXR/Compute和恢复通过；13项性能FAIL统一延期。回退边界为以上两个实现提交，需要回退时按逆序revert并保留验收文档/原证据，不覆盖其他工作。本轮未进入M7；基础类型与采样职责已同步architecture。

**M5 PASSED（D045 / D036）**：实现f79a8a95、拒绝记账修正ab0e45ab，69个无DXGI依赖的typed格式、固定metadata/footprint、独立resource/view映射和实际device caps已冻结；旧162枚举序数/资产ABI不变。旧byte/channel helper薄适配修复普通RG8大小，保留legacy sentinel。完整Debug/Player编译、CPU/100旧v3、native两模式各640检查、8项GBV、16轮M0黄金图、真实RenderThread DXR/Compute12帧及9文件恢复通过；性能12项FAIL与冷启动继续延期。没有进入M6。以下M0–M4为已关闭历史。

**M4 PASSED（D038 / D036）**：实现1acbeba3，19类构析/Reset安全、Worker异常/Stop、同步借用与FrameDebugger自动取消已闭环。完整Debug、25项功能矩阵、16轮正式运行/黄金图、实际DXR/Compute 12帧及9文件恢复通过；原性能12项FAIL与首帧长耗时延期，不宣称已修复，未进入M5。验证/关闭及测试缓存隔离随本次收尾提交保存。以下M0–M3为已关闭历史。

**M3 PASSED（D036）**：退役A=`507ec1b1`，Overlay B=`418fbeb9`，最终验证记录=`4c370dc3`。100k有界、20项功能、完整Debug、正式16轮运行/图像、32项Submit、真实RenderThread/DXR切换及恢复均通过。原完整性能比较仍11项FAIL（2项descriptor CPU+9项进程内存），按用户全局决定延期统一处理，不改阈值、不宣称已修复。T3.4及阶段验收关闭，M4未启动。M2历史结果如下。

**M2 PASSED（D031）**：实现 `5d5353ab` 修复Queue读兼容缩窄和Barrier批处理顺序，保留Local兼容读与现有ownership/threading/ID协议。完整Debug、22项ST/GBV检查、六组回归、36帧RG像素、16轮正式运行/黄金图、8轮Editor前台/截图、9文件精确恢复通过。用户明确接受性能延期，阶段验收关闭；原性能比较仍12项FAIL，Resize尾部及环境可比性问题保留，未改阈值，不宣称已修复。没有实施M3。

### M1 已关闭阶段的历史结果


M1生命周期实现检查点仍为 `e7daecd3`。本次profiler ON的完整Debug与50k模型通过，四组共16轮运行/图像分析全部PASS，8轮Editor前台与实际Empty/3D画面对照通过，9文件精确恢复，无遗留测试进程；profiler按用户要求保持ON，不再来回切换重编译。
**M1 PASSED**：用户明确接受剩余性能指标延期优化（D027），阶段验收关闭。原性能比较仍FAIL，Editor descriptor CPU和9项进程内存问题已列为Known Follow-ups；没有更新原门限，也不声称性能回退或内存差异已修复。Compute/Resize descriptor CPU与四组总CPU/GPU queue通过。M2尚未开始，下一次实施再单独启动M2。

### M0 已关闭阶段的历史结果

M0 已验收关闭，实现提交 `9b614a91`。P0 Hash/Key Equality/帧槽 Fence 已修复；状态、Descriptor、Resize、Churn、GPU 数据与实际线程入口均有可重放证据。
最终 37 次风险/恢复验证均取得预期结果，另有 16 次正式性能通过与基于真实噪声的冻结阈值；原始失败和早期 12 次 RG/池验证仍保留。
新增统计默认关闭，未修 Descriptor/Barrier/全表复制的后续算法。三个候选缺陷按 EXPECTED_FAIL 保留给 M1/M2；M3 状态增长为测量基线。
默认 profiler OFF 与完整 Debug/最小回归已恢复，工作树配置/布局最终哈希保持原状。长期稳定的池生命周期与 Debug probe 说明已同步到 architecture。
没有 P0 修改前的同配置性能样本，不作 P0 before/after 性能归因；后续以当前冻结基线比较。不把这些受控 Debug 数据声明为生产性能提升、异步性能或全引擎无泄漏结论。未开始 M1。
回退边界：本次实现提交 `9b614a91`，其父版本 `8e4bdc4e491fbab6b566046e80509ee733279370` 为原源码基线；后续如需回退应按提交 revert 并保留其他工作。

## Resume Protocol

本轮M10 PASSED（实现1be19854，D079/D075/D036，最终83C5 DLL），本轮已停止。下一次新实施指令才按README→本progress→M11→明确依赖恢复；无新增代码/失败不重跑已关闭M10。最终summary/manifest/Next Step为证据入口；早期07E8/740E、CDB/Editor失败与最终83C5严格区分。profiler ON，只Debug，产物F盘，整个计划继续active。以下为M9关闭时的历史交接。

本轮 M9 PASSED（实现33ae30b9，D074/D036，最终54577 DLL）。本轮已停止，下一次新实施指令才按 README → 本 progress → M10 → 明确依赖恢复；无新增代码/失败不重跑已关闭M9。以本轮Next Step和最终summary/manifest为证据，不能将F992矩阵重标为最终DLL。以下M8/M7为已关闭历史记录。

读取README→本progress确认M8 PASSED（b4c540ff，D061/D067/D036）；本轮停止，M9仍TODO，下一次实施才读取M9。M8最终证据根、版本边界和回退点见上方Next Step。以下M7证据说明仅作历史基线：
M7证据根F:/AiluEngine/TestArtifacts/RHI_Rebuild/M7/2026-11-01/。validation-summary.json、delivery-manifest.json、native-delivery-*、final-functional-suite.json、cpu-raw-{red,green}-gbv、legacy-sampler-final、formal-presented/、editor-runtime/dxr-state-session/numeric_analysis.json与final-restoration-check/final-runtime-state为最终依据。
原native-debug/native-diagnostic的UNORM oracle FAIL、formal-final的foreground FAIL、formal-foreground的人工截图FAIL及旧CPU590/57均保留原标识，不重标、不覆盖。13项矩阵源32cf与dab focused回归、最终DLL07F31C的formal/DXR版本边界必须保留。
以上M7历史收尾不代表当前M8状态；无新生产修改/失败不重跑已关闭阶段。profiler ON，只Debug，产物F盘；D036继续有效，整个计划留active。
