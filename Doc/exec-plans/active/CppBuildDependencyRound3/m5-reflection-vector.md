### M5 — 反射最小清理 + Vector 格式化（任务 9、10）

#### M5.1 Type.h 非必要依赖治理

本阶段只做窄化，不全面拆分 Type、MemberInfo、PropertyInfo、Enum、Meta 的公开值合同。

1. 先审计 `Render/PostprocessSettings.h`、`Scene/Component.h` 及其他只需要 `Type*`、`PropertyInfo&`、反射标记的头。对照 `ReflectionMacros.h`、真实 generated 宏展开、ReflectTemplate、序列化 inline 和 AHT 生成代码，证明无完整类型需求后，用前向声明及真实最小头代替 Type.h。若 generated 声明直接依赖完整 Type/PropertyInfo 则保留合法 include 并记录原因，禁止仅凭 grep 没出现 Type 就删除。
2. 将 Meta 的非模板 `Set/GetString/GetInt/GetFloat/GetBool` 按原签名与默认参数声明、在现有 Type.cpp 中定义；保持 `_values` 类型及公开字段不变，保留原 variant 分支、默认值与赋值顺序。它仍按值持有 map，不能宣称所有 metadata 实例化都消失。
3. 治理 Type 的 `s_global_types`、`s_global_register`、`s_is_base_type_init` 与 `ClassTypeRegister` 构造。静态注册由多个 generated TU 发起，**不可直接把 inline 容器改成普通 CPP 全局对象而忽视初始化顺序**。优先使用 Type.cpp 内统一的 lazy/function-local state 访问点（由 Type 的私有静态函数或 CPP 实现访问），把 ClassTypeRegister 构造移至 Type.cpp，迁移 `RegisterType/Get/注册队列消费/InitBaseTypeInfo` 等实际访问点。首次触发时正确初始化；保持原插入/覆盖、遍历、递归、base type 初始化和处理顺序，不添加额外锁，不改变注册时机。
4. 同步审计 Enum 的 `s_global_enums`、`s_registers`、`kErrorEnumValue` 和 `EnumTypeRegister` 构造。只在可以保留 FIFO、返回引用、注册/销毁顺序与 DLL 唯一性时一并外移；否则保留现状并记录具体风险。若静态析构跨模块存在依赖、当前源码无法确认，优先保留安全基线，不引入 intentional leak 或新的生命周期框架。
5. 核对所有 generated `ClassTypeRegister` / `EnumTypeRegister` 调用符号、导出和原有 public/private/friend 权限。检查现有 `Type::RegisterFunc` 与 Enum::RegisterFunc 签名，禁止改变 generator 生成 API；非模板外移不要影响开放的反射模板扩展点。

#### M5.2 Vector ToString 格式化 helper 外移

源码 `Framework/Math/Vector.hpp` 中 Vector2D/3D/4D 的 ToString（约 232/491/662 行）使用 `if constexpr`：float/double 以 `std::format("{:.{}f},...", value, precision, ...)`，其他类型以原通用 `std::format` 输出。保留原 `ToString(int precision = 2)`、FromString、formatter<T>、stream/序列化调用及泛型接口。

推荐：为 2/3/4 维 float/double 提供非模板重载 helper，放入 Math 窄声明头或 Vector.hpp 的 `Math::Detail`，由实际 AiluMath 实现文件定义。头中仅将对应 `if constexpr` 分支转发，保留泛型 fallback 原表达式。示意（不是强制命名或导出宏）：

```cpp
if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>)
    return Detail::FormatVector4(x, y, z, w, precision);
else
    return std::format("{},{},{},{}", x, y, z, w);
```

- 使用精确 float/double 重载，不将 double 降精度、不把整数统一强转成一个类型、不将精度改成固定值。其他可格式化 T 的支持不得收窄；如为 i32/u32 增加 helper，同样保留符号、范围、文本与原忽略 precision 的行为，并只针对确有实例化证据的类型。
- 保持负零、NaN/Inf、舍入、逗号分隔、格式异常等 std::format 原行为；不换 snprintf/stringstream，不修改 locale 或数学运算。由于 fallback 和 formatter 仍需要 `<format>`，不得强行删该标准头。
- 先确认 AiluMath 是静态还是共享目标、Engine/Editor/AHT/独立工具如何链接，找到已有 Math 实现与导出约定，新增 helper 的声明/定义与链接目标一致。不可盲目使用 AILU_API（它取决于 AILU_BUILD_DLL）。如果公共 Vector 被不链接 AiluMath 的消费者使用且无法静态解决，不把它改成未定义外部符号；保留该项并明确 blocker。

**静态 Acceptance Criteria：** 已处理的 Type 非必要消费者有实际完整类型审计证据；Meta 方法签名及行为一致；注册状态外移后所有写入、读取、初始化、消费和跨 DLL 路径闭合，不能确认的部分不实施；Vector 2/3/4 维精度和通用 T 接口保持，helper 符号与构建归属经静态检查。通过后进行统一最终静态检查。

