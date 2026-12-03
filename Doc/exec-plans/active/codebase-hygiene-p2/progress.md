# Progress

## Current Milestone
M5 — ReadyForUserValidation。Editor 职责拆分、UITheme 和头依赖清理的实现、Debug 与自动回归完成，见 [M5](m5-editor-modules-and-headers.md)。M4 已通过。
恢复入口：[2026-12-02 交接](handoff-2026-12-02.md)。该交接保留暂停时历史状态，当前状态以本文件为准。

## Progress
- [x] 核对 master、上一轮报告和审计 P2 边界。
- [x] 分配无冲突子任务：纹理解码；枚举/Shader/工具；预览和线框。
- [x] benchmark manifest 收敛实现；注册 API 已核实并转入独立 M2。
- [x] Debug 构建、相关 CPU 回归、五项离屏渲染、双主题原生预览和最终 paired Player 运行验收。
- [x] M1 最终 Git 差异审阅/格式检查：独立对象缓存恢复完整查询，检查 exit 0，关键入口独立审阅未发现阻塞问题。
- [x] M2 注册 API/owner 协同迁移，细节见 m2-resource-registration.md。
  Core/调用端与跨域 alias 卸载修复完成；最终 Debug、6 项 CPU、SDK 6 项、Player probe、内存 113+38 checks 通过。
- [x] M3 显式 default-view/counter owner、inventory 数据源和 texture view 策略收敛；生产 Debug、CPU、四项 DX12 和内存 119+38 checks 通过。
- [x] M4 canonical 创建请求、FrameResource/RenderGraph/temporary RT pool 与旧物理桥退役；Debug、24 项回归及独立图像对照通过。
- [x] M5 Editor 职责拆分、UITheme 与 ResourceMgr 头依赖清理；最终 Debug、独立静态审阅与 12 项非交互回归通过。
- [ ] M5 用户交互验收：Launcher 关闭/Esc/项目交接、Dock 拖拽/布局保存、Common 调试窗开关和 Light/Dark 主题往返。

## Decision Log
- 2026-12-03 M5：保持 EditorApp owner 和原 static 调试状态存储期，按 UI/handoff、Dock、ImGui 职责拆翻译单元；UITheme 只删除十个确证无调用 setter，保留序列化 maps。
- 2026-12-03 M4：保留资产/authoring DTO 与 format/sampler 序列化转换；pool/backend 仅消费 canonical physical/view/lease 契约，删除两个旧物理桥头文件和有损 graph 旧查询。
- M4 最终测试重建仅重编 Engine 的 BuildIdentity 元数据与 RhiValidation 测试入口；首轮和复验分别记录实际 DLL 哈希，不混称完全相同二进制。
- 后续恢复：明确 Git 阻塞是原 .git/objects/pack/pack-66da3d1597f0d57df745a573adb692fca5a139ce.pack 云端召回读取。
  F 盘独立缓存复制 8560 个 loose 对象（SHA 校验零错误）和 10 个可读 pack 文件，不移动原对象/索引/锁；使用同一 HEAD/工作区完成 Git 查询。
- 2026-12-02 恢复：先闭环交接中的五项未验收工作，集中修改后 Debug 编译，不提交或推送。
- 预览另有自遮挡缺陷：ForwardLit 透明 pass0 关闭深度写；单变量 A/B 证实后追加共用 Properties 的 opaque preview pass，两个调用端显式选 pass。
- Git provenance 查询无界等待实际阻塞构建；增加 15 秒超时，失败字段保持 unknown，未删除锁或操作其他任务进程。
- 2026-12-02：用户要求继续。先闭环上轮限制并推进 P2，保持主干修改与减少中间编译。
- 仓库缺少 Doc/exec-plans/TEMPLATE.md，按 AGENTS 必需章节创建拆分式计划。
- RegisterAsset 在锁内 Publish，listener 可在 slot 提交后抛异常；CreateAsset 覆盖与 MoveAsset 分别还有不同缓存更新路径。
  共享对象别名、稳定 Asset 指针与 render-thread 缓存 owner 需要独立验收，故注册 API 整体转 M2。

## Surprises & Discoveries
- M5 原生前置验证发现 M4 Texture3D authoring 工厂隐式 dimension 兼容回归，CDB 已定位；工厂创建/上传回归通过，非导出 DX12 构造入口通过静态审阅。M4 原阶段未运行完整 Editor，既有 native 数值证据不覆盖本缺陷。
- M4 扩展 TEXTURE-CPU 发现 BC CubeMap 创建失败的断言已过期；HEAD 已支持完整压缩块与尾 mip。测试改为独立六面/四 mip 块字节回读，保留随机写和逐像素编辑拒绝。
- 旧 ResourceMgr 注册 API 同时承担持久资产内部缓存与 transient 两类职责，不能仅重命名后删除。
- 独立 Shader wrapper 的 HLSL include 不继承材质 Properties metadata，导致 alpha/属性丢失；已删除试验 wrapper，使用同 Shader 多 pass。
- GridOff 切主题黑图曾被误判；逐像素对照确认仅正常黑背景，已撤回，不修改主题或缓存。

