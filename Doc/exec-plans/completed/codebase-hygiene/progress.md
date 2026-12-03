# Progress

## Current Milestone
M2 完成；本轮选定的主要 P0/P1 实施与验证结束。详细覆盖及限制见 validation.md。

## Progress
- [x] M0：master 既有修改提交为 `0ea5818b`（341 files），提交后建立审计基线。
- [x] M1：Foundation/Assets/Build、RHI/Render、Editor UI、Automation 实施与独立静态复核。
- [x] M2：默认 Debug 构建与必要增量修复、CPU/GPU/native UI 回归完成。

## Decision Log
- 用户要求减少中间编译：先集中实施，再构建；失败与实际验证发现的缺陷按受影响目标增量重试，未按文件逐次构建。
- P2 专项留作后续；审计中的保留项不删除。TextureHandle 经源码证实活跃；真实 CSV 毫秒字段保留。
- 公共摘要保持历史 seed/字段宽度/顺序，动画 importer 独立版本保持2；二进制artifact布局不变。
- 生产Release Editor排除harness；独立EditorTestHarness维护优化基准入口；Release仅检查生成工程，不执行Release构建。
- Common Debug是真实活跃功能；验证发现本次遗漏End后恢复原有Frame Debugger按钮与End并复验。

## Surprises & Discoveries
- 仓库没有 Doc/exec-plans/TEMPLATE.md，按AGENTS字段创建拆分计划。
- 审计“32文件”包含多个组，实际删除按源码与引用核实。
- 基线含未定义available_width与旧vector/HeapVector测试比较，编译时同步修复。
- 首次独立WIC解码采用DirectXTex全局factory加局部COM生命周期不安全；改局部factory，重复success/missing/success测试通过。
- UI截图抓到信息值高度0、Mesh输入不重绘、Common Begin/End不配对，均修复后复验；失败证据保留。
- ResourceMgr::Release有一个迁移测试调用；迁到已有UnRegisterResource并保持raw runtime删除断言。

## Validation
默认build-debug通过；19组CPU回归、17个RHI独立头、Inspector 25组件/198字段undo-redo、Package 82项、59项Python契约通过。
GPU binding 133 checks / 7 cases、state/DXR 25 cases / 38 transitions、Shader/PSO实际GPU路径通过；Debug layer errors=0。
双主题Inspector/三类资产表单及native预览输入通过；Common恢复后正常退出。Editor资源73文件与隔离资产41文件hash未变。
明确限制：默认Mesh预览材质黑色、WireFrame专项视觉未覆盖、Texture Inspector类型诊断、历史asset replay和Release编译未执行。
见validation.md与F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-01/。

## Blockers
本轮实施范围无阻塞；已记录的后续范围不声明完成。

## Next Step
由使用者审阅master工作区差异；P2与validation.md列出的剩余候选另行立项。

## Outcomes
基线已提交；本轮主要整改完成、修改保留未提交且未推送。计划移入completed。
