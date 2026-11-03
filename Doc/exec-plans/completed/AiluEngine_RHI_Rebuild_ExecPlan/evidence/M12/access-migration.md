# M12 Access migration audit

2026-11-02；起点 HEAD `be86f556`，已有 M11 dirty work 保留。此文件记录源码调用与设计，不代表测试通过。

| Legacy state / RG execution usage | Public Access / Stage | DX12 legacy state |
| --- | --- | --- |
| Common、Present | 独立 Common、Present / None | COMMON、PRESENT 同值；空 native 转换跳过 |
| PixelShaderResource | ShaderRead / PixelShader | PIXEL_SHADER_RESOURCE |
| NonPixelShaderResource | ShaderRead / 非 Pixel shader stages | NON_PIXEL_SHADER_RESOURCE |
| AllShaderResource / ReadSRV | ShaderRead / AllShaders | 两种 shader resource read bits |
| UnorderedAccess / WriteUAV | StorageRead、StorageWrite / shader 或 ASBuild | UNORDERED_ACCESS；同状态仍需独立 UAV ordering |
| RenderTarget / WriteRTV | ColorAttachmentWrite / ColorAttachment | RENDER_TARGET |
| DepthWrite / DSV | DepthStencilWrite / DepthStencil | DEPTH_WRITE |
| DepthRead | DepthStencilRead / DepthStencil | DEPTH_READ，可合并 SRV 只读状态 |
| VertexAndConstantBuffer / VertexBuffer | VertexRead 或 UniformRead / input 或 shader | VERTEX_AND_CONSTANT_BUFFER |
| IndexBuffer | IndexRead / VertexInput | INDEX_BUFFER |
| CopySource、CopyDest / CopySrc、CopyDst | CopyRead、CopyWrite / Copy | COPY_SOURCE、COPY_DEST |
| ResolveSource、ResolveDest | ResolveRead、ResolveWrite / Resolve | RESOLVE_SOURCE、RESOLVE_DEST |
| IndirectArgument、Predication / IndirectArgument | IndirectRead / DrawIndirect | INDIRECT_ARGUMENT |
| RaytracingAccelerationStructure / AccelStructRead、Write | AccelerationStructureRead、Write / ray shader 或 ASBuild | 固定 AS state，写后仍需 UAV ordering |
| GenericRead | VertexRead、UniformRead、IndexRead、ShaderRead、IndirectRead、CopyRead / 相应阶段并集 | GENERIC_READ |

StreamOut、ShadingRate、Video 名称仅保留显式 legacy adapter，不扩张当前 Access API。
RG 的 `EResourceUsage` 是执行声明，不能机械换成创建权限 `ETextureUsage/EBufferUsage`；其调用迁移属于 M14。

- Frontend RequireAccess 复用 M4 state packet、Handle/Generation 与具体析构；后端校验资源描述符、queue 与范围。
- View 绑定转换一次 Access/Stage，保持 immutable native snapshot、精确 mip/layer/aspect 和原 retain/descriptor 协议。
- Buffer wrapper 负责 recording-local Upload version 与 Upload/Readback/AS 固定 state；不能绕过 wrapper 访问可变 base allocation。
- Tracker first/current、Queue overlay、成功 Signal 后 commit、销毁回调与 Fence retirement 沿用 M2/M3；enum 不复制 native bits。
- 生产仅一个 DIRECT Queue。OIDN wait 加入时已经完成；提交先所有 waits、再所有 lists、后所有 signals。本批次内部 signal→wait 会死锁，不能把现有逃生接口解释成多 Queue scheduler。
- native fixture 显式 COPY→COMPUTE→DIRECT Fence Wait/Signal、COMMON handoff；CPU 只等待最终 consumer。此证据不代表生产多 Queue 支持。
- 生产 Copy 存在于上传、readback、counter，没有通用 Copy/Resolve packet。native Resolve/Discard fixture 不冒充新生产命令。
- M7 已有独立 Render attachment DTO；legacy clear 由 frontend 生成，store/discard 仍是未消费的 metadata。新 RHI DTO/native converter 是 M14 接缝，不能宣称旧路径已实现 store 行为。
- FrameDebugger barrier decoder 含 native bits，但尚无 RecordBarrier producer。未来接通时应明确 payload；当前不猜测并修改未使用的 decoder。
