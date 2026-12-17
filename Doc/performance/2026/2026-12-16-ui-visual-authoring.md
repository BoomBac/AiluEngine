# M5：保留原生 Widget owner 的声明式创作与局部视觉配方

## 问题与背景

M4的park HUD由Python手动展开Widget JSON、元素GUID和slot字段。继续增加经营信息、暂停菜单和多比例验证时，重复描述这些底层字段会扩大创作代码，并容易把容器slot、手工修改与保存边界混在一起。场景视觉调整也容易演变成每次创建一组新灯，或重复写没有变化的字段。

## 根因与分析

成本分成创作重复工作与运行时工作。Widget仍需完整的原生数据树；缩短Python源文件并不自动降低原生布局或绘制成本。原生ui.describe已公开控件默认值和child_slot，ui.validate/patch已有业务校验及revision/Undo，缺的是薄的typed AST与明确的局部操作。灯光/相机已有公开component writer，重复应用不需要重新创建实体。以上为源码事实，没有前后Tracy或同负载时延对比。

## 方案与数据流

WidgetBuilder把typed leaf/container转为既有WidgetAsset body，node ID按asset URI+ID派生稳定GUID；slot来自原生schema。单个builder缓存schema，图像引用仍通过AssetSystem身份解析。创建前调用原生validate并检查明确的valid结果；add_child/set_text只发送选定子树或属性的ui.patch，带expected_revision，不重写其他字段。保存是独立显式操作。

视觉配方只修改显式owner光源及选定相机projection，用当前Scene GUID/revision和已观察字段防止覆盖手工编辑。相同preset且字段未变时返回no_change，不发送编辑事务，也不创建更多灯。Restore恢复已捕获字段；新建的零照度工具灯保留复用，不伪装成整场景/资源生命周期回滚。

## 性能原理

AST编译与原生验证均为有界O(N)树处理，没有新runtime解释器。schema缓存避免同一builder多次读取固定描述；局部patch减少向owner发送未变字段及重建整树的需求，但inspect仍读取当前树，native验证/Undo也有成本。稳定GUID使相同内容可被现有owner识别为复用，不因随机元素ID导致内容冲突。

重复视觉应用仍进行Scene/字段检查，只有需要变化时才提交常量规模的component属性事务。它避免冗余authoring写与实体分配，不宣称省掉所有渲染或影子资源开销。

## 工程权衡

这是有限控件与slot的便利层，不是CSS/动态表达式或通用布局系统；不支持的slot/role明确拒绝。局部patch保守拒绝stale/dirty状态，代价是用户需要明确保存或重新观察。模块只保证自己管理的字段，不能回滚任意外部callback或全局渲染配置。原生颜色/字体/按钮状态继承现有theme，少量持久font override用于游戏可读性，不改变Editor全局主题。

UI捕获复用已有ViewCaptureService的严格合成/读回证据路径；新增的gameplay.capture widget_handles参数只接通现有owner。普通无UI参数调用不变，不向Renderer热路径加判断或新capture框架。

## 效果与验证

当前证据为Python协议/AST测试、Debug与定向原生验收；最终路径和结果在当前ExecPlan的M5记录。不得从生成PNG、非黑像素或理论操作数推断实际交互/视觉通过。最终验收后补记已有RPC/节点/代码量证据；不为本笔记另跑耗时benchmark。没有网页A/B或稳定加速倍数结论。

## 可迁移经验

在权威owner前加薄的编译层，可让创作接口接近需求语言，同时继续复用原生校验、身份和事务。性能和安全应同时考虑：少发未变字段，但不能用缓存跳过revision与源身份；用语义ID保留用户可编辑对象，而不是用重新生成掩盖冲突。

## 源码索引

- `Tools/GameCreation/ailu/ui.py`：typed AST、schema编译、局部patch与保存。
- `Tools/GameCreation/ailu/visuals.py`：显式字段receipt、preview/apply/no_change/restore。
- `Tools/GameCreation/examples/ui_kit/`：普通Widget与Lua的实际消费。
- `Editor/Src/Automation/AutomationGameplayService.cpp`、`ViewCaptureService.cpp`：live Widget句柄、run/step与实际复合/读回关联。
- `Editor/Src/Assets/WidgetAuthoring.cpp`、`AutomationUIService.cpp`：原生权威校验、revision与Undo。

## 验收中发现的成本与修正

真实重复创建首先暴露了 `ui.describe` 每次构造 child slot 时生成的 `object_*` 名称。即使元素 GUID 稳定，原生 owner 的内容比较仍会把这些名称识别为不同内容，返回 `widget_content_conflict`。SDK 现在为 slot 派生 `<node_id>.slot`，保留原生类型和属性语义；不会通过忽略差异或覆盖资产来伪装幂等。跨两份真实 schema 的相同 AST 编译比较、单测和原生重复创建共同验证此修正。它避免无意义冲突和人工重试；没有请求时延收益的实测对比。

三比例连续隐藏窗口验收曾触发 `Font size cache budget exhausted (32 instances per face)`。源码 `FontRasterFace::GetSize` 按精确 26.6 像素尺寸缓存，各次中间缩放会保留新的字体尺寸；样例原先混用 24/22/20/18 和默认 8px。恢复按钮实际截图中文字过小也是直接证据。样例和布局 helper 统一使用 20px 正文/按钮及 24px 标题，余额保持 monospace 字体角色，减少同 face 的尺寸组合。最终连续三比例验收不修改 font cache 上限，也不新增淘汰框架；任意大量连续缩放仍可能耗尽现有缓存。这里的收益是操作/尺寸组合减少及实测该用例完成，不代表通用字体性能或长期无限缩放保证。

初版隐藏窗口调整把请求的 Win32 尺寸当作实际尺寸，在桌面边界限制后反复追逐错误目标。验收 helper 改读实际 `GetWindowRect`，按实际 GameView 尺寸调整窗口；这是验收效率/正确性修正，不是渲染性能优化。PNG 的实际宽高与 Widget metadata 独立核对，原失败结果保留。
## 最终证据范围

最终Python84/84、Debug build04、WidgetAssetValidation/Authoring、完整GameUIRuntime/InputScaling均PASS。ui-run08的12节点HUD与6节点menu重复创建复用身份；增加Status子树后人工文本/slot保持，实际callback与钱包/placement行为通过。preset重复应用在原生测试返回no_change且实体数不增加，2D中心ROI亮灯前后均值差为[0,0,0]。这证明各自行为，不是同负载耗时收益。

环境是Windows Debug / DX12 / NVIDIA GeForce GTX1050。预设固定相机960×540；实际三比例GameView856×478、771×478、602×478；标准Player1600×900，隐藏运行并串行持锁。视觉审查证明基本可读性，窄窗口仍遮挡部分场景。证据根目录为 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5/`，最终汇总 `final-20261216-01/acceptance-summary.json`，过程失败均保留。没有新增计时benchmark、稳定加速倍数、网页A/B或无限连续缩放结论。