### M1 — Component / Mesh / Buffer 依赖切断（任务 1、2）

**设计：** 保留资源完整定义在实际操作其成员的 CPP 或必要模板实现中。先处理 Component → Mesh，再处理 Mesh → Buffer，避免同时丢失传递依赖后难以定位问题。

#### M1.1 Component.h → Mesh.h

1. 检查 `StaticMeshComponent`、`CSkeletonMesh`（当前约 536、553 行）、相关 inline 函数和 `generated/Component.gen.*`。其 `Ref<Mesh>`、`Ref<SkeletonMesh>` 和原始缓存指针可以使用前向声明，`Vector<AABB>` 则需要实际几何值定义。
2. 在 `Ailu::Render` 中声明 `class Mesh; class SkeletonMesh; class RenderTexture;`，确保现有 using 声明仍正确；显式包含 `Framework/Math/Geometry.h` 及真正所需值类型头。
3. 删除 `#include "Render/Mesh.h"`；保持所有组件字段、默认值、反射标记、序列化及类型 ID 不变。若存在调用 Mesh 方法的非模板 inline 函数，原样外移 CPP 并核对导出；模板必须保留必要依赖，不通过类型擦除规避。
4. 搜索所有包含 Component 或 Scene 的实际消费者：`Mesh::`、`SkeletonMesh::`、`->` 成员访问、`make_shared`、`dynamic_cast`、`sizeof`、模板类型特征等。仅需要资源指针的保留前向声明，操作资源实现的文件直接 include Mesh.h。

#### M1.2 Mesh.h → Buffer.h

1. 检查 `Mesh.h` 中 `Ref<VertexBuffer>`、`OwnedHeapVector<Ref<IndexBuffer>, ...>`、相应 getter、构造/析构和 inline。保留 CPU Submesh / AABB / BVH / TriangleData / Color / allocator 的实际依赖。
2. 在 `Ailu::Render` 增加 `class VertexBuffer; class IndexBuffer;`。`EVertexSemantic` 真实定义在 RenderConstants.h，底层类型为 u8；仅签名使用时可 `enum class EVertexSemantic : u8;`，需要枚举值时包含真实定义头。不要复制枚举定义。
3. 移除 Mesh.h 对 Buffer.h 的 include。Mesh.cpp、GPU 上传、绘制、RHI backend、Editor mesh inspector 等实际消费者按符号补 include；不把 Buffer.h 再塞回 Mesh 的其他依赖头。
4. 检查 generated/Mesh.gen.* 对类型注册、模板与继承的真实需求；仅由工具正常更新。

**静态 Acceptance Criteria：** 两条直接边均不存在；静态图说明是否有其他间接路径（如有，列明真实原因，不强拆合法依赖）；所有完整类型调用位置已审计；Mesh 资源所有权、析构、AABB、顶点上传接口和组件类型身份不变；无新增 PImpl/容器拷贝。通过后自动进入 M2。

