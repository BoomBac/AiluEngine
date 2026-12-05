# S2-M3 · 动画预览、Contact Sheet 与素材使用闭环

## Purpose / Scope

让 Agent 能查询/使用已有骨骼动画、裁剪可复用片段、采样预览和生成真实截图序列，兼顾 CPU 数值和视觉证据。完成 Animation 领域 E2E。禁止引入新的渲染/求值路径或自动生成骨骼动作。

## Relevant Files

`Editor/**/Editors/AnimationClipEditor.*`, `AnimationControllerEditor.*`, BlendSpace editor/preview 实际入口，现有 importer/AnimationClipArtifact/AssetHandler，`AnimationSystem`、Skeleton/Sprite binding、`ViewCaptureService` 与 `render.capture_view*`。先阅读 `.agents/skills/ailu-render-frame-validation/SKILL.md`；涉及编辑器 UI 改动先读 UI design/layout 与 visual validation。

## Implementation

### 1. 素材查询与导入/裁剪

现有 importer 已支持的骨骼动画源文件通过现有导入管线导入；Agent 通过 `asset.query/inspect` 得到 Clip names、duration、skeleton identity、track/event summary、适用角色。不重写 FBX importer，不接受任意外部绝对路径；素材位于 task project 的授权路径。多个 take 用明确选择，不静默取第一项。

裁剪已有 Clip 使用现有可编辑数据与 artifact builder，输入 source GUID、start/end seconds、目标 URI、loop 语义（属于 Controller state 则不复制）、事件处理规则。检查范围、有限值、至少有效时长。保留 skeleton/binding，边界处按实际 sampler 求值插入必要关键帧，重定位时间及范围内事件，避免损坏 root motion/关键帧。若源资产只保留已压缩不可编辑数据，优先复用正式 importer 的区间选项或可靠解码/重采样；明确精度限制，不能编造未支持通道。源资产不变，输出是可保存/可 Cook 的真实新资产；无支持的输入明确报 unsupported。

### 2. 预览服务

复用 existing Animation editor preview scene/instance、现有 evaluate/sampler 和 capture receipt；如逻辑绑在窗口，将必要部分提取为小型 editor-owned preview session，不新增全局 PreviewManager。允许指定 asset GUID + 可选 skeleton/preview mesh，sample times（seconds 或明确 normalized）、camera/分辨率（限制数量/尺寸）。单 Clip 和 Controller state/BlendSpace sample（参数）使用实际 runtime evaluator。Preview 不进入用户 active scene，不执行未知 gameplay Lua、修改资产或污染 runtime Animator；关闭释放资源和临时 scene。

建议 `animation.preview` / 现有等价入口：提交 times 数组、返回请求 ID；每个采样结果含实际 sample time、pose/frame summary、camera/resolution、capture frame/request ID、file path/hash、status。读取沿用 `render.capture_view_read` 或实际 capture 工具，不在 RPC 主线程等待 GPU fence 阻塞整个 Editor。限制最大 samples（例如 8）及总像素/字节；失败/超时可取消，清理临时资源。GPU 路径按 wrapper 锁串行。

Contact Sheet 可由测试/CLI 在已捕获 PNG 上拼接并添加时间标签；不需要新的引擎纹理拼版模块。必须是真实引擎渲染，而非 SVG、静态占位图或模型生成图。保存 source PNG 与 metadata 供定位。

### 3. Preview 验证和领域工作流

准备一份合法授权 3D 角色+Skeleton Clip，以及小型 Sprite flipbook（允许程序化简单测试图，不从网络盲下素材）。先锁定采样时间（0/25/50/75/100%）和独立 oracle（骨骼/关键帧位置容差、Sprite index、事件、root motion；视觉证据独立）。同时测试 source clip 与裁剪后的同一相对 sample time 对齐；避免 loop end wrap 导致错误 oracle。

真实公开接口从空项目：导入/定位素材 → 创建 Clip/Controller/BlendSpace → Animator binding → 预览 → Play 固定步回放 → 注入错误 transition/事件 → inspect/repair → 复测 → save/reload。不能通过 C++ 特例样例替代公开 authoring API。

## Validation / Acceptance Criteria

Owner evidence complete; formal Integration M3 PASS approved_shared_commit by04e80bc3/e293588f. See m3-acceptance.md for exact receipts, contexts and limitations.

- [x] 已有动画素材查询/导入和裁剪成功，正确保留时长、边界 pose、事件、skeleton/root motion；无效范围/不支持输入不会改源资产或留下半产物。
- [x] 2D/3D 多时间采样真实 capture，PNG 与实际 sample time/asset revision/request id 对应，预览关闭释放资源；CPU pose/frame oracle PASS，截图独立视觉核对 PASS。
- [x] 预览不修改源资产、dirty editor 工作副本、运行角色状态；失败/取消/重复预览无 stale handle 或资源泄漏。
- [x] 从公开 Automation/MCP 创建真实资产、使用 Lua 驱动，受控缺陷修复前失败/后 PASS，保存后新进程重载。关联资产能进入 BuildAssetGraph/Cook 依赖闭包。
- [x] 相关 Animation/Asset/Script smoke、实际 capture/visual 证据、build-debug PASS；不把 capture transport 当视觉验收。

## Outcomes / Resume Protocol

交付短维护者指南（API/Owner/Lifetime/Threading/Data Flow/Asset deps/错误/验证）、三个 milestone commit、独立回放和 preview 报告、shared glue 请求。记录暂不支持的素材格式/复杂 retargeting 等。M3 PASS 后停止扩展，通知集成者。
