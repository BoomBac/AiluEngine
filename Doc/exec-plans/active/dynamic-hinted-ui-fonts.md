# FreeType dynamic hinted UI fonts

## Purpose

为原生 UI 增加按实际字号和目标像素比例动态生成的 FreeType hinted 灰度字形图集，改善 B1 编辑器
10.5–14px 文本的清晰度、笔画一致性和 DPI 适配。保留现有 bitmap/MSDF 字体路径及旧主题兼容。

目标是稳定、清晰的小字号 UI；不将“换成位图”或“接入 FreeType”本身视为视觉验收通过。

## Scope / Non-goals

### Scope

- Engine 运行时 FreeType 依赖、TTF face、字号缓存、hinting、按需字形生成和图集上传。
- 测量、布局、绘制、输入框光标/选择/命中使用一致的字体实例和 metrics。
- B1 body / emphasis / monospace 三种角色的动态字体配置和事务式主题切换。
- 主窗口与浮动窗口的有效像素比例、DPI 改变通知及相关缓存失效。
- 原比例/放大截图、像素位置、DPI、缓存增长、主题切换和销毁回归。

### Non-goals

- 不接入 DirectWrite、Skia、浏览器运行时或 LCD/ClearType 三通道合成。
- 不承诺与 Chrome 逐像素一致；当前浏览器参考包含 RGB 子像素抗锯齿，灰度路径没有该能力。
- 不替换 ImGui 字体系统，不删除现有 bitmap/MSDF 资产或修改其他主题的默认行为。
- 不在本任务实现完整 Unicode shaping、双向排版、字体 fallback 链或 HarfBuzz 集成。
  先验证现有 ASCII 合约；新内部缓存使用 glyph index，不再扩大 `char` 键的限制。
- 首版不做 atlas 压缩、重排、LRU 淘汰、异步栅格化或逐帧重绘整个 UI。
- 不将本计划的完成等同于 B1 外观 ExecPlan 的整体完成。

## Architecture constraints

1. 实现事实来自源码；开工读取 `Doc/architecture/index.md`，随后只读相关文档：
   `ui-layout.md`、`texture-sampling.md`、`threading.md`、`runtime-lifecycle.md`；涉及底层上传时再读 `rhi-dx12.md`。
2. Engine 不依赖 Editor。字体缓存位于 Engine；主题选择和 B1 资源路径位于 Editor。
3. 不新增独立全局单例。M1 确认并记录 owner，优先由现有 UI 生命周期对象持有字体缓存服务；
   face/字号数据与使用它们的布局、图集纹理保持明确的强引用关系。
4. FreeType library/face 的创建、使用、销毁首版限定在约定线程；不得从共享 face 并发栅格化。
   UI 构建阶段只生成 CPU 数据/登记请求，GPU 上传走现有提交和同步路径。
5. 顺序必须保证：停止请求与提交、销毁持有字体的 UI/布局缓存、按 GPU fence 退役纹理、再销毁其依赖。
   实际 shutdown 顺序在 M1 追踪后确定，不凭类型名假定安全。
6. 字号保留小数精度；明确逻辑单位、实际 em 像素、DPI 与变换的关系，避免 OS/DPI/UI scale 重复乘算。
7. 新图集固定页尺寸、只追加、不重排；增加页不改变既有 glyph 的页号/UV。首版设资源上限，
   达到上限必须有明确失败/回退行为和诊断，不覆盖在途页。
8. glyph metrics/UV 可用、CPU 页脏、GPU 上传完成是不同状态；不得发布未初始化纹理或永久缓存缺字结果。
9. 图集线性数据、无 mipmap。首版可使用白色 RGB + coverage alpha 的 RGBA8，复用 bitmap shader；
   R8 是可选后续优化，不为节省通道而扩大首版 RHI 改动。
10. 保留现有 dirty changes、布局和配置。反射字段只修改源 header，经正常生成流程更新 generated 文件。
11. 新增/修改代码按用户要求控制在 120 列，遵循命名规则，不格式化未触及代码。

## Baseline / evidence

以下为 2026-10-30 计划建立时的源码检查结果，实施前需再次核对：

