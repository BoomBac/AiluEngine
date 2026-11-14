# M0 — 关闭静态连续性遗留验收

## Purpose / Scope

关闭旧单阶段记录未达到的同位 50% 改善目标，建立后续阶段可直接复用的静态质量与成本基线。
仅修改已有点分布、继承和重建中证据指向的剩余问题；不提前实现动态 owner 或多次反射。

## Entry / Relevant Files

读取旧报告和当前 SurfelGI.h/.cpp、surfel_common.hlsli、surfel_placement.hlsl、deferred_lighting.hlsl。
核对 Test/TaaEditorAcceptanceClient.mjs、原 artifacts 的 run/analyze/seal 脚本，复用机制而非照搬机器路径/旧 binary。

## Implementation

1. 绑定当前 diff 和 binary/shader SHA。场景为用户指定的 `03_Shadow_Blocker.almap` 隔离副本，保持 spacing=3、4 rays、4096 updates。
2. 延续 768×384、AA/SR off、显式重建池后预热 300 帧、800 连续帧完整往返；记录实际相机姿态、engine_frame 和恢复结果。
   运行至少三次独立初始化，避免把一次原子分配/采样排列的好结果当作稳定修复。固定曝光、灯光、路径、布局和 capture 负载。
3. 分离并测量：稀疏空间插值偏差、点分布改变、样本成熟度/继承偏差、过滤尺度变化与 PNG 量化。
   使用原生 HDR 和同世界位置 ROI，必要时只在隔离副本增加诊断输出；不要用未经生效确认的热重载图像作证。
4. 只依据主导因素实现最小修正。不能靠提高曝光、修改场景密度、延长 after-only 预热或继续增大现有六-cell 下限过关。
   用固定样本/冻结分布或高样本控制区分算法误差与随机变化；测试控制不得成为默认运行时全局开关。
5. 提供可重复的 capture/分析入口和明确夹具来源。新增持久测试仅检查实际失效契约，不在 CPU 复制 shader 公式充当验证。
6. 同时记录 current 的 Surfel 各 pass GPU 时间、CPU 提取/失效时间、点数、查询候选数、内存、实际帧率，供 M7 同配置比较。

## Validation / Acceptance Criteria

- 定向 shader/最小相关检查成功；`cmake --build --preset build-debug` 成功；所有有效 capture 完整且覆盖全路径，无帧缺口。
- 原 ROI x=[300,468), y=[110,195) 的同位 RGB RMS，三次运行中位数 **≤1.306868**（2.613736 的 50%）；最差运行 **≤1.468584**。
  原比较和当前实现均需封存；如二进制/配置变化使旧数字不可直接比较，先在新条件下重跑匹配的 before，保留旧门槛及新映射理由。
- 配准运动相邻 RMS 中位数 ≤0.16，最差帧对 RMS ≤0.40；静态相邻最大变化 ≤1/255；原定义暗斑像素数保持 0。
- 原生 HDR 变化方向与 PNG 一致，无 NaN/Inf；挡板、直接阴影和颜色串染不消失。
- 开始实现前固定额外的间接光边缘/颜色边界 ROI；相对当前固定版本，细节对比不能再下降超过 5%，不能用整体抹平换指标。
- 列明配准误差、三次原始结果与中位数、实际帧率和未测试路径；source/build/capture/image/performance 分开判定。

## Exit / Handoff

只有全部门槛有证据才将 M0 标 Passed，同时将旧单阶段记录的遗留项关联到本次结论。
否则保持 Partial，精确记录残差和原因。更新 progress 与相关架构事实，检查 diff，然后在阶段门槛处交付；不启动 M1。

## Validation Record — 2026-11-08

**Passed，限上述固定场景/路径/指标。** 完整运行、版本、失败实验与成本记录：
[report.md](F:/AiluEngine/TestArtifacts/surfel_reliability/m0/20261108_01/report.md)。

- 最终修改：加权切平面梯度修正采样中心偏移；稀疏/退化邻域回退常量估计，方差约束保持微小权重连续；
  显示照度使用 0.25/update 滤波，独立追踪均值与继承 donor 不受滤波反馈影响。增加一个 CPU 失效签名 scope。
- 当前同 binary 匹配基线三次同位：1.535713 / 1.561481 / 1.392612；修复：1.242675 / 1.255057 / 1.353714。
  中位 1.255057、最差 1.353714，均满足原门槛；原 2.613736 仅作为冻结绝对目标，不宣称跨 binary 的严格 A/B。
- 最终配准整体相邻 RMS：0.087339 / 0.087194 / 0.084808；最差帧对：0.182696 / 0.187270 / 0.179594。
  静态最大相邻变化 1/255，暗斑像素 0；原生 HDR finite 且同方向改善；全部 2400 运动帧连续并覆盖完整路径。
- 冻结细节 ROI 不变；同帧同池分别计算原常量/未滤波与新重建/滤波值，六姿态最小对比保留率 97.535%。
  独立布局的弱对比随机性已用同帧控制隔离，未修改 95% 阈值。
- 九项真实 GPU 重建夹具及放大差值连续性夹具通过。DXC 29 compute + deferred pixel 通过；最终 Debug build exit 0。
- 完整起终点和三组最差帧对已检查；挡板、直接阴影、红色串染保留。此为自动路径的捕获图像验收，不代表用户手动交互验收。
- 三个 GPU 快照及 301 帧 CPU profile 已封存；capture 路径约 53.3–54.8 FPS，无 capture 的带 profiler 均值约 67.0 FPS。
  候选数采用 GPU 独立输出；内存记录为逻辑 descriptor payload，不代表物理 VRAM。详见报告限制。
- 原场景 SHA 不变；隔离 Editor 关闭、私有 shader 恢复。后续为 M1，本次未启动。
