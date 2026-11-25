# M0 — Preserve Existing Evidence & Workflow

## Purpose / Scope

保住原 Agent 在本次深度分析中积累的脚本、实测命令、数据格式、异常处理和经验；先恢复可复算性，再决定如何包装为正式工具。本阶段仅做调查、证据整理及必要的离线包装，不修改引擎。

## Implementation

### T0.1 清点本次成果（首先执行）

- 根据 README Baseline 中列出的实际路径，枚举本次 artifact 根目录、Agent 临时脚本、启动/抓栈/冻结/导出/符号化/区间匹配/账目计算工具、日志、构建记录、采样报告。不要只保留最终 CSV/JSON。
- 创建 `evidence_index.json`：相对路径、SHA256、长度、来源、输入/输出、工具版本、run_id、PID、进程创建时间、采样时间/区间、是否冻结、是否开启追踪、生成命令、是否有缺失信息。无法恢复的信息写 null + reason；旧数据可标为 legacy identity，不允许 exact reconciliation。
- 创建 `tool_inventory.md`：逐脚本记录入口、依赖、权限、输入/输出、是否依赖机器路径/本次 PID/地址、是否通用、已知失败/修复、可直接复用或需要薄包装。优先将仍存在且已验证的脚本复制到受控工具目录候选区（保持原件不动），不要直接重写。
- 记录实际二进制和 PDB 标识、实际生效的 EngineConfig、Tracy、PIX、Debug Layer、捕获工具及是否有调试器/heap stack collection；未知项标记。特别检查不同 run 是否处在同一 PID/创建时间，避免将 WDDM 复测、冻结 Heap 和普通 VMMap 当成同一快照。
- 保留原始文件只读、按原路径引用；如果 Agent 的临时命令没有留在仓库，利用当前会话上下文、命令历史、log 复原并明确其验证状态。不可恢复的能力记为缺口，不编造命令或样本。

### T0.2 离线复现本次报告

利用本次现有脚本/工具重算以下表，生成 `historical_replay.md` 和机器可读结果，标注每个分母及 evidence 引用：

| 报告部分 | 核对项目 |
|---|---|
| VMMap 63s | 总 Commit、Private Commit、Working Set、Heap、WriteCombine、其余 Private Data、Image/Mapped/Stack 分类 |
| 冻结 Heap ID 1 | Live/Free/Overhead 的同样本分母与残差、缺栈 9.4 KiB/79 blocks、模块 Top 5；明确不是 baseline heap 数字 |
| WriteCombine 复测 | 原始区域范围/事件 ID、归因结果、覆盖范围、同样本驻留、驱动层未精确资源匹配部分；明确 809.6 与 444.4 的实际包含关系 |
| Private RW | 22.47 MiB 区间、16.10 MiB 队列相关提交的时间与证据、未知区域保留 |

以原始整数 byte 为基准；报告四舍五入差异按原始展示精度解释，不将展示数字作为硬编码 golden。核对源文件的语义和集合是否互斥，若旧报告本身有误，保留原报告并记录更正证据，不反向篡改源数据。

### T0.3 明确已验证的 Capture Recipe

输出 `capture_recipes.md`，每项包含：前置依赖、exact 命令、何时开始/停止、如何匹配目标 PID/时间、怎样验证输出、如何清理、耗时/数据量、常见失败、是否会改变被测进程行为。

至少涵盖 VMMap CLI、普通/深度 Heap 抓栈、冻结堆账目、缺栈恢复、符号化、VirtualAlloc/VAD、WDDM 区间关联。若多种方式均曾尝试，保留已成功方式为默认，失败方式记录到 Surprises & Discoveries；不要为了统一而保留全部废弃实验脚本。

### T0.4 建立最小复算 fixture

- 从实际文件导出少量脱敏、结构真实且带数值 oracle 的样本，例如 VMMap summary+region、heap allocation+stack、WDDM event+region match、残差与 unknown。
- 大文件原始证据放本地 artifacts，不入库；fixture 不包含完整 PDB/dump 或私人路径。记录如何由原始样本派生及 fixture hash。
- 同时保存实际样本的只读索引，用于有本机数据时的 integration replay；不让公开仓库测试依赖 F: 路径。

## Validation / Acceptance Criteria

- [ ] 可找到或明确列出缺失的全部五份 README 证据，生成带 hash 的索引；同一份证据不会被标记为两个不同来源的精确账目。
- [ ] 现有原始报告的关键表可离线复算，精度一致或差异有证据解释；Heap 冻结、普通 VMMap、WDDM 复测分别标识，不能错误相加。
- [ ] 所有仍可用的采集能力有可执行 recipe 和脚本来源；已验证/待验证状态清晰。缺失关键能力导致 M1/M2/M3 无法实施时，本阶段 BLOCKED，记录恢复步骤。
- [ ] 原始文件、用户项目配置及 Engine 源码未被改动；保留 dirty state 对照。
- [ ] 生成最小脱敏 fixture，后续机器无需真实大数据也能运行解析单测。

交付：`m0` evidence index、tool inventory、capture recipes、historical replay、fixture 清单、validation；更新 `progress.md`。不要开始构建新的通用框架。