- `Render::Font` 当前用 `_size`、`_char_list`、`_pages` 保存一套固定字形/图集，字符键为 `char`。
- `LayoutText` 区分 bitmap 和 MSDF metrics；动态字体不能简单覆写同一个 Font 的字号与字符表。
- `TextRenderer::AppendTextLayout` 按 `font->_pages[g._page]` 绑定图集，布局当前没有独立字号缓存的页归属。
- `Text` 缓存包含 font identity / family revision / font size；还需检查 InputBlock、表格、树、按钮等直接调用。
- `UIManager::SetFonts` 管理三种角色并使主题字体变化失效；`EditorTheme.cpp` 当前加载 atlas/metrics URI。
- `Texture2D` 有 `SetPixelData` 和 DX12 上传实现，但尚未证明适合安全地更新在途动态 atlas。
- 当前搜索未发现从逐窗口 DPI 到原生 UI 字体的完整合约；D3DContext 的桌面 DPI 查询不能代替该合约。
- 当前 Engine CMake 未发现运行时 FreeType 接入；离线 msdf 工具和 Python FreeType 不等于运行时依赖已满足。

离线证据目录（保留原位置，不覆盖）：

`F:/AiluEngine/TestArtifacts/FontRasterComparison_20261029_01/`

- `compare.py`、`manifest.json`：同一 TTF、em size、基线、颜色和 advance 的 CPU MSDF/FreeType 对照。
- `comparison_1x.png`、`comparison_5x.png`、`phases_1x.png`：10.5px 下 hinted 灰度笔画更扎实；
  无 hinting 灰度也偏弱，不能把差异全部归因于纹理格式。
- `browser_reference.html`、`browser_1x.png`、`browser_comparison_5x.png`、`browser_manifest.json`：
  Chrome 实拍及实际字体确认；不代表引擎 GPU/缓存/窗口输出已通过。
- 离线 FreeType 在栅格化前应用小数位置；这不等价于将一张已烘焙位图用双线性过滤平移。
- 现有 64px、pxRange=8 MSDF 在 10.5px 时屏幕 range 为 1.3125；这是风险线索，不能单独证明全部根因。

## Relevant files

| Area | Files / entry points |
| --- | --- |
| Dependency | `Engine/CMakeLists.txt`、现有外部包/部署约定；依赖版本及许可需固定 |
| Font data/layout | `Engine/Inc/Render/Font.h`、`Engine/Src/Render/Font.cpp` |
| New implementation | 建议 `Engine/Inc/Render/FontRasterCache.h`、`Engine/Src/Render/FontRasterCache.cpp`，名称由 M1 确认 |
| UI owner | `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp` |
| Text drawing | `Engine/Inc/UI/TextRenderer.h`、`Engine/Src/UI/TextRenderer.cpp` |
| Layout/input caches | `Engine/Inc/UI/Basic.h`、`Engine/Src/UI/Basic.cpp`；所有 TextRenderer 测量/绘制调用点 |
| UI submission/cache | `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`、`Widget.*`、`DrawerBlock.*` |
| GPU resources | `Engine/Inc/Render/Texture.h`、`Engine/Src/Render/Texture.cpp`、`Engine/Src/RHI/DX12/D3DTexture.cpp`、既有 upload/fence 队列 |
| Shaders | `Engine/Res/Shaders/hlsl/default_text.hlsl`、`ui_cache_text.hlsl`；首选复用现有 bitmap 分支 |
| Theme | `Editor/Inc/Common/EditorStyle.h`、`Editor/Src/Widgets/EditorTheme.cpp`、`Editor/Res/UI/EditorStyle_B1*.json` |
| Font assets | `Editor/Res/Fonts/IBMPlexSans*`、`Editor/Res/Fonts/IBMPlexMono`，复用已固定来源的 TTF/license |
| DPI | `Engine/Inc/Framework/Common/Window.h`、`Engine/Inc/Platform/WinWindow.h`、`Engine/Src/Platform/WinWindow.cpp`、UI/Widget host |
| Tests/docs | 现有 `Test` 字体/UI smoke 与 Editor acceptance；`Doc/architecture/ui-layout.md` |

## Current milestone

M1 — ownership、坐标单位、字形缓存与上传合约确认。状态：NOT STARTED。
本次仅编写计划，不授权性地推定实现、构建或运行时验收已经完成。

