# M3 — Virtual Memory / VAD / WDDM Forensics

## Purpose / Scope

将本次 WriteCombine 与 Private RW 的专项归因能力固化为 L3 后端。回答“哪一个虚拟地址范围由什么提交/映射事件产生、是否能关联驱动、设备或具体资源”。不尝试控制驱动内存管理，不强求全覆盖。

## Implementation

### T3.1 Virtual Memory Capture & Region Model

沿用 M0 已成功的采集方式、ETW provider/事件版本/过滤规则、VirtualQuery/VAD 查询、冻结和时序关联。记录真实 Windows/WDDM/驱动版本、会话配置、事件丢失数、capture window、process identity。

```powershell
memory_diag run --case <case_id> --level 3 --target virtual-memory --out <run_dir>
memory_diag run --case <case_id> --level 3 --target writecombine --out <run_dir>
memory_diag report --run <run_dir>
```

- 深度模式可启动前追踪；普通 attach 只可追溯窗口内的新事件，不宣称所有既有映射都具有 origin。
- `region` 保存 base/end（半开区间）、allocation base、state、type、protection（含 cache modifier）、commit/private/working set（来源不同则分别保存）、证据引用、采样时间。根据实际数据判断 per-region WS 是否可用，不能用地址大小代替 commit 或 WS。
- 对 reserve/commit/decommit/release、映射/取消映射、地址重用、部分提交、保护变化分别处理；不把同一 allocation 的子区间及 parent 重复计数。
- 只按证据区分 WriteCombine / 非 WriteCombine；其他保护属性保留。WriteCombine 是内存保护/缓存属性，不自动等价于 CPU Upload Heap、GPU resident 或 WDDM 实际显存容量。

### T3.2 Origin Attribution

将本次成功的 event→region matching 复用为独立离线函数：输入标准化 region 列表、VirtualAlloc/VAD/WDDM 事件、模块和调用栈、可选资源清单；输出分割后的互斥子区间及 origin candidates。

- 匹配键优先 PID+creation time、时间/lifetime、allocation handle / mapping ID（实际 provider 支持时）、地址区间与创建/释放事件；同一地址的不同 generation 不混用。handle 需限定作用域，不假定全局唯一。
- 大范围分配覆盖多个 region 时，以区间交集归因；只有实际证据支持部分提交字节分配时才给 exact bytes，否则标 correlated 或 unknown。多个候选/重叠事件保留歧义，不以“最接近时间”升级为 exact。
- 对 driver-origin、API caller、engine owner、native resource 各层分别输出证据，区分只定位到驱动与确实匹配资源的比例。没有资源名称/ID 时不得根据大小硬猜是 Shadow 或 GI。
- 输出 per-region origins、event mapping、coverage、unknown/residual、按 commit/WS 排名的来源；非驻留区域与已驻留区域分开。原始 WDDM allocation bytes、进程映射/提交、DXGI usage、引擎 resource logical bytes 不直接相加。

### T3.3 Capture lifecycle / Failures

- 沿用 M2 进程和冻结安全约束。ETW session 使用唯一名称、独立 artifact 目录；检测已有会话冲突，禁止停止他人 session。优先验证当前权限，无授权则 BLOCKED。
- 追踪有时间/文件大小限制，异常退出也清理自己开启的会话与临时配置；如果清理失败，明确输出具体人工恢复命令，不隐藏。
- 保留 loss/overflow、事件 schema 不匹配、未知 provider、符号不可用、time alignment 不确定的证据；区分 partial 和 invalid，不用一条无栈事件伪造创建调用点。
- 与 L1/L2 并存但不默认运行；`doctor` 能识别依赖及支持的 target。用户普通 `status/capture` 不触发专项 provider。

### T3.4 Historical replay & resource linkage

对 M0 的 `region-origins.csv`、`target-commit-origins.csv` 和可用 raw event 复算。原始文件只能复用派生结果而无法重放 raw 时，标记 replay depth，不能宣称已复现完整采集。M4 接入 resource inventory 后再加强业务关联，本阶段允许 driver-level 归因。

## Validation / Acceptance Criteria

- [ ] 本次历史 WriteCombine 与 Private RW 数据可重算已归因区间、覆盖、unknown、WS；确认 809.6/444.4 MiB 的真实包含关系，不跨样本加总；能回溯原始事件或明确仅有历史派生结果。
- [ ] 新 Windows fixture 使用 VirtualAlloc 保留与提交指定区间、触页/不触页、部分释放和地址重用；能够区分 reserve、commit 和 WS 语义并匹配真实 origin（在已验证工具能力覆盖的范围内）。
- [ ] 在具备 NVIDIA/DX12 环境和授权时完成一次独立真实 WDDM 采集，证明至少一条已知 native 资源相关映射能按证据定位到 driver/API 或资源；不得要求固定驱动会创建某个特定 WriteCombine 区域。无法取得所需能力则 BLOCKED 并记录原因。
- [ ] 负例覆盖相同地址跨 PID/跨 lifetime、多个重叠区间、事件丢失、未知 driver owner、只有 size 相同、无驻留数据、reserve 不等于 commit；不会提升置信度或重复计算。
- [ ] capture timeout、权限不足、会话冲突、异常停止后验证未遗留自身 ETW session/冻结状态，不影响正常运行或用户已有 session。
- [ ] M1/M2 离线/真实验证继续通过；无 Engine 正常运行路径修改。

交付：L3 adapters、区间/事件关联、coverage 与报告、真实/历史 replay evidence、测试及使用文档。未归因的 232.4 MiB 不要求被消灭。
