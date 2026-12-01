# M2 — native Resource Lifetime

## Implementation
Graphics Analyzer content 选择增加 Resource Lifetime。使用 UIElement 时间轴、原生输入/下拉/按钮、主题 token 和字体角色。
左侧冻结 resource/size，顶部 compiled passes 和 transient memory curve 对齐；可见行/列裁剪、滚动、缩放、Fit。
筛选搜索、类型、分类、当前 pass 存活，组内 size/lifetime 排序。Inspector 展示描述/大小来源/未知 alignment/versions/访问范围。
通过 GraphicsAnalyzerModel 共用 pass/resource/access 选择，切换到 Resource Preview 或 Graph 保持身份。

## Acceptance Criteria
Debug build 与相关 smoke；至少 1000/200 规模 CPU 检查；B1 Light/Dark 实际显示和原生交互按可运行条件验收。
场景/graph 变化无借用内部指针；关闭无新增采集；无 heap/aliasing 假状态。

## Validation
Accepted。Editor build-debug PASS；GraphicsAnalyzerModelSmoke 181 checks / CanvasModelSmoke 4495 checks PASS。
原生probe/navigation/filters/themes/selection/live/themes-full全部PASS。实际图像审查：Dark/Light时间轴、曲线、标记及Dark选中Inspector正常。
Live场景往返后原GUID恢复、场景文件哈希不变；私有host正常退出0。最终状态栏计数文字澄清有单独Debug build证据。
详细产物、限制与验收映射见 validation.md。未把capture transport或数值sanity单独当成视觉PASS。
