# M4 — 用户 UI 验收交接

## 状态

用户自行完成 Light/Dark 两套主题的真实操作、截图和图片检查。代码、最终 Engine/Editor Debug 构建及数值测试已通过，
M4 整体验收等待用户 UI 结果，执行计划留在 active。没有截图或视觉 PASS 声明。

Editor：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`。
数值报告：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/numerical-validation.md`。
同一进程完整 Mesh 四域报告：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/integration-final-01/mesh-memory-accounting-report.md`。
建议截图/手动验收产物目录：`F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/user-ui/`。

## 手动核对清单

每套主题分别操作并检查实际呈现；使用现有主题切换入口，保持相同窗口尺寸和布局。

1. 通过 Window → Memory Insights 打开真实窗口。Overview 检查 Per-Tag Requested/Charge/Count；Scratch 未覆盖部分应明确 Unavailable。
2. CPU Memory → Owners，手动 Capture Owners。选择当前进程中的真实 Mesh，核对 ObjectId、名称和 Payload Used/Capacity、
   CPU Requested/Charge/Count；Inspector 应分列 CPU Payload、CPU Allocation、GPU Logical、GPU Physical 及四域 coverage。
3. 单击 Mesh Owner 仅选中并更新 Inspector，保持 Owners 页面、Search 和现有 filter；双击该行才跳转 Allocations、按同一 OwnerId 筛选并自动清空 Search。
   返回 Owners 时应保持同一 Owner 的选中状态；清除 Owner filter 后应恢复全量视图。双击表头、空白或滚动条不应触发跳转。
4. GPU Resources 检查 Resource ObjectId 与 Allocation OwnerId。Heaps 中选择真实 allocation range，检查 AllocationId、Resource ObjectId、
   Owner ObjectId、Retiring；同一 VertexBuffer 可以有多个 Native Allocation，不可只看主 NativeResource。
5. Snapshots 手动捕获 A/B，选择 Owner 视图及对应 baseline/comparison；检查同会话 ObjectId、四域独立指标、coverage 和导出 JSON。
   缺失值应为 Unavailable/null，不能冒充 0；Retiring 是 Physical 的子集，不与 Physical 重复相加。
6. 检查两个主题的表格、Inspector、长 coverage 说明是否可读、溢出/裁切是否正常、选中/切换/清除等操作是否真实生效；保存实际截图。
7. Snapshots 拖动内容区与下方详情区之间的纵向 SplitView，确认两区高度可调整；长详情随面板宽度自动换行并可纵向滚动，Export 行保持可用。
   切换 Object distribution / Owner A/B，确认各自详情显示正确。所有 SplitView 的可见分隔线为原厚度 70%，鼠标仍可在原完整区域拖动。
8. 普通 Text 自动换行：改变宽度后，多行高度应即时更新；CPU Owner Inspector、Snapshot 详情和 Tooltip 不再固定字符数拆行。
   选中跨软换行文本并复制，应得到原文（只保留原文硬换行）；检查中文/emoji 不会从 UTF-8 中间切断，窗口变宽后滚动条不会滞留。

Owner 单/双击与 Snapshot 布局、折行、分隔线改动尚未集中构建；先等用户明确开始编译，避免使用旧二进制误判新代码。

Fixture 报告中的 ObjectId 563 只属于该 offscreen 测试进程；不要用它查找新 Editor 进程的对象，也不要跨进程按 ObjectId 对比。
Available 表示声明的 tracked subset 已捕获，不等于覆盖完整进程内存。标准 material strings/vectors、Object/control-block、外部 native 和共享页等
排除项详见四域报告；不得按其他域的值补齐。

## 自动化尝试记录

ui-20261202-01/02/03 均保留在 M4 artifact root；未完成端到端验收、没有 PNG。前两轮分别遇到启动参数引号、workspace RPC 仅打开既有 dock 的限制；
第三轮原生菜单操作未成功实例化 Memory Insights。自动化结果为 INCOMPLETE，不能用作产品 UI 通过或失败的结论。
F 盘 driver 仍未端到端验证。当前没有本任务 Editor/Python 进程残留，受保护文件与源模板树均未变化。

用户确认实际结果后，再把该结果、截图路径和范围记录到 progress.md，完成 M4 Acceptance Criteria 并归档。
