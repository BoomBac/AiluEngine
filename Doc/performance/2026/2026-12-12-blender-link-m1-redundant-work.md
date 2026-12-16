# Blender Link M1：消除会话内重复工作

日期：2026-12-12。范围：Blender 材质分析、临时 bake target、scalar PNG 转换和插件材质用户查找。本文记录已实现的局部机制，整场景吞吐和内存峰值改善尚未成立。

## 问题与证据边界

The Shed 的 M0 生产在 4312.377s 仍未发送 End，由用户停止。2840 次 Cycles pass 累计 3014.067s；材质分析约 2.563s。Engine 失败窗口中，材质全表查找 172068 records 约 0.117s，纹理加载、解码、mip 和持久化远大于它。因而本次优化减少确定存在的冗余工作，不能解释为已解决 71.9 分钟的主要瓶颈。原有 device removal / AV 和完整场景未验收的事实保留。

原实现中，同一源材质在多个对象、多个槽位的身份和路由查询中反复遍历节点；每对象还复制历史已发送材质集合。bake 每 channel 为每个非目标槽创建独立的同分辨率 float RGBA image。scalar 转换按消费者材质和输入名区分，即使源图和采样通道相同也重做。Engine MaterialUpsert 则扫描所有对象的材质槽表，寻找少量真实用户。这些成本由源码与对应操作计数确认；它们在不同场景中的 wall 占比需要实测。

## 源快照内的分析复用

沿用现有 `ExportSession`，只缓存源材质纯 bool、对象 route、GUID/identity string 和 evaluated 槽/UV metadata。不保留临时材质节点、socket 或已经释放的 evaluated mesh。进入会话冻结源 pointer 集，临时克隆不进入此缓存；退出、异常和显式源失效清除分析。增量路径没有这个 scope 时继续直接求值。

调用顺序仍是先修复 Object GUID，再首次计算材质路由和 bake identity；没有改变 identity 算法。Blender 主线程同步导出期间源 snapshot 不变。测试或脚本若在同 scope 主动改 pixels/reload，必须显式调用原有 invalidation hook；不能用 `is_dirty` bool 推断连续编辑的 revision。新颜色空间、尺寸、通道也参与 scalar key。

原来每对象构造 `set(sent_materials) | payloads.keys()`，开销随历史集合增长；现在分别查询两张已有表，并用本对象的 scheduled 集合去重。避免把一次 membership 问题变成历史全集复制。

纯 Python 固定 snapshot 对照中，底层 direct 分析调用 1217→11，路由、GUID、重复/空槽、OBJECT override、嵌套/空间图、BAKE/DIRECT、GUID repair、显式失效及异常恢复等价。这是操作计数证据，不能转换为全场景加速百分比。

## 非目标槽共享独立 dummy

每 channel 的真实输出 target 保持独立；非目标槽统一指向一个额外的 dummy material/image。仍使用原分辨率、float RGBA、色彩空间、active image node、slot index、polygon material_index 和 UV。非目标 faces 可以彼此覆盖 dummy，但不能写入真实 target。channel finally 只释放该 dummy 一次。保留 `AILU_BLENDER_BAKE_SHARED_DUMMY=0` 原路径用于对照和回退。

2048²×4×4 bytes 约 64 MiB/float image 是像素存储量估算，实际 Blender/Cycles 峰值还包括额外数据。在 12 槽 CPU 原生 fixture 的单目标场景中，每 pass dummy 数 10→1；真实 target 数、pixels 和五个必要 pass 不变。源 UV 故意重叠，覆盖 color、normal、scalar、emission 和 coverage。单/双 target、64/32 显式测试尺寸的旧策略 A/A 与共享策略输出 PNG 字节一致、解码 max difference=0；异常注入后 source/datablock 数恢复。没有降低生产默认 2048，也没有把分配量估算称为进程峰值测量。

真实 The Shed 子集保留 AUTO/2048：`panel_screw_022`（140 triangles）与 `plank_021`（12 triangles）的源槽、route/GUID、geometry/UV 及编码 mesh 对照一致。前者 `shed_brackets_metal` 在前后两臂各执行原生四个必要 pass；四张 2048 PNG 解码差异全部为 0，原 blend 和所选依赖 hash 不变。这个单槽样本没有 dummy 节省空间，主要证明真实源数据的输出未变；它不是全场景 Full Sync 或稳定 wall 改善证明。

## Scalar 按输出语义共享

