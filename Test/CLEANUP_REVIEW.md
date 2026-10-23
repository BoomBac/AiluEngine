# Test 目录清理审查

日期：2026-10-22。仅审查，没有删除或修改现有测试。

## 建议第一批清理

| 路径（相对 Test） | 建议 | 依据及清理条件 |
| --- | --- | --- |
| `__pycache__/`、`BlenderLinkValidation/__pycache__/` | 可删除 | Python 派生缓存，可重新生成。 |
| `run_regression.bat` | 删除，保留 `run_regression_test.bat` | 两者均启动同一固定路径下的 ScriptRegression.exe --verbose；后者保存并返回测试退出码，前者末尾 echo 会影响退出状态。 |
| `InstallBlenderBakeOptimization.py` | 删除候选 | 只覆盖已安装插件的五个模块，属于阶段性部署辅助；正式安装入口为 Tools/Blender/BuildBlenderLiveLinkAddon.ps1 生成 zip。 |
| `InstallBlenderGlassTransport.py` | 删除候选 | 只覆盖两个玻璃相关模块；与上一项一样不是测试，也不是完整插件安装流程。 |
| `PerlinNoise.hpp` | 删除候选 | 独立第三方 Perlin noise 头文件；可读范围内未发现文件名或 BasicPerlinNoise/siv:: 引用，CMake 未列入源列表。引用扫描不完整，删除前应补查无法读取的源文件。 |
| `glass_furnace_diag.mjs`、`glass_lobe_weight_probe.mjs` | 归档或删除候选 | 内嵌 JS 版玻璃 BSDF 公式与固定实验参数，计算结果不直接验证当前 HLSL；可读范围内未发现外部入口。保留研究价值时移到历史诊断资料。 |
| `M3ResourceMgrAudit.ps1` | 归档或修复，暂不直接删除 | audit_roots 固定引用 C:/Users/liusongchen_e/...，不存在时直接跳过，可能遗漏预期审计；仍具有通用审计用途，需要先确认是否继续维护。 |

## 不建议按文件名或零引用批量删除

- `Test.cpp`、`Test.h`、`Src/`：CMake 明确编译主测试及 automation、animation、AI 测试；`Src/TestPluginSystem.cpp` 由 PluginSmoke 使用。
- `Plugins/`：DynamicLibrary、PluginManager、Manifest、Registration 等 smoke 的动态库与失败场景 fixtures。
- CMake 中明确注册的独立 `*Smoke.cpp`、`*Acceptance.cpp`：仍有可执行目标。`AILU_TEST_TARGETS` 的 `EXCLUDE_FROM_ALL` 只是默认不构建；`ailu_test_targets` 可显式构建集合。
- `BlenderLinkValidation/`：当前验证工具目录。部分内容本次无法读取，不宜批量删除。
- `TaaEditorAcceptanceClient.mjs`：多种 TAA、Streamline、Blender、玻璃、光照、OIDN 验收脚本共用的客户端，文件名不能代表实际覆盖范围。
- `AnalyzeTaaSceneAcceptance.py`：大量 Python 脚本通过模块名导入 Decode/Rms；按完整文件名搜索会错误地判为无引用。
- `AnalyzeToneMappingSmoke.py`：AnalyzeOidnGuides.py、AnalyzeToneMappingEditor.py 导入 Decode/Reference。
- `AnalyzeTaaRtgiAcceptance.py`：AnalyzeRtgiBindless.py、AnalyzeRtgiReferenceSky.py 导入通用函数。
- `PathLightLookupSmoke.h`、`Taa*Acceptance.h`、`TaaRtgiReconstruction.hlsl`：GPU 验收源文件或启动脚本引用的测试内容。
- `InstallOidnGpuRuntime.ps1`：固定依赖安装辅助，不能与临时 Blender 模块覆盖脚本一并处理。
- `DiagnoseBmwLamp.py`、BMW lamp capture/export/分析链：active/raster-lamp-partial-transmission.md 仍明确引用，且用户实际场景验收仍待完成。
- `ObjectBoxBumpSmoke.hlsl`、`Sampler*.hlsl`：不要求出现在 CMake 源列表，可能运行时加载；部分对应源文件无法读取，暂不判定可删除。

## 第二批：更适合整理，而非直接删除

`AnalyzeBlenderBakeConstants.py`、`AnalyzeBlenderBakePipeline.py`、`CompareBlenderBakeTextures.py` 是旧优化实验分析工具；输入包含 baseline/validated 等阶段目录和 BMW/classroom 数据约定。可移出 Test 根目录，与实验说明一起归档，但不能仅以无调用方断言失效。

`InspectBmwGlass.py`、`AnalyzeWheelRoughness.py`、`AnalyzePathTracerCar.py` 等场景专用脚本也适合归入 Diagnostics；其中分析脚本仍可能被人工命令调用。`InspectTaaRenderDoc.py`、`InspectTaaM8Barriers.py` 接受环境变量指定 capture/report，仍有复用价值。

## 检查范围与限制

已读取架构索引、Test/CMakeLists.txt、主测试入口、上述候选内容、正式 Blender 安装说明及 lamp active plan；扫描可读代码、脚本、文档中的完整文件名引用，并补查 Python 模块导入。目录递归统计为 234 个文件、约 1.94 MiB（含缓存）。

部分 Test、.agents 及其他文件读取被系统拒绝；零搜索结果只代表可读范围未发现引用。Git status 因 loose object 权限错误及 bad tree object HEAD 失败，无法确认 tracked/untracked/dirty 状态，尚未完成 Git 历史或替代覆盖审查。

这是静态清理建议，未运行构建、测试或 Editor。实际删除时应先恢复完整读取与 Git 状态检查，再逐项确认引用；删除编译源需同步修改 CMake，并以 build-debug 验证。单次默认构建不会覆盖 EXCLUDE_FROM_ALL 的所有测试目标。