## Validation
M5 自动验证证据：F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m5/acceptance.json，状态 ReadyForUserValidation。
build-06 的 Editor/Harness/Player/AiluBuild 和相关 smoke targets 通过，build-07 复编最终 helper 修正后的 Editor/Harness 通过。
12 项非交互回归全通过：项目浏览/模板、Widget、constructor accounting、VolumetricFog、Inspector、三项 RHI 和两项内存测试。
TEXTURE-CPU 652 checks，内存 119+38 checks；三项 RHI 调试 errors=0、info_queue_poll 消息证据完整，未启用 GBV。
独立 SDK consumer /Zs 语法、公共 RHI 头边界和最终相关差异检查通过；不等同 SDK runtime 全矩阵或完整 Editor 交互验收。
用户接手的四组 UI 检查未自动执行，保持待验证；不覆盖历史失败记录。
M4 最终证据：F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261203-m4/acceptance.json。
相关 Debug targets 全部通过；24 项回归闭环（首轮 23 PASS/1 过期断言 FAIL 保留，修正测试后新目录复验 PASS）。
13 项 DX12 用例 errors=0、complete_message_evidence=true（info_queue_poll；未启用 GBV）；内存 119+38 checks。
pool fence/碰撞/lease、32 帧 graph 数值与状态有界、partial mip 重建、Device Release/重建及实际格式预览通过。
RG-UAV 四帧全像素精确匹配独立 oracle，且 DDS 与 M3 基线逐字节一致。未声明性能收益或人工 Editor 视觉验收。
以下保留 M1/M2/M3 历史验证和暂停时记录，不覆盖各阶段原始证据。
恢复验证见 [M1 恢复验收](m1-resume-validation.md)：最终 build-preview-10 的 Editor/Harness/package_player 通过。
最终 render-validation/run-03 五项 PASS；ui-production-pass-final 两轮双主题/原生输入/旋转/自遮挡 PASS；最终 paired Player probe 与三项模式拒绝 PASS。
CPU/Python 回归通过，早期 70 帧正式 Debug correctness PASS 保留确切二进制历史；最终 Git 差异审阅已在独立对象缓存恢复后完成。
下列记录为暂停时状态，后续复验结果以上述文档为准。
本轮编译与部分回归通过，但渲染与两个 CPU smoke 尚未闭环；上轮通过结果不自动代表本轮状态。
- E2eBenchmarkTests 44/44、CompareBenchmarkTests 17/17、BenchmarkCoreTests 10/10 通过。
- Engine/Res 文档预检发现 assetdb.alasset 是索引而非资产文档，已按 support file 处理；其余 169 个内置资产身份无冲突。
- 资产迁移 89 文件/111 处旧名；逐字节比对仅预期替换，重复 --check 零待改；迁移单测 7/7。
- Shader 工具真实 TypeScript typecheck、parser/unit、82 内置 HLSL、TextMate grammar 通过；HLSL 有两条既有 warning。
  网络安装受 ECONNRESET 限制，使用本地 TS 5.5.4 / Node types 18.19.42 / VSCode types 1.85.0；未执行真实 DXC/extension-host。
- build-01：ALL_BUILD/Engine/Editor 成功，Player POST_BUILD 因旧暂存资产重复 GUID 失败，整体 exit 1。
- 修复部署同步、工具 LogMgr 生命周期与 Player Engine DLL 复制后，build-02 相关目标全部通过，exit 0。
- 原生 manifest 6/6、AssetMigrationSmoke record 通过；Player 实际启动尚未执行。
- TextureExternalDecodeSmoke 首跑失败，HDR RGBE oracle 已修但未重编；CodebaseHygieneSmoke 缺 Enum 初始化崩溃，修复未落盘。
- 新二进制 Lit 对照通过，两种 Mesh 预览仍黑；纯 Wireframe 缺 producer，LitWireframe 丢底图，视觉验收均未通过。
- 暂停前独立 glTF 绕序反转 A/B 的两条预览数值测试通过；新图未目视验收、生产 importer 未改。证据和恢复边界见交接。

## Blockers
M5 当前无实现/自动验证阻塞；交互验收待用户反馈，计划保持 active。本轮本地 Git 查询可用；此前 OneDrive pack/对象缓存记录保留为历史，不假定缓存当前存在。
不得把原 pack 或零字节 index.lock 当作可删除垃圾；缓存路径和用法见 M2 文档与 resume-02/git-object-cache.json。

## Next Step
用户按 M5 清单验证 Launcher 关闭/Esc/项目交接、Dock 拖拽与布局保存、Common 调试窗开关和 Light/Dark 主题往返。
待用户反馈后更新阶段验收状态；全部门槛通过后再归档。

## Outcomes
M1/M2/M3/M4 已通过各自证据范围内的阶段门槛；M5 实现与自动验证完成，交互项由用户自测，新增兼容修复和历史失败独立记录。仍在 master，未提交或推送。
