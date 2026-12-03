# Validation and outcome — 2026-12-02

## Scope and baseline
本轮在 `master` 上完成已确认缺陷与主要 P0/P1 清理。开始前提交全部既有修改为 `0ea5818b`；本轮修改尚未再次提交或推送。
完整证据根目录：`F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-01/`。
审计是候选清单，当前源码与验证结果决定删除范围；P2 的跨资产/描述符/大型类迁移仍需专项。

## Changes
| Area | Implemented |
| --- | --- |
| Foundation defects | Equal 参数语义与 Shader 38 处调用同步；多字符/空分隔 Split；64 KiB JSON 读取缓冲；宏保护；动画独立 importer version=2；公共头命名空间污染与路径大小写 |
| Assets and utilities | 流式 FNV 原语、共享文件摘要、完整 JSON 转义、ASCII lowercase、模块私有 artifact/document helper、Mesh 文档装配、GUID map 查询、严格剪贴板编码 |
| Dead code and build | 核实后删除实验/空壳/旧 UI 文件、TextParser/旧文本 archive、无效 runtime/pass 接口与状态；移除 ImGuizmo/ImNodes 集成；简化四个源清单；Unity 默认关闭 |
| Rendering | 合并 Bindless root-signature 与附加反射路径；移除旧 Bind/转换器/停用 MaxZ 持有和无用 GPU CB；WireFrame 绑定当前 RG handles；保留 RHI/Render 桥与活跃 TextureHandle |
| Editor/test boundary | 生产 Editor 仅 Debug 包含 harness；独立 EditorTestHarness 保留优化测试入口；移除 Test 反向 include、重复 STB 实现与死方法/载荷；保留服务端权限策略 |
| Native Editor UI | 统一表单、语义样式、颜色弹窗和预览输入；Dark/Light 配套；ResourceBrowser 缓存归 EditorLayer；修复资产值高度与 Mesh pending 重绘；保留 Common/Frame Debugger 活跃入口 |

## Build
- 默认 `cmake --build --preset build-debug` 通过（`build-09.log`，该调用退出码 0）。
- Editor、EditorTestHarness、Player 与直接相关 smoke targets 均已 Debug 编译链接；最后 Common 单 TU 修复通过 `build-common.log`。
- 增量修复期间暴露的错误及处理摘要见 `m2-validation.md`；日志保留原失败，不覆盖或把失败记录改为通过。
- Release 未编译。已生成的两目标四配置工程检查通过：生产非 Debug 排除 harness、独立目标保留 harness，且独立目标不进入 ALL_BUILD。
- 正常 codegen 删除 TestObj 反射并补齐基线已声明的 Text wrapping 字段；UI/Widget round-trip 通过。

## Automated results
| Check | Result / evidence |
| --- | --- |
| 19 CPU groups | PASS；`cpu-results.json` 保留首轮结果，Hygiene/Depth 最终复跑见 `cpu-final/results.json`；额外 UI/Widget、asset record、font cache 日志各自留存 |
| Script / Animation / Automation | 13/13、16/16、31/31 PASS；覆盖 snake_case 生命周期、完整 C0/中文/u64 JSON、权限忽略策略及 adapter fallback |
| RHI public headers | 17/17 独立 C++20 编译通过；dependency errors=0；`rhi-public-headers/compile-results.json` |
| Inspector | shared_editor_forms 实际布局断言 PASS；25 components / 198 field undo-redo checks；`inspector-smoke/run.log` |
| Package | 当前 Debug AiluBuild/Engine Cook 10 assets / 281 files；PackageVerificationSmoke 82/82；独立 FNV 核对 19 文件及 10 Cook records；`package-validation/validation-summary.json` |
| Python contracts | MeasurementContract 5、RenderCpuBenchmarkReport 10、E2eBenchmark 44 PASS；另 217 Python 文件及 PowerShell 语法检查通过；证据在同任务 `20261202-automation/` |
| GPU binding | 7 GPU cases / 133 checks PASS；D3D12 errors=0；`bind-normal/binding-analysis.json` |
| GPU state / DXR | 25 cases / 38 transition subresources PASS；D3D12 errors=0；`state-normal/numeric_analysis.json` |
| Shader / PSO GPU | 实际 graphics/compute/DXR 创建、动态绘制像素、热重载和 1207 次并发 snapshot 读取 PASS；`shader-snapshot-gpu.log` |

Package 验证仅使用冻结 runtime suite 作静态输入，未启动 Player，`runtime=not_run`。AssetMigrationSmoke 执行 record 模式；未把当前生成记录宣称为历史 replay。
GPU 运行使用 Debug layer，未开启 GBV；这些结果不构成性能收益结论。

## UI evidence
`ui-validation/RESULT.md` 是完整图像、交互、退出与恢复记录。
- run01/02 缺少隔离 shader include 目录导致全黑，作无效视觉证据保留。
- run03 揭示资产信息值高度为零及 Mesh 预览未消费 pending；修复后 run04 双主题 Inspector、Mesh/Material/Texture 表单已实际看图。
- 原生 Mesh orbit/pan/zoom 的相邻 ROI 平均 RGB 绝对差为 46.4169 / 15.3475 / 13.9509，配套截图确认实际重绘。
- Common 追加检查抓到本次遗漏的 ImGui::End；恢复原按钮与 End 后正常打开/关闭，退出码 0。未把先前被终止的断言实例记为正常退出。
- 最终 hash 检查：Editor/Res 73 文件与隔离 Assets 41 文件均未改变；仅关闭本任务启动的进程。

## Known follow-ups and limits
- P2-1、P2-2、P2-3 未实施：描述符/纹理解码终局、跨资产枚举/拼写/API 迁移及大型类拆分。
- 审计 §2 的路径安全/原子写收口、UIBrush 工厂，以及部分零使用小符号/大块历史注释，留作后续独立核实；本轮没有宣称穷尽全部建议。
- 默认 Mesh 预览材质仍呈黑色轮廓；显式 Material（金色球）与 Texture 预览正常。该材质问题根因尚未定位，未计为材质外观验收通过。
- WireFramePass 专项视觉未覆盖：现有窗口捕获未包含 ImGui 控件，未可靠点击模式；当前代码绑定、构建与通用 GPU 回归已验证。初始 Lit 保持。
- Texture Inspector 出现 Render::SamplerDesc 类型/缺少 builder 诊断；来源未判定，不宣称运行日志全净。内置 Type 注册保留分配警告属于已有架构记录范围。
- 审计误判修正：TextureHandle 有活跃调用；真实 CSV 毫秒字段保留；ResourceMgr::Release 有一个迁移测试调用，已转为既有 UnRegisterResource 并通过资产回归。

## Final review
生成文件通过正常生成流程更新；删除源的 CommonView 孤立生成文件同步移除。大小写重命名使用 Git 两步记录。
两个长期零字节 Git 锁及旧测试冲突副本保存在证据目录；暂存区已与基线对齐，未覆盖工作区源码。
最终仍在 master；差异格式检查通过。本轮实现和验收范围完成，以上后续项保持显式记录。
