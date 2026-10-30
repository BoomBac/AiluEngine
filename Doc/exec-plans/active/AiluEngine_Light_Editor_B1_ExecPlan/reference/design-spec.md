# B-1 参考 HTML · 最终生效规格提取（2026-10-29）

## Source of truth

- 导出文件：`reference/b1_html/Alt.dc.html`，请以源文件 CSS 和各元素 inline style 为最终依据。
- 此文件抽取方便模型只读取紧凑的规格表；当文本与 HTML 冲突，先检查**同权重 CSS 后定义覆盖前定义**和行内样式优先级。
- 初始截图：`reference/current_editor_2048x1113.png`。注意它不是相同分辨率设计图，不能直接对整个画布做像素误差。
- HTML 内的 `AlluEngine` 属设计稿拼写，正式产品沿用真实品牌名 **AiluEngine**；`pref_test` 等只是假数据。

## Final geometry

| 位置/元素 | 有效样式 | 备注 |
| --- | --- | --- |
| 根画布 | `background:#e9e7e1`, 设计高度 `1080px` | 产品要自适应窗口，不应写死 1080 |
| 顶部 Toolbar | `height:40px`, `padding:0 12px`, `background:#f7f6f2` | 左品牌 + 菜单/文件；中央 Play/Pause/Stop；右项目/FPS |
| Workspace bar | `.ws height:34px`, `background:#e4e1d9` | 初始 38px 被覆盖；位于 Toolbar 下 |
| Workspace tab | `.wt height:28px`, `font-size:12px` | 激活态浅色表面+2px 橙色顶条；无效状态虚线拖入提示 |
| 内容区 | `flex:1;min-height:0;display:flex` | 44px rail + 268px left + flex center + 320px right |
| 左工具轨道 | `width:44px`, `background:#efede7`, 右 1px 边 | 图标/快捷操作，可作为独立 chrome，但不能拦 Dock 输入 |
| 左列 | `width:268px`, `background:#f7f6f2` | WorldOutline / PlaceActor / Output 在稿内纵向显示；实际可由 Dock split 布局承载 |
| 中列 | `flex:1;min-width:0` | 顶 SceneView，底 AssetBrowser |
| 资源区 | inline `height:244px`, `background:#f7f6f2` | 最终目标为可调 Split 的**默认高度**，不能写死 |
| 右 Inspector | `width:320px`, `background:#f7f6f2` | 用户可调 Dock 宽度 |
| 底部状态栏 | `height:24px`, `background:#1c1b18` | 即使是浅色主题也保持深底色 |
| 面板 tabs | `.tab height:32px`, `font-size:12px` | 最早 38px 被后续 32px 覆盖 |
| 工具按钮 `.tx` | 最终 `height:26px`, `font-size:12px`, `padding:0 8px` | 独立内联 style 可另行覆盖 |
| 图标按钮 `.ib` | 最终 `22×22px` | `hover:#e4e1d9` |
| 普通列表行 `.row` | 最终 `height:26px`, `font-size:12px`, `padding:0 12px` | `.row.s` 最终 24px / 11.5px |
| 输入框 `.in` | 最终 `height:24px`, `font-size:12px` | 底边线输入，focus 橙色 |
| 资源 tile `.tile` | 最终 `44×44px`, `border-radius:8px` | 早期 60px 被覆盖；网格项 `.at width:68px` |
| 标题小节 `.sh` | 最终 `height:20px`, `font-size:10px` | monospaced uppercase header, 内部功能保留 |
| 属性 Section `.sec` | 最终 `padding:8px 12px 10px`, `gap:6px` | 轻分隔而不是大卡片阴影 |

## Palette (sRGB, from HTML)

| Token | Hex |
| --- | --- |
| `background` | `#E9E7E1` |
| `surface` | `#F7F6F2` |
| `rail` | `#EFEDE7` |
| `workspace` / hover | `#E4E1D9` |
| `border` | `#D3CFC4` |
| `border_soft` | `#D9D6CD` |
| `text` | `#1C1B18` |
| `text_secondary` | `#6B675E` |
| `text_medium` | `#4A463E` |
| `accent` | `#D63D14` |
| `accent_hover` | `#C2370F` |
| `accent_soft` | `#F6E2D9` |
| `hover_row` | `#EFEDE7` |
| `status_text` | `#D8D5CC` |
| `status_good` | `#5FD68A` |

## Interaction visual states

- 当前 Workspace：浅背景 `#F7F6F2` + 顶部 2px 橙线，Tab 可关闭、可拖入；虚线 Drop Preview。未选灰色文字。
- 当前面板 Tab：橙色底边线，普通面板 Tab 总体轻量化，不用深色箱型框。
- 选中的 Outline 行：`#F6E2D9`，深字，图标偏橙；hover 使用 `#EFEDE7`。
- AssetBrowser 的选中图标：橙边 + 浅橙环 + 激活名称背景橙色；不能影响资源类型图标和缩略图选择逻辑。
- 输入焦点：底线 `#D63D14`，可同时有键盘可见焦点；输入框不要变全宽夸张描边。
- 小按钮: 默认透明，hover 弱底色；主 Play 按钮橙色，Pause/Stop 为白色描边。
- Popup: 允许复用 `kBackdropBlur`，主界面背景仍为不透明扁平表面。

## Fonts and icon choices

- HTML 使用 `IBM Plex Sans`，细项/状态栏用 `IBM Plex Mono`；原生 UI 如尚无字体导入能力，先使用现有可用字体，留测试可见差异；字体切换必须验证 CJK fallback。
- HTML 的 SVG 为原型图标，不要求把 SVG/React 放入运行时；优先沿用现有纹理或矢量图标设施并统一 12/14/16px 的视觉尺寸、基线、颜色。

## Fidelity priority

1. 几何/布局（错误会直接侵占 SceneView）
2. 色块/文本色/对比度/分隔线
3. 交互状态、输入命中、悬停/选中
4. 字体、图标与最终细节
5. 非主要视觉区的阴影/动画（不作 M1–M6 阻塞项，除非影响功能）

## Known limitation of the mock

- HTML 使用示意场景图片、示例对象和示例组件；实现必须用引擎真实 Scene、对象和数据，不得为截图硬编码“6 objects / new_object_2 / FPS”等。
- 设计稿原始根高度固定为 1080，不能据此让原生 UI 溢出；必须自适应。
- `support.js` / React 只是预览运行器，不属于生产构件；如需预览，在可用浏览器中打开 `Alt.dc.html`，不要将其纳入构建依赖。