## Milestones

### M1 — Runtime foundation and contracts

- 追踪 UI/font/resource 初始化与销毁、主/渲染线程边界、现有上传 API 的重复更新语义。
- 确定 face、字号缓存和图集页 owner；区分字体 family revision、metrics revision、页上传 revision。
- 定义缓存键：face identity/revision、26.6 精度的实际 em 像素、hinting/渲染设置；
  glyph 缓存使用 glyph index。确定有界的子像素 phase 或像素对齐策略及对应 cache key。
- 定义 logical metrics 与物理位图尺寸的转换，分别处理正常 2D UI 和任意缩放/旋转文本。
- 接入固定版本 FreeType 和许可，验证 Engine/Editor/Player 所需依赖部署，不修改第三方源码。
- 最小验证：加载本地 Regular/SemiBold/Mono，检查 10.5px 不被取整为 11px、metrics/空格有效，失败加载可回滚。
- 完成条件：上述决定写入本计划，最小依赖/生命周期 smoke 和 `build-debug` 通过。

### M2 — Dynamic atlas and text layout at 100%

- 按实际使用字符生成 hinted 灰度位图；对照 Native 和 Auto Light 后选定默认值并记录原因。
- 实现 append-only atlas packing、边缘留白、固定 UV、多页、脏页及资源上限行为。
- 布局结果关联实际字号实例/图集页，防止主题切换后裸指针或页号指向另一套 atlas。
- 测量和绘制共用 metrics；沿用同一 advance/kerning 规则，不对每个 glyph advance 机械取整。
- 调整 Text/输入框等缓存键；新增字形不得无条件递增整个 family revision 导致所有布局重建。
- 明确物理基线、glyph bitmap origin 和小数 phase；不得靠四边形双线性平移冒充按 phase 栅格化。
- 最小验证：相同字号命中不重复栅格化，不同字号分离；强制多页后旧 UV 稳定；
  空串、空格、缺字回退、资源上限、主题引用替换及布局尺寸/光标一致性。
- 完成条件：CPU/cache/layout 验证和 `build-debug` 通过；此阶段不声明 GPU 视觉通过。

### M3 — GPU upload, cache composition and B1 integration

- 在现有同步点提交脏页；若既有上传会重建资源或覆盖在途内存，使用版本化页/延迟退役，
  或最小补充安全更新 API。禁止把 `SetPixelData` 当作已证明安全的实时更新接口。
- 处理新图集尚未就绪的重试与缓存失效；相关 widget texture cache 在上传可见后重绘。
- 复用 bitmap shader 和灰度 alpha 合成；保持 linear/no-mip，检查透明缓存前后是否有二次过滤或 alpha 错误。
- 新主题配置指定 TTF/mode/hinting；三种角色全部加载成功后一起提交，失败保留原主题/font family。
- 保留旧 atlas/MSDF 配置、序列化兼容与原默认字体回退，正常 codegen 更新反射结果。
- B1 开启动态字体；其他主题保持既有选择。检查 text/direct-draw/表格/树/按钮/input 全路径。
- 最小验证：持续追加字形、跨页、隐藏窗口再显示、主题往返、透明浮层、输入选择/命中、干净退出；
  无重复栅格化/无脏页的稳定帧不重复上传，记录 atlas 内存与上传字节而非无证据宣称性能提升。
- 完成条件：`build-debug`、相关 smoke、100% Editor 原比例 capture/分析/实际视觉检查分别有证据。

### M4 — Per-window DPI and final acceptance

- 先确认当前进程 DPI awareness、窗口尺寸单位、鼠标坐标和 RT 尺寸，决定统一换算入口。
- 将 host 的有效像素比例带入测量与绘制，不用全局单一 DPI 覆盖多窗口。
- 响应 DPI/用户缩放改变：重新选择字号实例，使相关 layout/paint/texture cache 失效；
  不能只改变 atlas 清晰度而让布局、光标和鼠标命中仍使用旧比例。
- 验证 100%/125%/150%，10.5/12/14px，主窗口/浮动窗口跨屏与恢复；没有对应显示器时，
  受控比例测试和真实跨屏验收分开记录，后者保持待验收。
