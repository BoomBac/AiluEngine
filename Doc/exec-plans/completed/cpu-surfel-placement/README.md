# CPU Static Surfel Placement

状态和入口：[progress.md](progress.md)。原入口：[稳定原入口](../../active/cpu-surfel-placement-execplan.md)。

## 1. Purpose

当前 Surfel GI 实验曾在 GPU 动态放置路径中出现圆盘状伪影。由于放置、光照积分、空间查询、重建等环节同时参与，很难确定伪影的来源。

本任务不尝试直接消除最终 GI 的圆盘伪影，而是先消除**动态放置的不确定性**：在 CPU 上扫描静态场景 Mesh，通过三角形最长边细分与空间排斥，生成分布相对均匀、位置和数量固定的 Surfel 点集。

完成后，使用者能够在编辑器中观察采样点、法线、覆盖率及间距，并将同一份静态点集交给现有 GI 流程反复实验。CPU 放置模式可以长期保留为 Debug / Reference 路径。

## 2. Scope

- 读取当前场景中符合 Surfel GI 参与条件的静态 Mesh 实例及 CPU 可访问的顶点、索引数据。
- 将实例几何转换到世界空间，构建用于表面采样的三角形。
- 生成高密度、确定性的三角形表面候选点。
- 使用 CPU Uniform Spatial Hash Grid 进行贪心空间排斥（近似 Poisson Disk Sampling）。
- 输出固定位置、几何法线、采样间距、稳定索引和必要表面归属信息的 Surfel 集合。
- 接入现有 Surfel 数据上传、编辑器可视化与显式重建入口；优先复用，不构造第二套 GI 系统。
- 提供可重复运行的 CPU 测试、分布统计及覆盖率验证。

## 3. Non-goals

以下内容不属于本任务，不得作为顺手重构或提前实现的内容：

- GPU Surfel Placement、屏幕空间生成、相机相关的动态密度、LOD、回收与生命周期管理。
- 动态 Mesh、骨骼动画、变形 Mesh、实时更新 Surfel 位置。
- 光线追踪、半球采样、辐照度累积、EMA、多次反弹或光照传播算法的修改。
- GBuffer 结构调整、像素级 Surface ID 输出、GPU 邻域索引、光照重建或插值核的实现。
- 修复最终 GI 图像中的圆盘伪影；本任务仅提供用于定位问题的静态输入。
- 通用场景烘焙系统、序列化资产格式、异步任务系统、GPU/CPU 混合放置框架。
- 严格的蓝噪声优化、全局最优 Poisson Disk 分布、曲面测地距离或复杂几何拓扑重建。
- 大场景生产级性能优化。首先保证小型实验场景的正确性与可解释性。

## 4. Architecture Constraints

1. **CPU 放置是数据生产者，而非新渲染路径。** 将算法尽量组织为接收三角形、配置并输出 Surfel 点集的 CPU 函数，场景提取、GPU 上传、Editor UI 位于各自现有职责边界内。
2. 不得在逐帧渲染热路径执行场景遍历、三角形细分或候选点排斥。仅在显式 Rebuild 或既有场景初始化机制允许的一次性构建阶段执行。
3. 不依赖相机、屏幕分辨率、GBuffer、光源、材质颜色、帧索引或时间；改变这些输入不应改变放置结果。
4. 使用世界空间几何法线（Geometric Normal），不使用 Normal Map 或插值 Shading Normal。
5. 放置间距、可视化圆盘半径、未来光照重建半径必须是独立概念。CPU 放置不得根据光照重建半径决定点集。
6. 不新增不必要的虚接口、注册表、Manager、全局 Singleton、跨模块公共头文件或第三方依赖。优先复用 AiluEngine 数学类型、场景遍历接口、容器及 Surfel 上传流程。
7. 若现有 GPU Surfel 结构已能承载必要几何数据，保持其布局不变；如缺少仅供 CPU 验证的 Surface ID，可保留在 CPU 元数据中，不得因此扩张 ShaderInterop 或修改 GBuffer。
8. 如果当前 GPU 放置路径仍存在，CPU 模式必须与其互斥：静态点集不允许被后续 GPU 生成、回收、重排覆盖。不得删除仍在使用的 GPU 路径。
9. CPU 放置数据的替换使用已有合法资源更新入口；不得绕过 RHI / RenderGraph 生命周期和线程约束。若缺少安全的上传机制，应优先完成 CPU 结果与 Debug 验证，并记录集成阻塞，不能侵入式重构渲染架构。
10. 遵循现有工程 C++ 风格与约定；变量使用小写下划线，成员变量以下划线开头，静态变量使用 `s` 前缀，常量使用 `k` + 驼峰，类型和函数名使用驼峰。代码按 160 列格式化，避免无意义换行。

## 5. Baseline

### 5.1 已知背景