PNG 像素由当前 image snapshot、channel/luminance、尺寸、colorspace、float 属性及 encoding version 决定，消费者 material/input_name 不改变数学结果。因此 key 删除消费者身份，加入会话 revision 和完整输出语义，文件名使用完整 key 的 SHA256。保存成功且文件存在后才发布 ready path；失败不会留下可命中的 cache。会话结束清除 key/path 映射，不增加长期 float array 或跨进程索引。

同一 source 的同 channel 两个消费者在原生 fixture 中只转换一次（2→1）；不同 channel/colorspace 各有独立路径。旧模块 PNG 与新模块逐像素相等，固定 luminance/R/alpha 独立预期、packed edit/失效和源数据块恢复均通过。Engine 仍按自己的完整导入语义识别 Texture；没有改变 sRGB、normal、sampler 或资产持久化契约。

## 材质反向用户索引

Session 保留原 `object_guid -> sparse ordered slot vector`，增加 `material_guid -> set<object_guid>` 辅助表。Update 对非空槽身份去重，以 old/new 差集维护反向边；Remove/Clear 集中处理 delete、type change、End prune、实例和 reset。无 mesh 的 metadata 仍记录关系，最终 PublishMesh 仍从原有有序槽表绑定。

MaterialUpsert 查询用户集合后，继续检查 entity alive、mesh、component 和 slot mapping。每材质访问从全表 O(N) 候选变成 O(U)；代价是每对象更新需要 old/new 槽去重和反向关系内存 O(R)。所有对象都使用同一材质时 U=N，不能承诺更快。新计数分别记录 lookup、miss 和实际 visited，旧 records_scanned 现在统计实际访问而非假设全表数量。

纯 CPU smoke 使用 forward 表独立重建 oracle，并扫描分配失败点验证可恢复异常下的两表一致性。MSVC Debug STL 的 noexcept move 内部 iterator proxy 分配会在 global-new 故障注入时 terminate，因此独立 fault target 使用 `_ITERATOR_DEBUG_LEVEL=0`，不改变 production Debug STL/Engine ABI；不能将该测试扩大为生产 Debug OOM 恢复保证。

真实 CPU 结果为 4 个实际用户 vs 4100 条旧全表记录，生命周期/rebuild oracle 和 28 次可捕获分配失败回滚通过。

## 有界真实输入的 Engine 集成数据

从原场景生成只含上述两个实际 mesh、必要父链、原 Still_01 相机和 World 的临时副本，源几何/UV/槽/transform 在裁剪前后独立一致，依赖路径绝对化并记录 hash。固定 GUID 的同一副本 SHA256 为 `92550884f9d1445ef0f78cd64125b7ecca1c1d8082c4a81f19cd95c42d26d619`。两臂均保持 2048/AUTO，使用相同 Debug Editor/Engine/Plugin、同渲染配置，分别载入 M1 前/当前的两份 Blender 模块；Engine 已含新反向索引，因此该表不提供 C++ 前后吞吐对照。

证据：`sb/scene_0/summary.json`、`sa/scene_0/summary.json` 和独立 `shed-native-ab-fixed.json`（35 checks PASS）。以下均为单次顺序采样，系统缓存、后台负载未受控；不计算稳定提升百分比。

| 指标 | before Blender modules | M1 modules |
| --- | ---: | ---: |
| Blender export/drain scope | 20.495 s | 18.976 s |
| Engine Begin→next-tick report window | 20.619 s | 19.716 s |
| Engine Apply inclusive / 12 messages | 1.114 s | 1.049 s |
| Material parse/bind inclusive / 2 | 1.045 s | 0.983 s |
| SaveCandidate inclusive / 13 | 100.865 ms | 95.841 ms |
| SaveDatabase inclusive / 13 | 26.669 ms | 24.640 ms |
| GPU Scene update / 7 | 3.973 ms | 3.811 ms |
| BVH rebuild / 7 | 2.726 ms | 2.080 ms |
| TrimResidency / 窗口 frame 数 | 96.163 ms / 1874 | 150.707 ms / 1790 |
| 采样 Blender private peak | 1,722,658,816 B | 1,722,880,000 B |
| 采样 Editor private peak | 4,196,659,200 B | 4,266,250,240 B |

这些时间相互嵌套，不能相加。维护窗口帧数不同，不能把累计 TrimResidency 差异解释为每帧优化/退化。1s PSAPI 已知 owned PID 的峰值是下界，encoder child 和 GPU budget unavailable；没有确认内存峰值改善。

