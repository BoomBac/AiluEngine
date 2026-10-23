# AiluMath

AiluEngine 与普通 C++ 控制台程序共用的 C++20 静态数学库，不需要 Engine DLL 或 Editor 初始化。

包含向量、矩阵、四元数、颜色、矩形、投影、坐标变换及现有纯几何类型/运算。
`Transform` 的序列化、`Transform2D` 的反射、`Guid`、随机数与 BVH 暂留 Engine。
现有 API、坐标系、矩阵乘法顺序及角度单位保持不变；本次不修复原有数学算法。

## 独立构建和安装

在仓库根目录运行（Windows / Visual Studio 2026 / x64）：

```powershell
Push-Location AiluMath
cmake --preset debug
cmake --build --preset build-debug
Pop-Location
ctest --test-dir .artifacts/ailu-math/build -C Debug --output-on-failure
cmake --install .artifacts/ailu-math/build --config Debug --prefix .artifacts/ailu-math/sdk
```

安装目录包含 `include/`、`lib/AiluMath.lib` 和 `lib/cmake/AiluMath/`，可以整体复制到其他项目使用。
当前命令生成 Debug SDK，使用者应匹配 x64、Debug、MSVC 工具链及 `/MDd` 运行库。
不要把 Debug 和 Release 库覆盖安装到同一个目录；其他配置请使用独立 SDK 前缀。

## CMake 工程引用

```cmake
find_package(AiluMath CONFIG REQUIRED)
target_link_libraries(ConsoleApplication1 PRIVATE Ailu::Math)
```

配置使用者工程时通过 `-DCMAKE_PREFIX_PATH=<SDK绝对路径>` 指向安装目录。
也可在同一个源码构建中使用 `add_subdirectory(<AiluEngine>/AiluMath <binary_dir>)` 后链接 `Ailu::Math`。

`examples/Console` 是只引用已安装 SDK 的独立工程。安装后可在该目录运行：

```powershell
cmake --preset debug
cmake --build --preset build-debug
../../../.artifacts/ailu-math/consumer/Debug/AiluMathConsole.exe
```

## Visual Studio 的 .vcxproj 工程引用

对于 `F:\ProjectCpp\ssasa\ConsoleApplication1` 这样的普通控制台工程，在 **x64 / Debug** 属性中配置：

- C/C++ → 常规 → 附加包含目录：`<SDK>\include`
- C/C++ → 语言 → C++ 语言标准：`ISO C++20 (/std:c++20)`
- C/C++ → 命令行 → 附加选项：`/utf-8`
- C/C++ → 代码生成 → 运行库：`多线程调试 DLL (/MDd)`；异常处理：`/EHsc`
- 链接器 → 常规 → 附加库目录：`<SDK>\lib`
- 链接器 → 输入 → 附加依赖项：`AiluMath.lib`

随后即可使用同一套数学 API：

```cpp
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Geometry.h"

int main()
{
    using namespace Ailu::Math;
    const auto translation = MatrixTranslation(2.0f, 3.0f, 4.0f);
    const auto point = TransformCoord(translation, Vector3f(1.0f, 2.0f, 3.0f));
    return point.x == 3.0f ? 0 : 1;
}
```

## 源码与兼容性

实现仍保存在 `Engine/Inc/Framework/Math` 和 `Engine/Src/Framework/Math`，避免迁移 include 路径或复制算法。
`AiluMath/CMakeLists.txt` 明确列出库源文件和可发布头文件；独立配置不会进入 Engine 的 CMake、第三方库或反射流程。
安装包只携带数学头文件及少量标准库类型别名、平台宏头文件，不需要 Engine 源码树。

Engine 通过 `PUBLIC Ailu::Math` 传递链接依赖，并排除这五个 `.cpp` 的重复编译。
投影采用反向 Z（近裁剪面深度为 1，远裁剪面为 0）。AiluMath 通过 `PUBLIC _REVERSED_Z` 统一库与 CMake 使用者的编译约定；
手动配置 Visual Studio 工程时，也应在预处理器定义中添加 `_REVERSED_Z`，与库及 Engine 公共头保持一致。
数学声明不再从 Engine DLL 导入/导出；手动链接 Engine import library 的外部项目需要额外链接 AiluMath。
旧二进制插件应重新编译。数学内部前置条件使用标准 `assert`，由 `NDEBUG` 控制。
当前验证平台为 Windows x64 / MSVC；现有安全 CRT、intrinsics 等平台相关代码未做跨平台改造。
