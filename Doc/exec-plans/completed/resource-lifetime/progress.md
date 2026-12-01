# Resource Lifetime progress

## Current Milestone
Completed — M1 / M2 Accepted，已完成最终构建、原生功能及场景往返验收。

## Progress
- [x] 阅读附件、architecture index、render-graph、UI contract、现有 Analyzer / Canvas。
- [x] 记录工作区已有修改；分工 Engine snapshot 和 Editor CPU model。
- [x] M1 数据与 CPU 验证：compiler 2035 checks / model 33 checks。
- [x] M2 native UI、构建和运行验证；私有实例正常关闭（exit0）。

## Decision Log
- 附件只作为布局/交互参考，其中 mock heap/aliasing 数据不进入实现。
- 复用 GraphicsAnalyzerModel 与现有 Live/Captured 来源，不增加独立调试器 owner。
- 使用现有 UIElement 自绘时间轴并按可见行/列裁剪，避免引入 ImGui 后端。

## Surprises & Discoveries
- 当前 compiler version lifetime 未完整表达 import-only/write-only 的两端。
- 原有 live 快照与新增 lifetime 按需开关需区分，避免给关闭工具增加分配。
- 首次搜索框需 SetContent({},false)，否则 InputBlock 默认文本隐藏所有资源；已修复并原生验证默认36/36行。
- 隔离 shader 副本需复制共享 ShaderInterop.h 的真实相对依赖；首轮黑图只完成传输，不算视觉通过。
- Start-Process Hidden 会隐藏首次 ShowWindow；测试 helper 由只读 chrome 获取已验证 PID 的主 HWND 后展示。
- 最终增量链接出现 LNK1201 写旧 Editor.pdb 失败；磁盘剩余79.6 GB，重试仍失败，保留旧PDB到F任务backup后重新生成成功。

## Validation
M1 Debug smoke build PASS；CompilerSmoke 2035 checks，ModelSmoke 33 checks（1000 resources / 200 passes / 200000 accesses，模型构建70.08 ms，Debug单次）。
手工 fixture total112 B / peak96 B；版本去重、Imported排除、BC/3D mip estimate、recompile/EndFrame值独立均通过。
日志：F:/AiluEngine/TestArtifacts/ResourceLifetime/20261130-01/{m1-build,compiler-smoke,model-smoke}.log。
首轮 model target 因 CoreType inline assertion 缺链接失败，已链接 Engine 后通过；不计为产品算法失败。
HTML 本地文件浏览器渲染被 URL protocol policy 拒绝，未绕过；已读取附件源码，只能验证原生 UI 与其布局语义，不能声称逐像素对照。
M2 Editor build PASS（最终日志 m2-recreated-pdb-build.log）；共享导航181 checks / Canvas回归4495 checks PASS。
私有 native-02：probe/navigation/filters/themes/selection 均PASS；截图非空sanity与root图像审查分开。
实际36 resources、14 transient、estimated total25.96 MiB、peak19.69 MiB P12；共享resource/pass/access/boundary/version保持。
Light/Dark 原生时间轴与曲线、R/W/RW形状及Inspector已看图；主题往返几何一致。未做HTML逐像素比较。
Live阶段 PASS：多个不同frame/execution保留_GBuffer0；P0筛选36→3个Imported，逻辑瞬态需求为0，统计不随筛选改变。
Main → M2Subresources 场景往返、连续新快照及旧选择清除 PASS；恢复原场景GUID，两个scene SHA256不变。
完整1920×1080 native host的Light/Dark往返 PASS（themes-full），结束恢复主题和host尺寸。
最终仅将状态栏Live计数明确标为Live transient，已Debug构建通过（m2-label-fresh-pdb-build.log）。原生截图先于此文字澄清，几何/交互无变化。
最终Editor SHA256：191AED5C897C843A91FEB331B9D00BE58E089CDA52B43126F4401D7A37A35251。
两个私有host均正常退出code0；未操作其他Editor会话。详情见 validation.md。
最终补齐ModelSmoke单独target的runtime DLL复制；独立构建和33 checks运行复验通过（model-runtime-dependencies-*日志）。

## Blockers
暂无。

## Next Step
无必需实现步骤。未来获取真实GPU allocation telemetry后再扩展Physical Memory View。

## Outcomes
原生Resource Lifetime已接入Graphics Analyzer。实现、CPU/编译、当前范围原生功能与两主题显示验收完成。
1000×200是compiler/model压力场景；没有声称1000资源UI的帧率预算。关闭gate无新增DTO分配为源码证据，未做性能A/B或allocator trace。