- AiluEngine 为自研现代 C++ / DX12 引擎，已有静态场景 Mesh、场景求交、RenderGraph、Surfel 实验框架与一定的 Debug 可视化基础。
- 以 `Surfel/02_RedFloor_WhiteWall` 等小型实验场景为候选验证对象；若当前仓库不存在该场景，使用等价平面、红色地面与白墙场景。
- 本文档依据已经讨论的算法设计编写，初稿未检查源码；本次实现已在5.2补录实际核查结论。文中的类型名与接口为建议，不是对仓库现有符号的断言。

### 5.2 源码确认（2026-11-26）

- 当前 Surfel 只剩 Debug Host，旧 GPU placement / GI lighting / deferred gather 已移除；`SurfelDebugData` 64 字节不改布局，`SurfelDebugSource` 按需上传，容量 4096。新结果超容量必须失败，不走其旧 fixture 截断行为。
- Mesh 保留 CPU vertices / submesh indices；直接读 span，不新增常驻几何缓存或 GPU readback。Scene owner thread / 同步帧边界提取，矩阵使用 `GetWorldMatrix()`，世界边叉积给出 winding 法线，镜像不额外纠正行列式。
- 无现存 Surfel GI 材质参与规则；保守基线为启用的 StaticMeshComponent + Opaque 材质，跳过 missing/transparent/alpha-test、骨骼以及实例上的 dynamic/kinematic CRigidBody。Alpha-test 未采样遮罩，不能假称支持。每个源面只生成一侧。
- 实例按 persistent GUID + runtime handle 排序，按 submesh / triangle index 顺序提取；Surface ID 为排序后的 instance + submesh 连续序号，材质缝允许冗余。
- 变换缓存 dirty 时明确失败，等待正常 TransformSystem 更新；不在扫描函数中修改 Scene，不持有 Mesh 指针到扫描结束之后。
- Inspector 已有 Fixture load/clear 原生按钮；M3 的手动 CPU Rebuild 放在同一组件，复用 AddButtonRow / AddFloatInputRow、主题和字体。
- 测试使用现有 CMake smoke 设施；基线没有单独编译，保留工作区已有 dirty changes，与阶段验证一起执行 build-debug。

### 5.3 原始检查清单

Agent 开始编码前先检查实际源码，记录到 Progress / Decision Log：

- Surfel 当前结构、容量限制、初始化、所有权和上传流程；GPU 放置是否仍存在、是否每帧运行。
- Scene、Mesh、Mesh Instance、Submesh、Transform 的 CPU 数据获取方式，以及场景中静态几何的过滤规则。
- 坐标系、单位、三角形绕序、负缩放、世界矩阵和几何法线约定。
- 编辑器中已有 Surfel Debug Draw、Rebuild / Reset、场景切换及资源释放入口。
- 当前测试基础设施、实际构建目标、基线编译与测试结果。

如果 Mesh 的 CPU 顶点或索引数据在资源加载后已释放，先检查是否存在可复用的资产数据或 CPU 几何缓存（例如场景求交使用的数据）。不要为了本任务默认增加全局 CPU Mesh 常驻副本或 GPU Readback。若不能合法获取几何，记录阻塞及影响；可先用独立 CPU 三角形测试完成算法验证，但不得宣称场景扫描已完成。

## 6. Target Outcome

在固定静态场景、固定放置间距和随机种子的条件下：

- 可通过明确入口生成并替换一份 Surfel 点集。
- 每个有效 Surfel 都位于源三角形表面，具有正确且归一化的世界空间几何法线。
- 在同一平面、同一表面分组中，Surfel 不出现小于指定排斥间距的重复采样，并具有可验证的最大覆盖距离。
- 薄墙两侧、独立相邻表面、几何折角不会因为距离接近而被错误合并。
- 相同输入反复构建得到相同结果（至少同一程序版本、相同平台及稳定输入顺序下）。
- 支持原有 Surfel Debug 可视化；若当前 GPU 接口可用，能够把静态点集上传，并在后续帧保持位置、数量、索引不变。
- 提供可核查的测试与统计报告，而非仅凭圆盘显示判断算法是否正确。

### 6.1 配置及语义

| 参数 | 建议默认值 | 语义 |
| --- | ---: | --- |
| `sample_spacing`（h） | 0.2 世界单位 | 相容表面上采样点的最小排斥间距 |
| `candidate_max_edge` | 0.5h | 细分后的三角形最大边长；第一版固定比例 |
| `normal_dot_threshold` | 0.95 | 空间排斥所需的法线相容阈值 |
| `plane_distance_threshold` | 0.1h | 两点沿各自法线方向的允许距离 |
| `seed` | 2026 | 稳定的候选点洗牌种子 |
| `debug_disk_radius` | 0.5h | 仅影响 Debug Draw，可单独调整 |
| `reconstruction_radius` | 3h（后续实验建议） | 未来光照重建支持半径，不属于 CPU 放置配置 |

若引擎世界单位不是米，应按实际单位解释默认值。`sample_spacing` 必须为有限正数，并设置合理的最小值、候选点数量上限与最终 Surfel 数量上限；上限应尊重已有 GPU 容量及 CPU 内存预算。配置非法或预算不足时明确报错，不静默放大间距或截断输出。

