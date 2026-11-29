# Graphics Analyzer — preview controls and common formats

## Purpose

将纹理预览控件集中到右下图像预览区，并修复常见颜色格式在Live/Captured中的缺失支持。

## Scope / Non-goals

本次是单阶段修复：Panel布局、共用格式能力判断、Live shader/target、历史CPU解码与对应验证。
不实现整数typed shader变体、压缩纹理解码、MSAA resolve、3D或packed depth-stencil历史捕获；这些情况保留明确原因。
不重开已归档M0–M4，不重构RHI、RenderGraph调度或Capture ownership，不改其他并行任务。

## Architecture Constraints

Engine拥有观察/copy/fence与immutable CPU像素；Editor仅在main/UI thread创建自己的上传纹理。
保留实际Capture/Frame/View/Execution/Pass/Access/Handle/Mip/Slice身份，不以未来Live像素替代历史。
复用原UI对象、automation names与preview owner；两套B1主题使用相同控件几何和交互。
Live格式能力来自public DebugTexturePreviewTypes中的纯函数；Captured能力来自实际decoder，避免Editor重复维护白名单。
HDR与SNorm不能在中间RGBA8预览目标中丢失范围；预算按实际RGBA32F payload计算，不能绕过原64MiB限制。

## Baseline

2026-11-28，master / edab2647b7d00a467e8dfcad38e136119fa9c3f0。此前M0–M4代码仍为未提交修改；保留全部既有dirty。
原Live仅白名单RGBA8(sRGB)/RGBA16Float及深度，Panel重复白名单导致R32Float等被标Unsupported。
原Captured未解码R11G11B10Float/RGB10A2与多种UNorm/SNorm；预览状态和控件位于资源区全宽顶部。
E：F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-preview-formats-01/。initial-status与parallel-baseline保存开工记录。

## Target Outcome / Relevant Files

右下预览区内集中状态、Lifetime、Mip/Slice/通道/EV/色彩、Live操作和Fit/1:1；左侧保留资源与访问表。
常见Float/UNorm/SNorm、R11G11B10Float、RGB10A2、BGRA/BGRX可按真实能力预览；失败/未留历史像素与格式不支持分开。

- Editor/Inc/Widgets/RenderGraphTexturePanel.h 与 Editor/Src/Widgets/RenderGraphTexturePanel.cpp。
- Engine/Inc/Render/RenderGraph/DebugTexturePreviewTypes.h、Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.cpp。
- Engine/Res/Shaders/hlsl/blit.hlsl、Engine/Inc+Src/Render/FrameDebugger/CapturedTextureImage.h/.cpp。
- Test/CapturedTextureImageSmoke.cpp、GraphicsAnalyzerFormatValidation.h、CapturedTextureNativeValidation.h、RhiValidation.cpp、CMakeLists.txt。
- Engine/Inc/Render/CommandBuffer.h、Engine/Src/Render/CommandBuffer.cpp：既有indexed Blit source view selector传递。
- Engine/Src/Render/RenderGraph/RenderGraph.cpp：边界预览的显式typed-array绑定与单层array Import维度保留。

## Milestones / Current Milestone

M1（唯一阶段）— 完成布局与格式实现，统一编译后执行CPU/native/原生UI与Light/Dark验收。
状态：ACCEPTED。唯一阶段完成，不扩展后续功能。

## Progress

- [x] 核对源码、ownership、主题与渲染验证契约；记录并行文件基线。
- [x] 实现预览区布局与格式路径（26种颜色；D16/D32历史捕获保留）。
- [x] CPU616；native6格式24图/1536texel与8子资源case32图/800texel，D3D debug errors0。
- [x] 主build-debug与完整私有Editor构建；原生双主题/输入/图像检查、清理和diff审查通过。

## Decision Log

- D001：复用现有float4 typed sampling路径，优先支持真实常用非整数格式；不只放开白名单。
- D002：Live用RGBA32F观察目标保留HDR/负值，readback/CPU/preview预算保持独立。
- D003：native测试直接编译同一生产Debugger.cpp，避免为测试新增产品Record API；实际Renderer集成另由原生Editor验证。
- D004：审计发现indexed Blit丢失src_view_index、2DArray/cube-face SRV与Texture2D shader不匹配；修正selector传递，追加独立array debug shader pass。
  不改变D3D view契约、不增加中间GPU copy；RenderTexture base CreateView已覆盖全部mip/slice/face，无需重复创建view。

## Surprises & Discoveries

