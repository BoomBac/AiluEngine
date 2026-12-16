# Reflection and Code Generation

## Purpose

本文档描述 AiluEngine 当前 reflection/code-generation 的基本工作方式和修改规则。

主要入口：

- `AiluHeadTool`
- `AiluHeadTool/aht.ini`
- `Engine/Inc/Framework/Core/ReflectionMacros.h`
- `Engine/Inc/Objects`
- `*/generated/*.gen.h`
- `*/generated/*.gen.cpp`
- root `CMakeLists.txt`

## Input roots

当前 `AiluHeadTool/aht.ini` 配置扫描：

```text
Engine/Inc
Editor/Inc
```

CMake 也会扫描包含：

```text
#include "generated/<name>.gen.h"
```

的 header，以收集 reflection input/output。

## Reflection markers

Editor automation `render.feature_property` reads or writes existing reflected runtime feature properties by
feature name and property name, without saving assets. It uses the generic reflection property bridge and only
writes public non-const instance properties. Enum access in that bridge uses the reflected enum storage size
(1, 2 or 4 bytes), so byte-sized enums do not read or overwrite adjacent fields.

仓库当前使用的宏包括：

```text
ACLASS
ASTRUCT
AENUM
APROPERTY
GENERATED_BODY
```

这些宏驱动类型、属性、serialization/editor metadata 等生成逻辑。

新增 reflected type 时优先复制当前相同类型的成熟用法，不要凭空设计一套新的 metadata 语法。

## Generated files

典型输出：

```text
Engine/Inc/.../generated/X.gen.h
Engine/Inc/.../generated/X.gen.cpp
Editor/Inc/.../generated/X.gen.h
Editor/Inc/.../generated/X.gen.cpp
```

当前 generated files 位于源码树，并参与 build。

### Rule

除非任务本身是在修改 generator：

**不要手工修改 generated files。**

应修改：

```text
source header
→ run normal codegen/build path
→ inspect generated diff
```

## CMake integration

Root CMake 当前：

- 收集 reflection input headers；
- 计算 generated output；
- 定义 `ailu_reflection_codegen`；
- 使用 build-tree stamp，避免 clean 删除 source-tree generated files；
- Engine/Editor target 依赖 codegen。

Generated Lua binding sources include `Framework/Script/ScriptSystemLua.h` for their opt-in event template definitions.
`AiluHeadTool/main.cpp` tracks the output-contract version in the tool runtime directory's `generated-output-version.txt`.
Missing/mismatched versions force the existing full-regeneration path, independently of header hashes and the CMake-touched
`cache.txt` timestamp. Changing generator include contracts must update this version so unchanged input headers do not retain stale outputs.

A reflected type can move to another owning header while its previous compatibility header keeps its same-stem generated include.
When such a header has no remaining reflected declarations and its final include is exactly `generated/<stem>.gen.h`, AHT writes
valid empty outputs instead of leaving stale registration definitions. Ordinary unmarked headers remain skipped. SerializeObject
now belongs to `Objects/SerializeObject.h`; the legacy texture dimension/target-format enums belong to `Render/TextureTypes.h`.

Default ECS reflected components/enums belong to their owning `Scene/Components/*Components.h` headers, each with its own last generated include.
Component.h is an unmarked compatibility aggregate with no generated include; AHT skips it and does not automatically retire its old generated pair.
When moving such declarations, first compare the normally generated replacement metadata and bindings, then remove only the confirmed superseded pair.
Engine's recursive source collection discovers the new generated CPP files on its next normal CMake regeneration; checked-in build-tree project files
must not be treated as refreshed before that regeneration. Splitting a generated TU does not establish a cross-TU static initialization order contract.
Generated Lua registration includes are selected by actual script declarations: empty bindings emit no block, ordinary bindings
need sol2/registry, and event bindings opt into ScriptSystemLua. Required usertype/function instantiations remain.
The generator source also emits ScriptEntity.h when an actual Lua signature uses ScriptEntity: public forward declarations
are insufficient for sol2 type traits. This is an implementation-TU dependency, avoiding a public ScriptCollider2D/ScriptEntity include cycle.
The output contract is `script-binding-complete-types-v4-reflection-access-v5`; the matching tool and outputs must be rebuilt through the normal flow.

Current NamespaceTracker pushes qualified namespace segments separately but pops one frame per closing brace. In reflected headers,
use individually nested namespace blocks for forward declarations preceding later reflected declarations. Otherwise generated names
can acquire a spurious Ailu prefix. This is a current parser limitation, not a change to the C++ types' intended namespace.

