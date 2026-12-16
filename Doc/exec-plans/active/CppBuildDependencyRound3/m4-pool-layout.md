### M4 — TexturePool 与 VertexInputLayout（任务 7、8）

#### M4.1 RenderTexturePool 独立 + BackBuffer 状态外移

- 将 Texture.h 约 821–883 行 `RenderTexturePool` 原样迁到 `Render/RenderTexturePool.h`。保留 RTInfo、RTPool、公开 iterator、`Size()`、`PersistentRTBegin/End` 等现有接口。新头可依赖 Texture.h 或实际窄值合同；Texture.h 不反向 include Pool。
- `g_pRenderTexturePool` 的 extern 声明可保留在新池头；若有仅持指针用户可使用前向声明和同一 extern 声明。全局定义位置必须唯一，不改初始化/清理次序。搜索所有 `g_pRenderTexturePool`、`RenderTexturePool::`、`RTPool`、迭代器、构造/析构调用点。
- 当前完整池实现在 Texture.cpp 约 1728 行起。可先原地保留（加新头），若实际构建配置能收录新增 CPP，则整体迁移至 RenderTexturePool.cpp；不要重复定义或把 Texture.cpp 作为 include。独立头是本任务必要交付，独立 CPP 是实现组织选择。
- 在 Texture.cpp 外移 `WindowBackBuffer`、`WindowBackBuffersSnapshot`、`RegisterWindowBackBuffer`、`UnregisterWindowBackBuffer` 及 `s_window_backbuffers/_mtx`。原样保留 reinterpret_cast key、snapshot 行为、expected 匹配条件及锁；默认参数留在声明处。可用 CPP 内部静态状态或静态成员唯一实现，但需核对跨 DLL 调用和 shutdown 使用顺序。禁止改 RT 对象布局或新增每资源分配。
- 原样保留 Add/GetByIDHash/Release/MarkRTSubmissionStarted/ReleaseSubmittedRT/CancelUnsubmittedRT/Seal/Retire/Fail/TryCleanUp、非拥有 persistent 索引与 lease 区别、完成 fence 判断、owner thread 与 pending submit 计数。不得在本轮改变任何同步行为。

#### M4.2 VertexBufferLayout 从 PipelineState.h 独立

- 新建 `Render/VertexInputLayout.h`，迁移 `VertexBufferLayoutDesc`、`VertexBufferLayout`、`using VertexInputLayout = VertexBufferLayout`。`EShaderDateType`（保留原拼写）及 `ShaderDateTypeSize` 同时迁入合适的窄合同，保持原 enum 值和类型大小；`EVertexSemantic` 使用 RenderConstants 的真实定义。PipelineState.h include 新头以兼容原 PSO 消费者。
- Buffer.h 用新头替换 PipelineState.h；保留 VertexBuffer 按值布局成员。对 Buffer 其他符号实际需求逐项检查、补最小值头，真实 PSO 用户显式 include PipelineState.h。
- 当前 `inline static PipelineStateHash<VertexBufferLayout> _s_hash_obj` 和 default ctor 带来完整 Hash 模板依赖。将 default ctor 移入现有 PipelineState.cpp，与已有 initializer_list、Vector 构造一起调用同一个 `PipelineStateHash<VertexBufferLayout>::GenHash`。搜索 `_s_hash_obj`、`PipelineStateHash<VertexBufferLayout>::Get/GenHash` 所有消费者；已知没有外部直接 `_s_hash_obj` 使用的情况下可移除该冗余实例成员（GenHash/Get 本身是 static）；若实际工作区存在兼容需求，保留必要窄声明并记录限制。
- 保留同一个 hash 特化状态及 TLS cache；不能创建第二套 layout 注册表，不能引入新 hash 算法。保留默认构造注册动作、拷贝不重新注册、比较逻辑、绝对/相对 Offset、10 stream 与 255 字节边界、异常消息、返回类型和字段布局。必要时把 CalculateSizeAndStride 非模板实现外移；保留 getter/iterator 热路径 inline。
- 新的非 inline 构造函数与现有跨 DLL 调用点核对导出。若 Hash 模板在多个 DLL 已存在各自状态，仅记录现有风险，不未经授权改变整个 PSO 注册体系。

**静态 Acceptance Criteria：** Texture.h 无 Pool 完整定义和 BackBuffer map/锁定义；Pool 消费者显式 include，extern 唯一定义；所有 lease/Fence/owner 分支与原源码核对一致。Buffer 不再经直接 include 进入 PipelineState；VertexInputLayout 不依赖完整 Hash/PSO；布局构造、哈希状态及返回语义不变；CPP 与目标源清单一致。通过后进入 M5。