- Debugger类header位于Engine/Src内部，Editor不新增对此内部header的依赖；能力函数放既有public types头。
- 已归档M4的Unsupported fixture原用RGBA16UNorm；本次该格式变为支持，负向fixture改用明确不支持的整数格式，原断言不放松。
- 旧mip/slice元数据与界面选择检查不足以证明Live选中了实际GPU子资源；本次增加精确图案的Live shader/readback oracle。
- Import将physical单层array推回普通2D，丢失实际SRV family；本次保留source legacy Dimension并加入单层imported array验证。

## Validation

主ALL+RhiValidation+CPU target统一build-debug exit0（build-debug-01.log）；仅fixture修正后build-native-02.log exit0。
pixels-smoke-01 PASS616；format-native-02严格PASS（format-preview.json），包括HDR/负值、sRGB、Before/After、mip/slice/cube及imported单层array。
sRGB的Live RGB使用SDK D3D12_SRGB_TO_FLOAT_TOLERANCE_IN_ULP=0.5，以理想逆变换返回8bit code空间、未round测量；端点0/1精确。
其余线性格式、alpha与Captured CPU仍1e-6。384个硬件sRGB通道（64端点）最大0.0525482 code ULP，5个负控均拒绝。
依据Microsoft Direct3D规范3.2.3.7及本机SDK常量，非按观测误差任意放宽；format-native-01误用统一1e-6的失败保留。
首轮主构建精确copy宿主的独立Engine挂载缺共用interop headers，窗口全黑；layout几何/transport结果不算实际视觉通过。
补依赖后，自动审批拒绝再次启动该copy宿主（退出仍可能写主Editor/Res并行文件）。改用E/isolated完整源码、构建与Editor资源隔离；
配置完成，正在build-debug Editor target。主checkout main_widget内容无git diff；不覆盖或还原任何不明并行修改。
旧捕获回归43images/1352texels、CMD-WORKER及RG-CONTRACT全部PASS，D3D debug errors均0。
完整私有Editor target构建exit0（isolated/build-editor-01.log），58个产品源码与主干hash一致；其编译期SOURCE_ROOT及Editor资源都在F盘。
isolated-ui-01/layout-01：Light/Dark/Light几何一致，真实截图已直接检查，预览控件仅占右列，左资源表释放原全宽header高度。
isolated-ui-01/live-04：CameraColor、HZB与prefilter原生资源选择、mip/通道/Fit/1:1及图像sanity PASS；实际CameraColor有彩图。
captured-tonemap-07：ToneMappedColor / ToneMapping #17 After access0，thumbnail315×180（Capture4 Frame39372）、
full896×512（Capture5 Frame40950）均1ready/0pending/0unavailable，真实RGBA历史彩图已检查，证明Renderer→copy→CPU→UI路径。
captured-prefilter-06：60个mip/face结果全Ready；同Capture3 Frame34388切Mip1后256×256身份与截图正确。
该复合脚本后续RestoreCaptured受左侧pass当前不可见限制而BLOCKED，未记完整UI subresource脚本PASS；Slice UI未覆盖，实际GPU slice/face由独立严格oracle验证。
早期live脚本按viewport容量猜测过滤后行数，点击空行误选其他访问；新driver只选择真实首行并使用model已解析的explicit access，保留失败目录。
窗口截图新增排除8px外框的uniform检查，不能再用全黑transport/state结果冒充实际可见UI；不对局部黑色source图像作错误失败判断。
cleanup-validation.json PASS：8个原有并行文件hash不变、Main场景未变、私有宿主exit0、lease重获释放；git diff --check通过。
构建仅cmake --build --preset build-debug；临时证据全部写E，不覆盖旧M4证据。
CPU转换、build、GPU transport、严格数值、native UI状态与Light/Dark实际截图分开记录。
GPU运行取得统一GPU/Desktop lease；不操作用户或其他任务宿主，不保存测试场景。

## Known Follow-ups

整数typed预览、BC、MSAA/3D与packed depth-stencil留在明确能力边界；GPU timestamp/physical aliasing仍unavailable。

## Outcomes

ACCEPTED。布局与常见格式支持完成，同时修正实际source view传递及array/cube-face维度绑定。
主干代码未commit/push；用户及并行任务修改保留。E中native-acceptance-report.md / validation-result.json为分层验收总表。
实际资源内容可能为黑，不据此断定producer错误；未把MetadataOnly、Not retained或Unsupported标成历史Ready。
整数/BC/MSAA/3D与packed depth-stencil捕获能力边界保持明确，GPU timestamp/physical aliasing仍unavailable。

## Resume Protocol

本次已完成并归档，先核对本文、E中结果与当前dirty/source，历史验收不自动代表未来行为。旧M4证据保持不变。
所有本任务私有宿主已退出，不复用旧PID坐标；后续扩展单独立项，GPU测试使用新目录和统一lease。
