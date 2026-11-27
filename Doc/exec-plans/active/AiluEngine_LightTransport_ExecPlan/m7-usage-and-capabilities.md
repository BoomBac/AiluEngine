# Light Transport — 使用入口与能力矩阵

## Purpose / Scope

本文描述D42放行M6 C、D43排除CPU高级玻璃后的实际交付。CPU面向静态场景，保留串行基础算法并提供显式 Jobs 并行入口；GPU仍保留现有高级路径。
支持某项API、通过数值探针、通过生产HDR对照和人工视觉验收是不同事实。当前限制见[known-limitations.md](known-limitations.md)。

## 能力与验证范围

| 能力 | CPU实际入口/边界 | Compute / DXR实现与证据 |
| --- | --- | --- |
| RNG、采样、MIS、不透明BSDF与基础路径循环 | 共用`light_transport/*.hlsli`；独立测试链接`Ailu::Math` | 同源算法；Compute数值通过，历史三端固定样本见M5/A结果；当前DXR硬件不支持 |
| closest/any、表面恢复 | 自有world-space静态三角形/BVH、原始ID和revision | 后端保留各自software BVH / DXR AS；不共享资源或遍历实现 |
| 纹理不透明材质 | 显式`kTexturedOpaque`，自有CPU mip，受LT-L001/002约束 | 保留原生sampler；CPU与native完整过滤精度不宣称对等 |
| 基础玻璃、coverage、单current-medium | 显式配对`kStandardSurface`；基础Fresnel/折射/TIR/吸收参考，几何阴影 | 共用基础BSDF/loop；24 BSDF和256路径Compute对照通过，不等于高级玻璃验收 |
| MNEE / manifold焦散 | **不支持，D43明确不要求提供**；CPU settings无MNEE开关 | 保留`path_tracer_manifold.hlsli`和GPU hooks；LT-001仍Open |
| 嵌套介质、彩色透明阴影 | 不支持，不在本次范围 | 本库不新增该能力，不扩大现有GPU行为 |
| 光源 | 默认delta点/聚光/方向光、矩形；显式GPU-light profile增加有限光、三角发光、alias PMF与sun MIS | 共享资源无关公式；GPU仍从自身buffer加载 |
| 环境 | 显式常量、CPU-backed CubeMap或显式读取已生成cube的自有快照/CDF；native cube精度限制保留 | GPU保留原生cube、生成天空与CDF；LT-L005支持补充见下文，LT-L003独立保留 |
| Surfel参考填充 | 既有Manual/Gradient/CPU Reference；默认M4严格profile，固定点集与导出 | 通过既有上传和Debug圆盘显示；未实现Deferred重建 |
| 动态/蒙皮场景 | Engine CPU提取明确拒绝；需owner-thread重建静态快照 | 既有GPU路径不受CPU限制反向削弱 |
| 镜像StandardSurface实例 | Engine提取明确拒绝，LT-L006；旧reference镜像契约保留 | GPU当前局部法线/世界绕序约定未修复 |

### 必须显式选择的profile

| Scene profile | Integrator profile | 用途 |
| --- | --- | --- |
| `kUntexturedOpaque`（默认） | `kOpaqueGgxSingleSurfaceScatter`；或显式`kLambertReference`解析参考 | 兼容M2/M4；Engine提取拒绝纹理、透射、非零各向异性及发光材质 |
| `kTexturedOpaque` | 同上，Lambert是主动选择的参考模型 | 静态纹理材质；发光登记需GPU-light profile，不代表Inspector已开放 |
| `kStandardSurface` | 必须配对`kStandardSurface` | 已交付基础玻璃/coverage；不是MNEE或高级玻璃支持声明 |

独立光源选项为`CpuTransportSceneOptions::_light_profile`：默认`kReferenceUniform`，扩展为`kGpuUniform`/`kGpuPower`。
默认profile要求点/聚光Source Radius及方向光Angular Radius为零；GPU-light profile按既有有限光模型验证输入，不静默转换。
所有profile都不使用GPU descriptor作为CPU地址。纹理、环境、几何等快照在owner thread准备；查询期间不得修改或替换。

## CPU headless单点trace

