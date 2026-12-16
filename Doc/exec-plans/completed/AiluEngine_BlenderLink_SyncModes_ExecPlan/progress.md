# Progress

## Current Milestone

M0 Sync modes，PASSED，2026-12-13。用户授权完整实现Preview/Full，不只是设计。

## Progress

- 已核对当前控制/Analysis验收、导出/增量调用链、World Apply、模式相关cache与Editor UI合同。
- 三处有明确ownership的代码修改并行：Python导出/模式，插件协议/控制模型，Editor原生选择控件；root负责整合测试、文档与统一构建。保持既有dirty。
- 已完成connection模式/能力协商、短期ExportPolicy、Preview metadata session/专用参数与源图packet、独立材质GUID域、跨模式cache失效、Full/增量入口覆盖、Blender显式Preview操作。
- UI真实Dropdown默认Full Transfer、可选Quick Preview；提示no material baking/World retained，另显示实际活动/最近成功模式。Analyze继续Full路由。
- 架构、Tools/Blender用户说明、性能工程笔记已更新。既有打包脚本重新生成zip，并逐字节核对与native测试源码一致。

## Decision Log

- 默认Full保持当前质量；用户显式选择Quick Preview才允许近似。Preview范围覆盖后续增量，切模式必须新FullSync。
- 新feature `sync_modes_v1`保护preview请求；旧addon不支持时禁用并拒绝preview，不能默默执行旧FullBake。full args省略mode继续兼容。
- 用户随后明确修正：Preview保留World烘焙与环境光/背景路径，只禁用材质bake。不改变World packet/Engine ABI；验收单独记录World成本。
- Preview按可用源图/参数近似；单独alpha合成、通道转换不值得像素生产时退化为可用原图/常量。Packed/generated缺原文件时只允许必要提取。原source datablock设置在导出后恢复。
- Analyze继续展示完整导出路径的Bake/Direct/Unknown，与当前选择分开。

## Surprises & Discoveries

- dirty_tracker.flush当前没有ExportSession；需要明确覆盖其World/材质/几何路径，同时避免给每个空闲tick引入PNG worker/设备初始化。
- 不能只跳过material_bake.export：mesh atlas、scalar texture和alpha合成也可能成为生产成本；preview必须在这些入口前确定策略。World bake为用户明确保留的例外。

## Validation

证据根：`F:/AiluEngine/TestArtifacts/blender-link-sync-modes/`，总索引`acceptance.json`记录最终Editor/Engine/Plugin与add-on SHA、zip hash、scope及限制。

| 层级/证据 | 结果 |
| --- | --- |
| `build-debug.log` | 一次统一Debug构建PASS：Editor、AiluBlenderLiveLink、Control/Persistence/MeshCache smokes与Engine依赖 |
| `cpu/summary.json` | ControlSmoke PASS1037；PersistenceSmoke/MeshCacheSmoke exit0。仅CPU层，不冒称socket/GPU验收 |
| `python/sync_modes_python.json` | 真实生产函数pure Python合同PASS26，含route/identity/cache/Analyze/旧peer/World保留 |
| `legacy-wire01/summary.json` | 真实Blender PASS95，旧manual请求省略mode仍full，连接/重连/scene待命合同不回归 |
| `native01/summary.json` | 真实菜单/Dropdown/Analyze/Sync及Engine Apply PASS22，Preview→Full→Preview→Full完整往返 |
| 实际Preview材质guard | export_materials/prepared_mesh/scalar_texture/base_alpha均0；原图路径直传，实际几何/非fallback绑定存在 |
| 实际Preview增量 | 源roughness=.65、顶点x=-.75及Direct对象x=-.5应用Engine；只选Full不会切换运行中的Preview stream；无第二次隐式FullSync |
| 实际Full | 两次Full各执行一个bake batch，resolution2048，实际PNG2048×2048；回Full未沿用旧bake缓存 |
| 实际World | Preview World编辑后真实_bake一次约0.1638s，Engine Environment组件已应用；不是把World计成材质bake |
| 窗口 | Dark/Light两张真实截图逐一查看，模式选择/效果近似/World保留与last successful Full提示区分清楚，布局一致 |
| 清理 | Editor/Blender exit0、12项共享状态恢复、owned进程退出、cleanup_errors空；既有runner锁正常释放 |

native01的2quad小场景中，源图8×8是显式fixture输入，未降低Full bake配置。后两次相同已编辑源场景的生产generation日志Preview2.65ms、Full2278.35ms；策略工作量不等价，不是保真加速benchmark。Host阶段2.484s/5.594s含点击/轮询/scene inspection，不等于纯网络/Apply。没有重新运行The Shed Preview全景吞吐或整景Full烘焙/材质像素验收。

## Blockers

无。全部运行遵循owned进程、独占runner锁、F产物与共享状态恢复。

## Next Step

本功能完成并归档。使用新Editor/Plugin和重新安装/重载匹配add-on；旧peer不能Preview。不要自动进入Performance M4或重启此前暂停的The Shed全量烘焙。

## Outcomes

M0 PASSED。性能笔记`Doc/performance/2026/2026-12-13-blender-link-preview-sync.md`记录机制、World例外、真实数据和未测范围。diff --check与最终AST通过，native二进制/源码及zip字节hash已核对。Performance M3原状态保持未验收，未开始M4。