For a newly added reflected header whose generated CPP does not yet exist, CMake supplies a build-directory forwarding CPP that
includes the expected normal generated source. Engine/Editor still depend on codegen before compilation. Missing outputs are not
added as unowned file dependencies; they trigger the existing `-force` generation path. Existing outputs remain stamp dependencies.
On a later configure, the real generated CPP replaces its forwarding source in the deduplicated target source list. Source-tree
generated files are not marked GENERATED or made custom-command OUTPUT/BYPRODUCTS, preserving their existing clean policy.
Build-directory sources receive a separate IDE source group rather than being passed to a source-tree-only TREE group.

因此 generated file 的存在与 CMake dependency 是构建链的一部分。

修改 codegen 时需要检查：

- clean build；
- incremental build；
- header change；
- no-op rebuild；
- generated files 不被 CMake clean 误删。

## Serialization impact

Reflection 不是单纯 Editor UI 功能。

修改 reflected field/type 时可能影响：

- JSON archive；
- asset document；
- scene；
- component；
- inspector；
- old assets；
- generated registration。

字段重命名/删除尤其需要考虑 migration，而不是只让新代码编译。

## Type registration and Object

`Object` 是核心 reflected runtime base type之一。

`ObjectRegister` 维护非拥有的 runtime instance 索引，不维护引用图。`ObjectId` 为不可变 u64；`_id`/旧 `_hash` 不参与反射或序列化。
`_name` 保持原有业务字段语义。详见 [object-identity.md](object-identity.md)。

Generated Type/Enum unique_ptr owners call `ObjectRegister::Get()` in their initializer before owner destructor registration.
This ensures their late destruction unregisters from a still-live registry, independent of engine Allocator shutdown.

不要将 reflection type identity、runtime Object ID、asset GUID、entity GUID 混为同一种 identity。

它们服务于不同生命周期。

## Generated-code review

修改 reflection header 后，generated diff 也应被视为 review 内容。

检查：

- 是否生成预期类型；
- property 名称；
- namespace；
- serializer；
- include；
- duplicate registration；
- unexpected full-regeneration。

## AiluHeadTool changes

修改 generator 本身时优先创建独立 ExecPlan。

至少验证：

```text
AiluHeadTool build
reflection generation
Engine build-debug
Editor build-debug
no-op second build
representative serialization
```

不要在普通 gameplay/rendering 任务中顺手重写 generator。

## Current limitations

Reflection/codegen 与 source tree、CMake、serialization 有较紧密耦合。

Built-in Type metadata is currently allocated once by `Type::InitBaseTypeInfo()` through the tracked Allocator and
held as raw pointers in the process registry. There is no corresponding built-in release stage before Allocator shutdown;
the current 22 entries account for 9,680 retained bytes in the Debug shutdown report. Generated types have separate
function-static `unique_ptr<Type>` owners, and `StaticClass<T>()` caches borrowed pointers. A blanket delete of the
registry is invalid; cleanup requires a coordinated registry/cache/generated-owner lifecycle contract.

Built-in Type metadata is currently allocated once by `Type::InitBaseTypeInfo()` through the tracked Allocator and
held as raw pointers in the process registry. There is no corresponding built-in release stage before Allocator shutdown;
the current 22 entries account for 9,680 retained bytes in the Debug shutdown report. Generated types have separate
function-static `unique_ptr<Type>` owners, and `StaticClass<T>()` caches borrowed pointers. A blanket delete of the
registry is invalid; cleanup requires a coordinated registry/cache/generated-owner lifecycle contract.

在进行未来 module/plugin boundary 设计时，需要明确：

- plugin reflected type 是否需要 build-time generation；
- registration 何时发生；
- DLL unload 前如何 unregister；
- generated code 是否跨 DLL；
- Type 指针生命周期。

这些属于 plugin architecture 任务，不是当前系统已经解决的事实。

## Reflected source access

AHT tracks authored access independently for each class/struct body: class defaults to private and struct defaults to public.
Explicit public/private/protected labels apply to their owning type; leaving an ordinary nested type restores the outer access.
Comments, literals, template parameter declarations, forward declarations and preprocessor lines do not supply access labels or type-body braces.
The output contract is `script-binding-complete-types-v4-reflection-access-v5`; updating the tool requires normal regeneration so cached headers
do not retain older file-level access flags. This corrects `_is_public` metadata without changing field names, type identities, serialization keys or Lua binding declarations.
This is an authored-source parser contract; nested reflected-type ownership remains subject to the existing parser limitations.