异步 Surfel 与实时进度的当前契约见[补充说明](followup-async-cpu-tracing/README.md)：`FillReference`/RPC fill 返回 accepted，
提交后按 request ID 查询 pending/completed_samples/requested_samples，完成后导出。Inspector 和 RPC 均创建全局进度通知，离开 Inspector 不会停止更新。
owner thread 的 Scene 提取/BVH 准备仍同步；之后采样由 Jobs 处理。Reset/Clear/场景失效取消旧请求，保持事务发布。
显式同步并行 API 为 `CpuTransportJobs.h` 的 `IntegratePathRadianceParallel` 与 `IntegrateSurfaceIrradianceParallel`，传入现有 JobSystem；
纯串行入口和独立 Math-only 测试仍可使用，不会隐式初始化全局线程池。

纯CPU回归不初始化图形设备。以下现有命令会执行固定点/固定路径fixture并导出真实数值，不是任意场景文件的通用CLI：

```powershell
cmake --build --preset build-debug
$bin = 'F:/AiluEngine/artifacts/out/test/bin/x64/debug'
$out = 'F:/AiluEngine/TestArtifacts/<fresh-run>'
& "$bin/LightTransportPathSmoke.exe" "$out/path"
& "$bin/LightTransportIrradianceSmoke.exe" "$out/irradiance"
& "$bin/LightTransportDielectricSmoke.exe" "$out/basic-dielectric"
```

`PathSmoke`覆盖camera/path radiance、direct/full receiver irradiance和固定序列；`IrradianceSmoke`覆盖M3单次间接及独立统计oracle。
`DielectricSmoke`是已保留的基础参考测试，不实现或调用MNEE。实际命令与结果汇总见[m7-results.md](m7-results.md)。

Engine调用端在owner thread使用`BuildCpuTraceSceneSnapshot(scene, max_triangles, profile)`创建自有快照；检查`_success/_error`。
纯CPU调用端可用`CpuTraceScene::Build`提供自有三角形/材质/light/texture输入，输入在成功Build后不再被借用。
以下片段只消费已完成的不可变快照，复用现有API，不创建GPU、全局service或新的profile自动降级：

```cpp
#include "Render/LightTransport/PathIntegrator.h"

namespace Ailu::Render::LightTransport
{
    CpuPathIntegratorResult TracePoint(const CpuTraceScene &snapshot, const CpuTraceRay &ray, uint stable_id,
                                       ECpuIrradianceProfile profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter)
    {
        CpuTransportSceneAccess access;
        String error;
        if (!BuildCpuTransportSceneAccess(snapshot, float3(1.0f, 1.0f, 1.0f), true, access, error))
        {
            CpuPathIntegratorResult result;
            result._error = error;
            return result;
        }
        CpuPathIntegratorSettings settings;
        settings._profile = profile;
        settings._seed = 7u;
        settings._sample_count = 1024u;
        settings._max_scatter_depth = 3u;
        return IntegratePathRadiance(access, ray, stable_id, settings);
    }
}
```

检查返回`_success/_error`；radiance是线性HDR。ray方向须归一化、mask/区间须有效。`access`只同步借用`snapshot`，后者必须活过整个调用。
重复结果必须固定snapshot revision、输入、stable ID、seed、sample_begin/count与profile；平均在CPU以double累计，输出为float。
切换receiver积分用`IntegrateSurfaceIrradiance`，显式选SingleBounceIndirect/DirectIrradiance/FullIrradiance，输出是E而不是albedo乘积。
低层M3的`IntegrateSingleBounceIndirect`仍明确拒绝StandardSurface；高级入口的Single模式使用统一loop。

## Surfel与GPU操作入口

### 生成环境的显式CPU提取

LT-L005补充新增`BuildCpuEnvironmentSnapshot(RenderTexture&, ...)`和`BuildCpuEnvironmentSnapshot(const EnvironmentRuntimeData&, ...)`。
先在main/owner thread提交环境生成graph，再调用runtime重载，读取实际latlong转换/procedural/fallback的sky cube；
`Runtime()`中的rotation/intensity只在CPU求值时应用一次，复制的texel保持原始canonical radiance。

```cpp
CpuEnvironmentSnapshot environment_snapshot;
String error;
// environment_runtime来自已提交生成graph的EnvironmentSystem::Runtime()或现有RenderPassContext::_scene_data._environment。
if (!BuildCpuEnvironmentSnapshot(environment_runtime, environment_snapshot, error, 64u))
    return; // 将error交给调用方；旧snapshot不被替换。
CpuTransportSceneOptions options;
options._environment_snapshot = &environment_snapshot;
CpuTransportSceneAccess access;
if (!BuildCpuTransportSceneAccess(snapshot, float3(0.0f, 0.0f, 0.0f), true, access, error, options))
    return;
```

