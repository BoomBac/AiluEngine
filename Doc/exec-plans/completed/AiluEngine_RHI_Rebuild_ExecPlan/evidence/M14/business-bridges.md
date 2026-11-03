# M14 business resource bridges

## Purpose / Scope / Non-goals

审计 T14.2 的 Material、Compute、Texture Asset 与新 Device 类型之间的实际接缝；只修复确认的正确性遗漏。
不重写资产、Shader、RenderGraph 调度，不修改 Shader 着色算法，不为迁移新增 owner 或全局 registry。
本记录为小型定向证据；全阶段状态和验收结论以 `../../progress.md` 与最终验证汇总为准。

## Architecture Constraints / Baseline / Target Outcome

- Render/Assets 继续拥有 CPU 像素、文件解码、资产 GUID/revision 和 Material authoring 数据。
- 沿用 GpuResourceRegistry handle/generation、录制与提交时的 native ownership、现有 Fence 退役。
- 旧业务入口允许薄适配；物理 Device Texture 不隐式获得 legacy default views。
- M7–M13 已有物理描述、typed views、BindingLayout/BindingSet、Sampler cache 与 Device 边界；这些是基线，不能重标为本轮新 DLL 已复跑。
- 目标：保留现有 wrapper 业务路径，并使不兼容的新旧入口明确拒绝；显式 typed 入口仍能实际执行。

## Relevant Files

| File | Actual responsibility |
|---|---|
| `Engine/Src/Render/Texture.cpp` | CPU 像素、Texture2D/Texture3D/CubeMap/RenderTexture authoring 与 legacy 工厂 |
| `Engine/Inc/Render/LegacyTexture.h` | legacy DTO → canonical physical description，附件 policy 分离 |
| `Engine/Src/Render/Material.cpp` | 资产引用刷新、材质属性、采样策略与 draw snapshot |
| `Engine/Src/Render/Shader.cpp` | 反射类型兼容、Compute setter 与 dispatch snapshot |
| `Engine/Src/RHI/DX12/D3DDevice.cpp` / `D3DDeviceTexture.cpp` | context-owned Device 创建与无隐式 default views 的物理 Texture |
| `Engine/Src/RHI/DX12/D3DShader.cpp` / `D3DCommandBuffer.cpp` | native replay、typed BindingSet/View 绑定 |
| `Test/RhiBusinessBridgeValidation.h` | 本轮定向正确性回归 |
| `Test/ShaderPsoIdentitySmoke.cpp` | 既有同指针 Shader 重编译、快照与 pass 重排回归 |

## Milestones / Current Milestone / Progress

当前仅 M14/T14.2。审计、最小生产修复和定向夹具已完成；编译、Debug/GBV、独立像素分析与阶段关闭由主代理统一执行。

实际依赖表：

| Entry | Data flow / ownership |
|---|---|
| Texture authoring / assets | CPU 像素与 loader 位于 Render/Assets；legacy DTO 经适配器成为物理 desc，再由 DX12 factory 分配 |
| `Material::SetTexture` | 保存资产 handle 与 wrapper 引用；`CaptureDrawState` 根据反射校验并捕获 GpuResourceHandle/DataVersion；native replay 不重新读取材质可变属性 |
| Material sampling | `GetTextureSamplerIndex` → `ToRhiSamplerDesc` → context-owned 不可变 sampler cache；Texture `SamplerRevision` 使帧属性缓存失效 |
| Compute setters | property/kernel map → `CaptureDispatchState` → 反射 layout、Handle/DataVersion、精确 legacy view selector → native replay → 现有 typed view cache |
| Physical Device Texture | `Device().CreateTexture` → `D3DDeviceTexture` → 显式 `CreateView` / `BindBindingSet`；不提供 legacy wrapper 默认视图 |
| Asset publication | AssetRegistry 发布新 revision → Material listener 标脏 → `RefreshAssetReferences` → 旧 Shader 注销后切换至新强引用 |

## Decision Log / Surprises & Discoveries

发现新 Device 的物理 3D Texture 继承 `Texture`，并非旧 `Texture3D`。
五类旧 Compute setter 仅凭 `Dimension()==kTex3D` 就解引用 `dynamic_cast<Texture3D *>`，因此物理纹理可触发空指针。
旧 snapshot replay 也以 `Texture3D` wrapper 解释该资源，不能只让 setter 侥幸越过错误。

