# M2 — 局部失效与连续光照响应

## Purpose / Entry

M1 Passed。把几何/材质/灯光变化从单一全池签名拆为可解释的失效域，避免动态场景反复从零收敛。
局部性不能牺牲正确性：移动遮挡物会影响其包围盒之外的受光面。

## Relevant Files

SurfelGI.cpp::CalculateLightingSignature / AddRenderPasses / SurfelLightingPass、SceneRayTracingProxy、surfel_lighting.hlsl、M1 owner snapshot。

## Implementation

1. 建立变更分类：owner 几何/变换、材质辐射属性、局部灯、方向光、天空/环境、场景替换、shader/资源兼容性。
   复用现有 revision/dirty 数据，禁止每帧全 Scene 深扫描作为默认增量方案。
2. 保存旧/新 influence bounds 或依赖集合，覆盖几何直接变化、阴影可见性变化及射线可能到达的受光点。
   不得仅重置移动物体自身点或其 AABB 内点。依赖不可安全界定时允许保守扩大/全局重新评估，但必须记录原因与规模。
3. 区分“位置无效必须删除”“照度估计过时需要更新”“场景/布局不兼容必须全清”。未受影响点保留累计样本。
4. 连续变化使用有界历史/响应估计，防止持续场景运动使每帧都清空；离散严重变化允许 reset。
   无偏样本均值、继承种子、响应滤波和采样序列游标分别定义；累计均值的 1/N 不能无限拖慢变化响应。
   不把 sample_count 截断后直接复用为固定射线序列起点；避免反复采同一批方向。
5. 增加 feature-local 的异步统计快照：全清/局部失效原因、受影响数量、样本保留比例、最老更新时间。
   不引入每帧同步 GPU readback；仅为现有可诊断 owner 提供必要接口。

## Validation / Acceptance Criteria

- 两个隔离房间的局部材质/点光变化：独立 oracle 确认无依赖的房间样本历史保留，局部变更不引发全池清零。
- 移动遮挡板：包围盒之外的阴影/反射影响区正确更新；与重建池的同场景参考比较，不允许靠少更新得到“稳定”。
- 连续运动灯/物体 10 s：无逐帧全池 reset，亮度不周期性掉回初始值；报告更新域、响应曲线和噪声。
- 方向光/天空阶跃：允许全局更新，更新预算固定时，固定 ROI 在 1 s 内达到稳态变化量的 90%；稳态参考为相同场景高样本结果。
  本阶段以 60 Hz 参考运行、预算覆盖夹具活动点为条件；跨帧率/大池公平性由 M3 承担。
- scene switch、shader layout/revision 不兼容仍执行必要全清；禁用/启用不复用过期历史。
- 最小变化分类/历史生命周期检查、shader、Debug build、动态图像验证通过；M0/M1 必需回归通过。

## Exit

记录哪些变化可以局部处理、哪些必须全局处理以及 conservatism 的边界，不能笼统声称所有变化都局部化。
数据与代码契约同步到 architecture；全部门槛通过才 M2 Passed。

## Execution Record / Passed — 2026-11-08

Artifacts: `F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/`。

当前实现分类为：普通不透明材质的旧/新表面 bounds + GI 射程；点/聚光/矩形灯的旧/新 range + GI 射程；几何、alpha/custom、
方向光、天空、无有限射程的三角灯及超出 16 个区域的变化保守全域重新估计。全域重新估计保留显示照度与采样游标，并非全清。
场景、资源布局/采样射程、lighting compute artifact fingerprint 和重新启用执行全清。

64-byte lighting 布局复用两个 padding 为 sequence cursor/history count；静态均值、受影响后的最多 64-ray 响应估计、累计成熟度、
继承种子和显示滤波分别处理。受影响点移除旧继承种子，持续变化不重置 cursor/sample_count。未受影响点保持无偏累计均值。
该响应估计在受影响后持续使用，静态噪声/细节必须由回归证据限定；响应滤波仍按 update 次数，M3 未实现。

验证契约、相机、两个房间、世界/像素 ROI、60 Hz 固定模拟步、满覆盖预算和所有失败实验均保存在 artifacts。
已通过：变化分类 smoke、600 次 owner reuse smoke、34 shader entries、Debug build（首次 PDB 写失败在 native 退出后重试通过）。
有效 native_encoded 的 264 个无依赖房间点保留全部历史，11077 帧/InfoQueue 0/exit 0；天空初测达到目标。
方向光夹具的近零间接光不作为响应证明：源码确认默认方向为 -Y，需朝房间开口倾斜而非根据 +Z 猜测。最终动态图像/高样本/静态回归仍待闭合。

M2 最终 Passed；下列 Validation Record 替代以上执行过程中的临时状态。

## Validation Record — Passed

[完整报告](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/report.md) / [汇总](F:/AiluEngine/TestArtifacts/surfel_reliability/m2/20261108_01/summary.json)。

- 实现新增 `SurfelLightingChanges.h/.cpp`；修改 `SurfelGI.h/.cpp`、`CommonPasses.cpp`、lighting/common/placement shaders。
  `deferred_lighting.hlsl` 的保守混合门控修复了回归暴露的弱遮挡细节损失。
- 普通不透明材质不再使 owner 锚点失效；545 点全部保持，另一间有独立点光的房间 264 点完整保留样本。
- 默认 4 rays、全覆盖预算、固定 60 Hz 模拟步：连续灯/物体各 602 tick，不逐帧全清；方向光 39、天空 54 tick 达 90%。
- 挡板 AABB 外固定 ROI 对同场景重建池参考差 1.995%；完整曲线/噪声/图像均保留。
- 失败重编译保留旧兼容 Ready artifact 是既有 shader 契约，不能把它误测为无可用 shader；指纹不变且 545 点每 tick 仍新增 4 rays。
  重新启用及成功不同 artifact/恢复均按预期清历史。真正不可用 kernel 的查询门控有源码检查，未宣称无 PSO 运行认证。
- 分类 smoke、M1 600 reuse、Debug/DXC、M1 native/Editor oracle、M0 原静态与 95% 细节门槛全部通过。
  最终同位中位 1.290371，细节最低 99.480%；失败 79.230% 不覆盖。
- 最终 runtime Engine SHA `5be42a94b2773e59ca9fdeddeb9e3c3e0de1f2bc62c4f7eccb46ef6a8dd59673`；最终 shader 与全部源见 accepted-source manifest。
- 限制：几何/全局灯/天空/无界三角灯仍全域重新估计；响应模式有 64-ray 噪声平台；时间/预算、多视图、性能仍属于后续阶段。

本轮在 M2 交付，M3 未开始。