## 7. Relevant Files

本节由 Agent 在源码调研后填写实际路径和符号。不要按本文假定目录创建重复文件。

| 职责 | 查找目标 | 修改约束 | 实际文件 |
| --- | --- | --- | --- |
| Surfel 模块 | 现有 Surfel 管理、数据结构、模式选择 | 尽量复用；新增最小 CPU 放置入口 | 见下述源码映射 |
| Scene / Mesh | 场景实例、CPU 顶点与索引、世界变换 | 原则上只读取 | 见下述源码映射 |
| CPU 算法 | Surfel 候选点、三角形细分、空间索引 | 纯 CPU、尽量局部实现 | 见下述源码映射 |
| GPU 上传 | Surfel Buffer 初始化与资源更新 | 复用既有接口，保持布局 | 见下述源码映射 |
| Editor / Debug | Surfel Disk、重建入口、统计显示 | 复用已有 UI 与 Debug Draw | 见下述源码映射 |
| Tests | CPU 单元测试或现有验证工具 | 可自动运行、可报告数值 | 见下述源码映射 |
| Test Scenes | 平面、薄墙、RedFloor / WhiteWall | 尽量复用或使用最小测试几何 | 见下述源码映射 |

建议将新增算法局限在一个现有 Surfel CPU 实现文件，或一对局部 `.h/.cpp` 文件中。不要求将候选生成、排斥、校验拆成多个模块；只有存在实际复用需要时才增加公共接口。

## Milestone Overview

| Milestone | Task | Detail |
| --- | --- | --- |
| M1 | 场景三角形提取、确定性候选生成 | [m1-candidates.md](m1-candidates.md) |
| M2 | 空间排斥、统计与覆盖验证 | [m2-rejection.md](m2-rejection.md) |
| M3 | Inspector 手动生成、Debug 上传、生命周期 | [m3-integration.md](m3-integration.md) |

每阶段验收通过后再进入下一阶段。只读取 README、progress 和当前 milestone。

## 14. Known Follow-ups

- 处理高度弯曲或拓扑复杂表面的自适应密度与可靠分组；当前实例/Submesh 分组只是保守基线，可能在接缝冗余或合并同组的极近同向表面。
- 更高效的候选生成方法（面积采样、规则表面采样等），减少极细长三角形上的细分成本。
- 需要大场景时再考虑流式候选生成、分块、内存优化及并行构建。
- GPU 邻域索引与连续归一化光照重建，独立于本次 CPU 排斥 Grid。
- 辐照度算术累积、可见性验证、Path Tracing 参考对照和圆盘伪影归因。
- 在稳定参考模式建立后，再评估 GPU 自动放置、动态场景和生命周期策略。

## 16. Resume Protocol

1. 先读取README.md 的 Purpose / Scope / Non-goals / Architecture Constraints，防止范围扩张。
2. 检查实际工作区状态、已有变更及 Progress；不要覆盖用户或其他 Agent 的无关修改。
3. 找到最早未通过的 Milestone；只加载并实现当前阶段相关源码与细节。
4. 在修改前补充 Relevant Files、Baseline 和必要的 Decision Log；新发现记录在 Surprises & Discoveries。
5. 实现当前阶段并执行其 Acceptance Criteria。记录命令、实测数值和失败项。
6. 当前阶段通过后更新 Progress / Current Milestone，再进入下一阶段；失败则修复或标记 Blocked，禁止跳过验收。
7. 如果现有模块与本文假设冲突，优先选择最小、局部、可逆的适配。需要跨模块重大改动、修改光照算法或引入新架构时，记录阻塞与方案，不擅自扩大任务。
8. 所有阶段通过后更新 Outcomes，提交具体变更说明、验证报告与剩余问题。不要仅以“已完成”作为交付。

### 实际源码映射

- CPU 算法：`Engine/Inc/Render/Features/Surfel/SurfelPlacement.h`、`Engine/Src/Render/Features/Surfel/SurfelPlacement.cpp`。
- Scene 提取：`Engine/Inc/Render/Features/Surfel/SurfelSceneGeometry.h` 及对应 Src 实现；只读 `Scene` / `StaticMeshComponent` / `Mesh` / `Material`。
- Owner / 上传：`SurfelGI.h/.cpp`、`SurfelDebugData.h/.cpp`。
- Editor：`Editor/Src/Inspector/ComponentEditors/SurfelGIComponentEditor.cpp`。
- 验证：`Test/SurfelPlacementSmoke.cpp`、`Test/SurfelSceneGeometrySmoke.cpp`、`Test/CMakeLists.txt`。

### 完成后的已知限制

- session配置不写入组件资产；修改几何后显式重建。
- 原测试源项目两份 Cornell材质的 UINT_MAX 类型哨兵已按用户后续要求修复为 Standard/Opaque；原始 M3 验收仍保留当时测试副本的证据，后续修复记录见 progress.md。
- GPU lighting/reconstruction、任意拓扑分组与动态几何仍为后续任务。

任务于2026-11-26完成，状态与证据见 progress.md。