在 `Shader.cpp` 添加 checked legacy depth 查询，并让旧反射 3D 兼容检查要求真实 `Texture3D`。
不增加 backend 类型依赖、不改变序列化/反射布局、不新增资源 owner；明确要求物理 3D Texture 使用 typed ViewHandle。
`BindBindingSet` 不经旧反射 wrapper 检查，因此保留物理 3D typed binding 能力。

## Validation

- 源码检查：`git diff --check` 通过；生产改动仅 `Shader.cpp` 的 helper、兼容检查与五处安全查询。
- 旧 DLL RED：夹具首先检查物理 3D 不是 legacy wrapper binding，避免先触发空指针；主代理已确认旧 DLL 在该断言失败，原始结果保存在本轮 F 盘证据树。
- `business-bridge-green-01` 的 typed/legacy volume 检查通过后，首次 Material Draw 因夹具未调用 `FrameResourceManager::NewFrame` 而访问空 active allocator。
  保留该 AV/crash.log；按真实 `RenderPipeline::Render` 和既有 Binding fixture 的初始化顺序，在首次材质捕获前激活原 frame slot/allocator，未修改生产代码。
- `BUSINESS-BRIDGE` 入口为 `Tests::RunBusinessBridgeValidation(directory)`。
- 既有 `PathTracingDenoiserSmoke` 在 profiler ON 下因未初始化 TimeMgr 触发 `0x80000003`。
  `cpu-final-01/PathTracingDenoiserSmoke/FileAppender_log.txt` 明确记录 `TimeMgr.cpp:31 s_time_mgr != nullptr`；主代理的旧 DLL `denoiser-baseline-control` 同样失败。
  该 CPU-only fixture 新增 LogMgr/TimeMgr RAII 初始化与逆序释放，scope 先于 graph/host 构造、晚于它们析构；不调用依赖 GraphicsContext 的 `Profiler::Initialize`。
  同时删除旧的 Reserved Handle dummy workaround，并直接检查第一个真实 graph handle 有效；生产代码未因该 fixture 失败改动，修正等待统一重编与 CPU 复测。
- 夹具逐项检查五种旧 setter 抛出 `invalid_argument`，typed 3D UAV-write → SRV-read 和正常 legacy 3D 两条实际 GPU 路径各读回四个 float words。
- 两次 AssetRegistry 新 Shader 对象发布，每次真实旧 Draw 已提交并被独立 GPU Fence gate 保持在途；Material 刷新并释放旧 caller owner 后放行，验证旧颜色，再验证新 Draw 新颜色。
- 四份 raster CSV 共 64 pixels / 256 channels；两份 volume CSV 各四个 words。成功时输出 `business-bridge-summary.json`，记录 checks、6 GPU cases、两次 publication / in-flight replacement 与空 failures。

覆盖边界：这两次发布属于新 Shader 对象的 AssetRegistry revision 切换，**不是同指针 `Shader::Compile` 修改/重排 pass**。
夹具直接发布 registry 而不创建 Asset 文档链接，每次刷新后恢复同一 `SetShaderGuid`，与既有 MaterialShaderLifetimeSmoke 的直接发布约定一致。
同指针重编译、失败回退和 pass 重排由既有 `ShaderPsoIdentitySmoke` 另行运行；不能由本夹具替代。
GPU 数值回归不等同完整 Editor 热加载交互、视觉审美或性能验收。

## Known Follow-ups

主代理继续 M14 的实际 Editor、多窗口、外部 SDK 和 RG 验收；所有证据保持 DLL SHA/version 绑定。
独立交叉审查发现 legacy Texture 在上传前的 `GetPhysicalTextureDesc` 仍为默认值。
RG owner 已为四种 legacy wrapper 构造及 Texture2D ReCreate 准备物理 desc，并将 Import 身份映射发布移至元数据验证之后；新增 pre-Apply 导入回归。
这些增量由主代理统一构建验证，本记录不提前标记通过；本审查未修改对方生产代码。

## Outcomes / Resume Protocol

这里只记录已核对调用关系、修复与夹具语义；不单独标记 M14 PASSED。
恢复时先读取全局 README/progress/M14，再查看本记录与 F 盘最终 summary；勿将旧 RED、源码审计或其他版本的结果写成最终 DLL 验证通过。
