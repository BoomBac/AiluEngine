# 启动 Shader Compile Notification 队列边界溢出

2026-12-25，BoomBac，DX12 Debug。新增第三个雪材质专用 variant 触发本来已经接近上限的 shader ready notification 队列。无关 shader `ssr_resolve.alasset` 初始化报错：`GraphicsPipelineStateMgr::OnShaderCompiled` 发现已有 256 条通知，抛出 overflow_error；首帧之前才消费。即使暖 shader artifact 仍复现，因为发布已编译 variant 一样会发通知。不能把该批的 SSR Trace 当作完整 SSR Resolve 功能验收。

修复仅在 `Renderer::Renderer()` 初始化入口、RenderDefaults 资产加载完成后调用既有 `GraphicsContext::ProcessPendingShaderUpdates()`，通过其原有 submission pause 与 Main 单消费者契约，先清空已有有限队列，再开始各渲染 feature 的 shader 加载。容量256、溢出保护、每帧更新逻辑均不变。不增加任何 Frame GPU pass；不假设无限容量或在生产者线程等待消费者。

before：7 个后台 Native Editor RPC 返回但日志都有 4 次 queue overflow 提示（两次抛出、两次 asset load failure），首帧处理256；SSR trace 存在、Resolve 缺失。
after：新隔离项目没有历史项目 shader artifact，首次启动实测两批处理238+28条，零溢出；到实际SSR Trace .01485ms 和 SSR Resolve .01794ms（1280×720）。Debug 增量只重编 Renderer.cpp/link，退出0。源路径和原始日志留 F:/AiluEngine/TestArtifacts/SnowSurfaceOpticsV3_20261225/ColdValidation/Runs/Cold_V3SSR/user/FileAppender_log.txt。

后续若 RenderDefaults 单批本身超过256，应继续在其独立安全阶段建立生产/消费边界，不以不断增大公共容量掩盖。此次未修改 ShaderInterop/header，不涉及 Vulkan。
