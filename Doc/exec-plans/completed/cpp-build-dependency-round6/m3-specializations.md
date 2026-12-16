### M3 — Serialization 完全特化外移

**问题：** SerializeSpecializations.h 中 Matrix4x4f、Color、Quaternion、Transform 为完全特化而非开放类型模板，其普通静态方法体随消费者重复解析；现有 String/WString/Guid 已采用 CPP 实现。

**实现步骤**

1. 复制四个类型的 Serialize/Deserialize 原实现至现有 SerializeSpecializations.cpp，类特化声明仍留头，保持 `template<> struct AILU_API SerializerWrapper<T>`、方法声明和默认参数。

   ```cpp
   template<>
   struct AILU_API SerializerWrapper<Transform>
   {
       static void Serialize(void *data, FArchive &ar, const String *name = nullptr);
       static void Deserialize(void *data, FArchive &ar, const String *name = nullptr);
   };
   ```

   CPP 定义形如 `void SerializerWrapper<Transform>::Serialize(void *data, FArchive &ar, const String *name)`；不要重复默认参数或完整特化类定义。遵循现有 String 等导出模式，审查 MSVC 的编译/DLL 约束，不盲目添加重复 template 实例化/导出。
2. 保留 DATA_CHECK_S/DS、诊断触发及错误信息。实现搬迁引起 source_location 所在位置变化属于可接受的诊断位置变化，不改变诊断的触发条件。
3. Matrix4x4f 保留 16 项、行列顺序、短数组填零、超长数据及诊断；Color 保留仅 JSON 时的 sRGB 转换；Quaternion 保留 _quat 序列化；Transform 保留 _position/_rotation/_scale 名称和结构对象层级。
4. 通用 Vector/Map/Set/数组等仍需头模板可见实现。其中部分逻辑 dynamic_cast<JsonArchive*> 并调用 JSON 数组接口，不能因为四个特化搬迁就删除 JsonArchive.h include，也不改 legacy map-object / array-entry 兼容。可仅移除经过真实用途审计的多余头。
5. 检查生成代码对四种特化的访问、模板声明出现顺序，以及 DLL API 引用。

**静态 Acceptance Criteria**

- [x] 四个完全特化各自两项静态函数只在 CPP 中有方法体，头特化声明可见。
- [x] 迁移前后方法体逐段比对，除合理限定名、include、代码定位外无语义差异。
- [x] 开放模板/序列化兼容/诊断保持，未删除仍需要的 JsonArchive 完整定义。
- [x] 无 ODR、重复默认参数、重复导出、遗漏构建源的明显静态问题；git diff --check 通过。


## 实施与静态验收 — 2026-12-15

状态：Static passed；DLL链接/序列化运行 Pending。只修改 SerializeSpecializations.h/.cpp，四个类型共8个方法外移，写入前逐个去缩进比对函数体完全一致。头保留 exported完整特化、签名与默认参数；CPP定义不重复默认参数，不新增显式实例化/重复导出；String/WString/Guid模式保持。

8个定义各唯一；开放模板、DATA_CHECK_S/DS及JsonArchive完整依赖保留。Matrix16项顺序/短数组清零/超长诊断、JSON Color sRGB、Quaternion _quat、Transform字段及层级不变。generated消费者仍先包含特化头再使用SerializePrimitive；未改生成文件。现有Engine Src glob已收录CPP，无需改构建。scoped diff --check通过，保留CRLF及先前脏改。

## 追加授权后的构建验收 — 2026-12-15

用户追加授权编译，执行 cmake --build --preset build-debug，exit 0。正常codegen及Engine/Editor编译链接通过，本项涉及的主目标源码/生成源已收录。
未执行EXCLUDE_FROM_ALL独立目标或运行测试；行为与性能验收仍Pending。日志与警告摘要见progress.md的“后续构建验收”。此节更新前述静态阶段的编译/生成Pending状态。
