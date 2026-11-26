# M3 — 引擎集成、可视化及固定点集验收

#### M3.1 构建入口与模式

优先复用现有 Surfel 编辑器面板或 Debug UI，提供最小入口：

```text
Placement Mode: CPU Static（若 GPU 路径仍存在，可显式切换）
Sample Spacing: 0.2
Seed: 2026（可选 UI 字段；至少可通过配置修改）
[Rebuild Surfels]
Show Surfel Disks
Debug Disk Radius（可选，复用现有参数）
Build Status / Candidate Count / Surfel Count / Build Time
```

不要求新增完整 Editor 工具系统。如果已有入口能够接受配置并触发重建，只增加必要字段或按钮。

CPU 点集的所有权与运行语义：

- 按下 Rebuild 时对当前静态场景快照执行 M1 + M2。
- 构建结果先保存在临时容器中；完整成功、满足容量检查后，再通过现有安全入口替换活动点集。
- 构建失败时保留旧有效点集并明确标记为旧结果；如果旧点集属于已卸载场景，则必须失效而不是继续使用。
- 替换几何时通过已有 Reset / 初始化机制清除旧索引对应的光照历史，避免继承不匹配的数据；只允许必要的生命周期接入，不改动积分公式、采样策略或其他 GI 算法。
- 静态场景几何、实例变换、采样配置变化后，需要显式重建（可提示数据过期）；第一版不做实时跟踪更新。
- 场景卸载时复用已有生命周期清理；不得持有失效 Mesh 指针。
- 静态模式中禁止 GPU 放置或回收改写位置、几何法线、数量和索引。如果积分 Pass 需要写入光照字段，保留其正常更新行为。

#### M3.2 最小 Debug 可视化

| Debug 项 | 要求 |
| --- | --- |
| Surfel Disk | 复用既有圆盘绘制；方向由几何法线决定 |
| Normal | 使用现有法线线段显示能力；若无，则以 CPU 数值检查为主 |
| Surface ID（可选） | 颜色区分 CPU 表面分组，便于查找错误合并 |
| Coverage / Nearest Distance | 至少提供 CPU 测试数值报告；若已有合适 Debug 能力，可显示抽样点及空洞 |
| Counts / Time | 显示候选点数、最终点数、构建耗时及失败原因 |

Debug Disk Radius 仅用于视觉表示，不用于真实光照覆盖率判断。圆盘不相接并不必然代表采样存在空洞，圆盘重叠也不必然代表错误。切换 Disk Radius 后，最终 Surfel 数据及空间排斥结果必须保持不变。

#### M3.3 GPU 数据交接

优先保持当前 Surfel Buffer 和 Shader 结构不变。典型需要交接：

```text
Surfel Index      -> 接受顺序中的稳定索引
World Position    -> 源三角形表面位置（无射线原点偏移）
Geometric Normal  -> 单位几何法线
Sample Spacing    -> h（如已有 Buffer 存储相应字段）
Debug Disk Radius -> 仅 Debug 绘制，不应写入或改变其他半径语义
Surface ID        -> CPU 元数据；现有 GPU 有对应需求时才上传
```

光线追踪自相交偏移属于后续 Trace 阶段，不能提前将 Surfel 从几何表面推离。若当前 GPU 字段 `radius` 语义与这里不同，Agent 必须查明并保持已有消费方语义，不能直接把 debug 半径填进去。

放置完成后，建议记录固定几何字段的逐字段 checksum（不要直接哈希含未初始化 padding 的结构体），在若干帧后检查其不变。可使用现有调试读回或独立验证路径；若无法读取 GPU 点集，应通过可核查的写入路径和资源生命周期证明静态几何不被重排，并明确说明验证局限。不得为此构造通用 GPU Readback 系统。

#### M3 Acceptance Criteria

- [x] 在一个实际小型场景中通过显式入口触发 CPU 放置并显示 Surfel Disk；场景扫描失败时不可将 M3 标为通过。
- [x] 场景静止时连续至少 120 帧，几何 Surfel 数量、位置、法线、索引保持不变；相机移动也不改变固定点集。
- [x] 改变光源、曝光或 Debug Disk Radius 不触发放置变化。
- [x] 相同配置重新构建结果一致；改变 h 后采样密度合理变化（不要求随机贪心点集严格单调）。
- [x] 在有 GPU 放置路径的情况下，切换 CPU Static 模式后 GPU 不再生成或回收固定几何点集。
- [x] 如现有 GI 消费方可用，固定点集能通过原有上传接口进入现有 Buffer；若被其他模块阻塞，记录失败原因，不得宣称端到端完成。
- [x] 失败重建、场景切换、场景卸载不会产生无效引用或残缺点集。
- [x] 编译通过，M1/M2 测试继续通过，无非目标模块重构。

## 实施与验收证据

2026-11-26 Passed。见 [progress.md](progress.md) 的 M3 Acceptance / Final Outcomes。GPU placement 与 GI lighting 不存在，相应互斥/消费方检查为 N/A；Debug Host 的真实上传/显示已通过。
