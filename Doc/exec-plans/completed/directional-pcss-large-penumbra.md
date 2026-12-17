# Directional PCSS large penumbra

## Purpose / Scope / Non-goals

消除太阳角较大时 PCSS 的结构化条带和重复轮廓；保留静态 PCF/PCSS 选择与现有太阳角。
不新增 UI、阴影资源、时序历史或改变阴影投射几何。

## Architecture Constraints

ShadowSystem 拥有正交级联；shader 只读现有深度 array、矩阵、灯光角半径及相机常量。
保留接收面校正、Reversed Z、边界处理和 PCF 最小重建范围。不保存测试场景修改。

## Baseline / Target Outcome

当前 PCSS 每像素重复同一 32 点盘，搜索与过滤共用模式；用户截图的大半影显示重复轮廓。
目标为在 Highcourt 的相同视角/太阳角对照下消除可见结构，同时检查静止与移动稳定性。

## Relevant Files

- `Engine/Res/Shaders/hlsl/shadow.hlsli`
- `Doc/architecture/rendering.md`
- Editor: `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`
- Scene: `F:/AiluEngine/AiluTestProj/Assets/Castle/Highcourt.almap`
- Evidence: `F:/AiluEngine/TestArtifacts/pcss-large-penumbra-20261216-01/`

## Milestones / Current Milestone

单阶段：采集旧版基线，修改采样策略，完成 shader/Debug 构建和同场景图像对照。
接受标准：编译通过；实际 capture 内容正确；大半影条带/重复轮廓改善；报告静态和动态限制。
当前：完成，验收范围限于指定视角的图像对照与小幅位移。

## Progress

- [x] 检查源码、渲染架构和 capture 接口。
- [x] 获取 Highcourt 可复现基线并记录原始状态。
- [x] 实现采样修正并编译。
- [x] 图像/时序分析，恢复状态，检查 diff。

## Decision Log

- 先用实际场景验证，不把源码或编译通过等同视觉通过。
- 所有临时脚本、截图和日志使用 F 盘任务目录（遵循用户 artifact 规则）。
- 使用 64 点 blocker、128 点 filter 和不同的逐像素 IGN 旋转；保留静态 PCF/PCSS 宏。
- 补充 LightComponent 太阳角 Automation 字段以便可恢复的多太阳角验收，不新增 UI 或资产字段。

## Surprises & Discoveries

- 项目旧 editor_session 对应 pipe 已不存在；本次独立启动用户指定 Editor。
- `--scene` 的磁盘路径加载失败；`project://Castle/Highcourt.almap` 加载成功。
- `.xy` 为屏幕尺寸倒数，逐像素种子必须使用 `.zw`；第一次错误版本只作中间证据，最终证据在 `final/`。
- 24 帧捕获在移动命令生效前完成，不能作为移动验收；补采 96 连续帧实际只包含两种 pose。

## Validation

- PCSS/PCF × 两种深度约定 × 前向/延迟 shader 编译通过；最终 `.zw` 修正的四个 PCSS 组合重新通过。
- `cmake --build --preset build-debug` 通过。
- Highcourt、1408×832、SR Off、相同视角的 0.265°/3°/5° AA Off 每组 4 帧完成并检查实际图像。
- 大半影成排轮廓已打散，AA Off 残留细颗粒，TAA 下更平滑。`comparison-5deg.png` 为三栏对照。
- 按 capture_index 排序，manifest 连续；TAA 静止 8 帧，另有 96 帧含约 1.53 cm 单次位移。
- 运行时太阳角、相机、AA/SR 均恢复；未保存场景，本次 Editor 已关闭。最终源 shader 与验收快照 hash 一致。
- 指标和限制详见 `Doc/performance/2026/2026-12-16-directional-pcss-sampling.md`。

## Known Follow-ups / Outcomes

本阶段完成。最大逻辑采样数 64→192，未测量 GPU 时间；大角度无 AA 仍有空间噪声。
选定视角图像检查通过；不宣称所有级联、所有视角、连续扫视或长时间运动通过，也不是用户交互式视觉签收。

## Resume Protocol

读取本文、相关 architecture 段落、当前 shadow.hlsli 和任务 evidence。仅关闭本次 started-pid 对应进程；
恢复运行时相机和太阳参数，不保存测试场景。保留其它 dirty changes。
