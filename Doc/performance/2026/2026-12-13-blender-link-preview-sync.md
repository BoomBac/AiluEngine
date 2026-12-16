# Blender Link 快速预览：显式选择材质生产成本

日期：2026-12-13。证据等级：源码、Debug构建、CPU/Python合同测试、真实Blender→Engine原生控制/结构验证及窗口截图。Preview是用户允许的近似策略，不是与Full等价的保真加速。

## 问题与背景

The Shed的只读分析能在约1.35秒说明1081个网格/原型和1275个Bake槽引用，但原Sync必须执行完整材质转换。仅想先看几何与贴图的用户仍需等待材质Cycles与图像生产。
用户因此要求Preview/Full两模式，并随后明确保留Preview中的World烘焙。此修改将质量/成本选择变成一次显式同步合同，Full默认质量与持久化不变。

## 根因与分析过程

跳过一个material_bake.export入口不足以实现快速预览：object_needs_bake会引导网格准备atlas；材质路径还能进行scalar channel转换、base/alpha合成、EXR转换；incremental dirty flush原本不拥有统一ExportSession。若只改首次FullSync，后续材质编辑仍会进入完整生产。
此外，缓存包含派生材质payload、prepared mesh和导出图像路径。Preview期间编辑源图/节点后切回Full，复用旧payload会产生错误结果。单一模式字符串也有协议风险：旧add-on可能忽略它并执行Full。

## 实现方案与数据流

Editor默认选择Full Transfer，另有Quick Preview；用户点击Sync时发送mode，选择控件本身不切换当前增量。新可选feature sync_modes_v1必须协商，旧peer不能接收Preview请求。Begin同步携带策略，Engine真实成功End才更新最后成功模式。

Link拥有本连接的sync_mode。Blender主线程ExportPolicy提供短期策略，full_sync、object/material导出和dirty flush都进入相同策略；退出恢复调用者上下文，嵌套工作不能偷偷改模式。ReadOnlyAnalysisSnapshot明确按Full判定并恢复策略。
Preview的ExportSession只拥有临时metadata cache，不启动材质PNG worker/设备设置。requires_bake/object_needs_bake短路，材质和网格绑定使用独立Preview GUID域，网格保留原求值UV。材质使用可用常量及主图像分支，缺少支持的surface也发送常量fallback；空间映射、额外层、独立alpha、ARM其它通道等允许近似，不合成新全图。无外部文件的packed/generated图片仍可必要提取。

跨策略失效材质payload、atlas及派生图片cache，但不删除可能仍被接收者读取的文件。Full保持原身份规则、默认2048分辨率、烘焙与持久化；返回Full会重新生产已失效内容。
World继续调用原world_signature/_bake，提供lighting/background；World与材质模式无关，所以模式切换本身不失效World。源World/图片编辑仍按既有signature机制更新。

## 性能原理

Preview消除的是用户当前选择不需要的材质求值、atlas、像素遍历、编码和文件生产。外部贴图直接传原路径，避免把路径元数据变成CPU全图处理。几何求值、buffer传输、Engine Apply及资产持久化仍执行，不能将这些必要工作省略来宣称更快。
轻量policy包住增量入口，避免每个空闲timer tick启动完整bake session。模式分离的身份与cache失效将成本策略变化与资源一致性绑定起来，避免“更快但读旧资源”。

## 工程权衡

Preview可能遗漏程序纹理、空间映射、复杂混合、独立alpha及通道语义。其UI明确说明效果近似，且不会改变默认Full或源材质属性。与Full不能进行保真等价性能比较。
Preview/Full不同材质域会增加切换时的资源写入；使用既有FullSync End/prune与资产发布，未绕开持久化。World烘焙按用户要求保留，其成本不计入“零材质烘焙”。

## 效果与验证

产物根：`F:/AiluEngine/TestArtifacts/blender-link-sync-modes/`。
统一build-debug通过；ControlSmoke 1037项、Persistence/MeshCache smoke通过；pure Python生产函数合同26项；native01真实菜单/Dropdown/Sync、Analyze、增量与模式切换22项通过。既有legacy-wire01真实Blender合同95项通过。

native01使用2个quad：一个Direct图材质，一个UV Noise×Image复杂材质；8×8只是显式源图，没有改2048 bake配置。

| 检查 | 实测结果 |
| --- | --- |
| Preview材质生产入口 | export_materials/prepared_mesh/scalar_texture/base_alpha调用均0 |
| Preview增量 | 节点roughness、顶点位置、对象transform真实应用Engine；只选Full不改变Preview stream |
| Full材质生产 | 两次Full各执行1个实际bake batch，分辨率2048；实际PNG尺寸2048×2048 |
| 缓存/绑定 | Preview→Full→Preview→Full成功，材质身份隔离、非checker、几何存在，返回Full重新烘焙 |
| World | Preview编辑后原World _bake调用1次，约0.1638s；真实Engine Environment组件已应用 |
| 正常退出 | Editor/Blender exit0，12项共享文件恢复，cleanup_errors为空 |

同一已编辑小场景在相邻Preview/Full传输中的Blender生产端generation分别约2.65ms/2278.35ms（原生日志）；前者允许材质近似，后者执行真实2048生产，工作量不等价。Host记录的相应验证阶段约2.484s/5.594s还包含原生点击、轮询和实体检查，不能视为纯传输或Engine Apply耗时。此为单次功能诊断，不是重复采样benchmark，也没有新的The Shed Preview全景吞吐或完整材质视觉对比。
两张实际Light/Dark窗口截图已逐一查看，布局和提示一致。完整模式本次验证正常生产路径及默认分辨率，不扩称所有Blender shader像素等价。原Performance M3未验收结论不变。

## 可迁移经验

质量分层应显式作用于整条生产与更新链；只在入口绕过重任务，容易在下游或下一次编辑中重新触发它。缓存key、身份与失效范围必须包含策略语义。
新增影响成本的协议选项需要能力协商，不能假设旧端会理解；尤其当忽略选项会触发用户明确不想执行的昂贵工作时，应在发送前拒绝。
共享且语义相同的World工作不应仅因材质策略切换而失效；将各类成本分开测量，才能判断保留哪些工作值得。

## 源码索引

- `Tools/Blender/ailu_live_link/material_bake.py`：ExportPolicy、ExportSession、ReadOnlyAnalysisSnapshot、Preview route/identity防线。
- `material_sync.py`：_ExportPreviewMaterial、_PreviewImagePath；`object_sync.py`/`dirty_tracker.py`：全量和增量策略入口。
- `addon.py`/`connection.py`/`protocol.py`：连接策略、显式命令与能力协商；`world_sync.py`保留原实现。
- `Plugins/BlenderLiveLink/{Inc,Src}/LiveLinkControl.*`、`LiveLinkServer.*`、`BlenderLiveLinkPlugin.cpp`：请求校验、匹配Begin/End与状态。
- `Editor/Src/Widgets/BlenderLinkWindow.cpp`：原生选择/提示/实际成功模式。
- `Test/BlenderLinkControlSmoke.cpp`、`Tools/Blender/tests/sync_modes_smoke.py`、`Test/BlenderLinkValidation/sync_modes_{native,fixture}.py`：各证据层入口。