两臂均 2 mesh / 152 triangles / 324 loop vertices、2 material、8 个 2048 bake target/pass、33,554,432 target pixels、0 dummy、7 PNG jobs、7 Engine texture cache misses、13 次 SaveCandidate / SaveDatabase、28 次文件写入与 104 条累计数据库 entry 写入。持久化没有被省略。raw mesh 除 revision 外的几何/UV/槽 payload、材质 factor 和纹理内容 hash 一致；独立 source→wire→实际 Engine 检查无 fallback。实际接收 Begin/End、Engine end_applied、GPU健康和 owned 清理均通过。

原相机请求/曝光/投影/分辨率/AA 配置完全一致；actual position/VP 在两次 frame schedule 间相差一个 float32 ULP（2.384e-7），显式限制为 2e-6。GBuffer 三帧字节一致；FinalBlit A/B max=2/255，等于旧臂三帧 A/A 噪声（允许 A/A+2e-6），不宣称最终图字节一致。初次比较完整 camera JSON 因绝对 frame 与派生浮点值差异 FAIL，保留 `shed-native-ab.json`，没有覆盖。这里验证有界来源等价，不代表原始完整场景已导入或全景视觉认证。

## 验证、失败尝试与权衡

证据根目录：`F:/AiluEngine/TestArtifacts/blp1/`。`build-debug.log` 是一次整合 `build-debug --target ALL_BUILD BlenderMaterialIndexSmoke` 构建；CPU fault fixture 后续只重编独立 test target，不重复整合编译。

- `analysis-pure-final/summary.json`：固定 snapshot 分析语义与操作计数。
- `dummy-native-02/summary.json`：原生 A/A/B target 像素、资源隔离、恢复及异常清理；01 因 bpy.ops 动态代理导致 spy 未挂接而失败，未覆盖失败证据。
- `scalar_native_02/summary.json`：20 项原生 PNG/生命周期检查；01 使用 colorspace setter 前的旧 generated pixels 作为预期而失败，02 明确记录 setter 后真实 buffer，再与旧模块精确对照。
- `shed-subset-01/summary.json`：真实来源有界对照；不等同全景 GPU 验收。
- `material-ab.json`：固定 1408×768 / AA0 小材质场景，三帧 albedo/lighting-final/mutated albedo，旧臂 A/A=0、A/B=0，PNG/DDS 字节一致；两套原生 runner 均通过155项绑定及46项图像检查，增量往返和实际 marker 图查看通过。
- `material-index-smoke-fixed-02.log`、`fidelity-native/assertions.json`、`dirty-native/m3_stateful_smoke.json`：CPU索引、原生默认质量及dirty/save-reopen回归。

小场景集成还发现旧 test exporter 把既有四条 atlas LRU 拥有的 detached mesh 算作泄漏。修正为只允许明确由该 owner 持有的最多四张 mesh；其他新增/删除仍失败，最终 invalidate 清理。相机 adapter 用 source view_frame 推导 vertical FOV，与当前实际 Camera setter 对齐。测试工具的启动 grant、等待 oracle 和图像分析依赖问题均需单独记录，不能当生产性能收益。

不在这里改变 mip、异步 decode、持久化、Scene dirty 或 Residency。它们属于后续里程碑/独立问题；缓存失效契约、真实像素与资产正确性优先于减少操作次数。

## 可迁移经验与源码索引

先区分“决定输出的语义输入”和“消费输出的调用者”。纯分析可在明确 snapshot 生命周期复用，输出转换可按完整数学语义共享，消费者查找应使用反向关系。三者都需要具体 owner 和失效点；只使用 pointer、文件名或 dirty bool 的无界缓存容易隐藏错误。分配减少必须同时证明真实输出与 cleanup，而局部计数下降必须与整场景收益分开报告。

- `Tools/Blender/ailu_live_link/material_bake.py`：ExportSession、_MaterialAnalysis、_ObjectAnalysis、prepare_object_materials、_export_materials。
- `Tools/Blender/ailu_live_link/material_sync.py`：Begin/End/ClearExportAnalysis、_can_export_direct、_export_scalar_texture。
- `Plugins/BlenderLiveLink/Inc/LiveLinkMaterialIndex.h`：两表差集算法；LiveLinkSession 的 Update/Remove/Clear 与 UpsertMaterial 调用点。
- `Test/BlenderMaterialIndexSmoke.cpp` 与 `Test/BlenderLinkValidation/m1_*.py`：独立 oracle、原生对照和故障清理证据入口。
