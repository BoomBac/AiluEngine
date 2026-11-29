# M2 — Serial Integration Record

## Purpose / Scope

2026-11-28：记录本任务在用户指定 master 上的精确共享写域。主任务作为集成者串行应用以下变更；子代理只修改各自 Panel 或测试源文件。
用户“继续 M2”授权实现和必要注册，不包含 M3 或发布。

## Changes

| Path | Concrete integration |
|---|---|
| `Editor/Src/Widgets/EditorLayer.cpp` | 原生 Window 菜单增加 Graphics Analyzer；旧入口保留 |
| `Editor/Inc/EditorApp.h`, `Editor/Src/EditorApp.cpp` | 持有轻量预览归属状态；不持有 GPU target，不创建 Engine service |
| `Test/CMakeLists.txt` | 注册独立 CPU `GraphicsAnalyzerModelSmoke`，无 Engine DLL/GPU 初始化 |
| `Editor/Inc/Widgets/generated/GraphicsAnalyzerWindow.gen.h/.cpp` | 正常 AiluHeadTool 输出；正确类型名、DockWindow 基类和构造注册 |
| `Editor/Inc/Widgets/generated/RenderGraphTextureWindow.gen.h`, `Editor/Inc/generated/EditorApp.gen.h` | 正常代码生成引起的行号更新 |
| `Engine/Inc/Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h`, corresponding `.cpp` | 向既有未来 live PNG 导出选择器追加可选 ViewId/pass declaration record filter；旧默认保持 |
| `Engine/Inc/Render/RenderGraph/RenderGraph.h`, corresponding `.cpp` | 查询 pass record index，并把当前 ViewId 传入既有 ImageCapture bridge |
| `Doc/architecture/editor-runtime-boundary.md`, `Doc/architecture/render-graph.md` | 同步已实施的 Editor ownership 和 selector 边界 |

## Constraints / Validation

- Editor 新源文件和生成文件由现有 CMake glob/codegen 集成，不另改 Editor CMake。
- 新窗口复用 FrameDebuggerPanel 和 RenderGraphTexturePanel，旧窗口也包装同一实现。
- 不改 FrameCapture/RenderGraph snapshot schema、scheduler、GPU copy 或 TexturePreviewWidget。
- `GraphicsAnalyzerWindow` 反射 header 使用现有生成器支持的嵌套 namespace 和不带 `final` 的 class declaration；不手改生成文件。
- 未来 live PNG 导出明确区别于历史像素；同一 View 多次执行无法唯一映射到未来执行时，显示 unavailable。
- 构建、CPU smoke、双主题原生交互和 GPU preview 分开记录，状态以 `progress.md` 为准。
- 未操作外部 Editor/RenderDoc，不修改其他 worktree/并行任务计划，不提交或 push。