- 保留 MSDF 用于明确选择的缩放/变换场景，不在本任务强制统一所有文本后端。
- 完成条件：完整验证矩阵、已知限制与资源预算记录；更新长期 architecture，检查 diff 后将计划移至 completed。

## Progress

- [x] 2026-10-30：编写计划，登记源码入口和已有离线证据。
- [ ] M1：依赖、ownership、线程/坐标/缓存合约与最小验证。
- [ ] M2：动态图集和 100% 文本布局。
- [ ] M3：GPU 上传、UI 缓存、B1 集成与 100% 视觉验收。
- [ ] M4：逐窗口 DPI、最终回归和 architecture 更新。

每个 milestone 完成实现、对应验证、计划更新和 git diff 检查后，才进入下一阶段。

## Decision Log

- 2026-10-30：采用 FreeType hinted 灰度动态图集；DirectWrite/LCD 不在范围内。
- 2026-10-30：保留 MSDF/旧 bitmap；由显式字体配置选择，不根据一个固定字号阈值隐式切换布局后端。
- 2026-10-30：以固定尺寸追加页避免 UV 重排；首版不做 LRU，但必须有资源预算和耗尽行为。
- 2026-10-30：先完成 100% 闭环，再实现逐窗口 DPI；DPI 完成前不得将整个计划标为完成。
- 2026-10-30：`Doc/exec-plans/TEMPLATE.md` 不存在，文件名搜索也未发现替代模板；按 AGENTS.md 的必需章节编写。

## Surprises & Discoveries

- 浏览器样例实际使用本地 Plex，但包含 RGB 子像素抗锯齿；不能以灰度路径宣称复刻浏览器。
- 离线对照故意共用 MSDF advance，隔离栅格化差异；生产 hinted metrics 可能影响布局，必须单独回归。
- 当前 `GlyphRenderInfo` 的 `_page` 依赖调用者传入的 Font，动态字号页归属需要显式修正。
- 本计划建立时未验证运行时 atlas 更新的 barrier/fence 语义；这是 M1/M3 的必查项。

## Validation

### Evidence rules

- 新产物统一写入 `F:/AiluEngine/TestArtifacts/DynamicHintedUIFont_<date>_<run>/`，保留源码/二进制与参数 manifest。
- 默认构建仅使用 `cmake --build --preset build-debug`，不使用 `build-develop`。
- 源码检查、Debug 构建、自动化测试、capture transport、图像/数值分析、实际视觉验收分别记录。
- 运行时图像验收使用 `.agents/skills/ailu-render-frame-validation/SKILL.md`。
- 保存并在 finally 恢复 `Editor/dock_layout.json`、可执行目录配置、主题/场景状态；不覆盖既有证据。
- 日志只记失败 target、关键错误与处理结果，不将整段构建日志复制入本计划。

### Required matrix

| Dimension | Required coverage |
| --- | --- |
| Faces | Plex Sans Regular / SemiBold / Mono；旧字体回退 |
| Sizes / positions | 10.5/12/14 logical px；X phase 0/.25/.5/.75；垂直居中和滚动后基线 |
| DPI | 100%/125%/150%；逐窗口、跨屏、恢复；说明逻辑 px 与实际 em px |
| Text behavior | 测量、截断、换行、输入光标/选择/命中；空格/缺字；明确现有 Unicode 限制 |
| Atlas / GPU | 命中、增量新增、多页、预算耗尽、上传延迟、旧 UV/纹理引用稳定、退出无在途释放 |
| UI cache | geometry/transparent texture cache、隐藏后显示、主题往返；无脏数据不重复上传 |
| Visual | 同字体/字号/颜色 MSDF vs hinted engine capture；原比例+最近邻放大；Chrome 仅参照 |
| Compatibility | 旧主题缺字段、非法 TTF 回滚、三角色切换、反射生成、Player 部署 |

动态模式验收应看到 10.5px 笔画较当前 MSDF 更稳定且可读，无新增布局/输入/缓存错误；
不能只依据覆盖率峰值或“更黑”判定更好。没有固定场景/窗口/比例的 FPS 不作性能结论。

## Outcomes

仅计划文档已建立。尚未实现运行时 FreeType、修改字体路径、执行构建或完成引擎内视觉/DPI 验收。