该片段复用前文的LightTransport namespace/API。`BuildCpuTransportSceneAccess`复制环境数据，之后不借用`environment_snapshot`或GPU资源。
源snapshot/scene仍须遵守原同步借用生命周期；灯光profile通过options另行显式选择。
提取本身需要活跃图形设备并会同步等待；完成后的CPU积分无需GPU。不要在worker/render recording内部调用，
不要每帧自动调用，也不能把尚未提交生成的纹理当成ready。它不是无GPU的procedural天空生成器，`ReadBackAsync`不属于此支持入口。
原CPU-backed资产CubeMap入口不读GPU；无效/缺少原生资源/非cube源明确失败，失败保留此前完整快照。
生成是否已提交由调用方保证，不能仅凭readback返回推断producer执行过。LT-L003的cube边角native精度边界不因此关闭。
本轮支持补充已通过CPU和真实GPU验证，详见[LT-L005结果](l005-results.md)，原M7报告仍为先前检查点。

Surfel固定点集的三种填充、导出/失效及实际Inspector限制见[M4操作指南](m4-editor-guide.md)。该指南保留当时的历史停止/验收说明；
当前计划状态以`progress.md`为准。M6 C++扩展没有自动扩大Inspector的profile菜单，Deferred重建仍是单独的用户hook。

可复现GPU编译、package与数值路径：

```powershell
& Test/LightTransportShaderBaseline.ps1 -OutputDirectory "$out/shaders" -IncludeConsumers
& "$bin/LightTransportCompileProbe.exe" "$out/package"
& "$bin/LightTransportMathGpuSmoke.exe" "$out/package"
& "$bin/LightTransportPathGpuSmoke.exe" "$out/package"
& Test/RunLightTransportDielectric.ps1 -Executable "$bin/LightTransportDielectricGpuSmoke.exe" -OutputDirectory "$out/bsdf"
```

只在支持硬件上添加`LightTransportPathGpuSmoke ... --dxr`；能力不足的退出码2是NotSupported，不是Pass。
Compute probe以测试triangle buffer或procedural planes工作，不是生产场景AS或图像验证。新输出必须用未存在的F盘子目录。

生产图像入口为`LightTransportProductionGpuAcceptance`和`RunLightTransportProductionRegression.ps1`；该target不属于默认构建：
使用`cmake --build --preset build-debug --target LightTransportProductionGpuAcceptance`。`-Dxr`选择DXR，variants为0..7，
bit0=MNEE、bit1=power light sampling、bit2=OIDN guides；`-Glass`/`-ShadingNormal`选择明确fixture。
先冻结/记录before与current源码、资源、相机、sample indices和输入hash，才能运行原HDR/guide比较；不可把当前checkout同时作为before/after。
原Car/Glass/ShadingNormal Editor脚本还依赖实际Editor/Blender会话；需要按render-frame-validation skill准备，不是通用headless命令。
本阶段没有重新运行这些图像/原生视觉检查，历史证据与LT-L007保持原值。

## 新增算法与后端adapter

1. 资源无关公式只放入`light_transport/`；共用`ShaderInteropTypes.h`映射，HLSL仍用原生类型，不新增向量模拟器或全局type宏。
2. shared loop通过编译期访问契约调用trace/material/light/medium操作；资源加载、GPU句柄、traversal和生命周期保留在adapter。
3. 保持GPU ABI、entry points、条件RNG、深度/terminal/null语义；不支持输入在构建/请求边界失败，不用假值替代。
4. 加独立解析或统计oracle，并分别记录源码、编译、数值、production HDR与视觉证据。CPU高级玻璃仅在未来新的明确请求下重新评估。

## Outcomes / Resume

按修订范围交付有限profile的CPU参考库及保留高级路径的GPU集成。M7最终状态、审计和验收缺口见`progress.md`与`m7-results.md`。
LT-L005已由后续实际实现/验证关闭；LT-001、LT-L001–004/LT-L006–007继续保留，LT-L008是明确的CPU范围排除。
不声称完整三端高级材质对等。
