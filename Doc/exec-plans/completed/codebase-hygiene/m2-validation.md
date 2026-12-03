# M2 — Consolidated validation

## Implementation
M1 通过后执行 `cmake --build --preset build-debug`，修复新引入错误后只对失败重试。
针对性验证字符串/JSON/哈希、资产 round-trip、RHI public headers/PSO、脚本与自动化契约。
UI/Render 结果验证按仓库 skill 与双主题规范；明确证据层级。

## Acceptance Criteria
Debug 编译链接通过，相关自动化测试通过，必要 UI/Render 验证有证据；无法执行的验收必须明确记录，不能宣称已通过。
完成后复核 diff，将计划移入 completed；不自动推送。

## Validation
- build-01：Engine 失败；已修复 PackageManifest误插语句、D3DShaderCompiler局部ComPtr别名、基线LinearBox无参测量中的未定义变量。
- build-02：Engine通过，Editor共享UI helper调用契约错误，集中修复中。
- 生成项目隔离检查通过（Editor/EditorTestHarness ×4 configs）；见 F:/AiluEngine/TestArtifacts/CodebaseHygiene/20261202-01/editor-harness-project-isolation.json。
- 暂存区旧索引及零字节锁已核实并恢复为HEAD；旧测试冲突副本和锁保存在F盘证据目录，不覆盖源码。

- build-03：Editor、EditorTestHarness、Player、Test、Hygiene/AssetHeap/Depth targets链接通过；新Shader哈希重复断言引用未导出内部函数，移除重复项（Hygiene覆盖标准向量）。
- build-04/05：其余测试集中编译；旧RhiLegacyFormat测试的std/HeapVector比较迁为范围比较；RhiValidation头对Render全局using的隐式依赖改显式限定。
- build-06：所需目标全部编译链接完成。CPU首轮15组中13组通过；新Hygiene测试接线已修复，随后发现DecodeRgba8实际WIC/COM生命周期问题；Depth新测试缺少合法vertex identity，修复输入而不改生产期望。
- CPU已通过：AssetHeapContainers、ShaderPsoIdentity CPU、RhiBuffer/Texture/Sampler/LegacyFormat、Artifact cache、Animation(16)、Automation security(31)、ScriptRegression(13)、AutomationSession、AutomationConsoleBridge、TextWrapping。
- RHI public header compile：17/17通过；依赖边界0 errors。
- 静态包：本轮AiluBuild/Engine Cook 10资产、281文件；PackageVerificationSmoke 82/82；独立FNV核验19文件和10条Cook报告一致。冻结旧runtime suite仅作为静态输入，没有验证新Player运行。

- build-07及复跑：独立WIC局部ownership修复通过；Hygiene覆盖raw sRGB RGBA精确像素、success/missing/success、160KiB JSON和Font元数据。D3DDepthStencil五项生产转换通过。
- GPU BIND-INTEGRATION：PASS，133 checks / 7 GPU cases，D3D12 errors=0；bind-normal/binding-analysis.json。
- UI run01/02：隔离Engine资源缺Inc导致黑图，判无效证据；补齐后run03有效渲染，发现资产信息value容器高度0（本次回归）和Mesh拖拽不重绘（基线遗漏），均已修复待build08复验。
- UI/Widget序列化额外round-trip通过，覆盖正常codegen补齐基线已声明的_auto_wrap/_wrap_width字段。

- 默认build-debug最终通过（build-09），Common修复后Editor/EditorHarness增量通过（build-common）。
- AssetMigration record与FontRasterCache新增回归通过；Inspector实际布局/198字段undo-redo通过。
- GPU STATE-CORRECTNESS：25 cases/38 transitions PASS；Shader snapshots/DXR/state creation/dynamic pixels PASS。
- run04表单/交互复验通过，Common恢复后正常打开关闭、exit0。最终Editor资源73与隔离Assets41 hash未变；所有测试Editor已关闭。
- 本阶段在validation.md限定范围内完成；明确未测项与未解决显示问题继续保留，不作通过声明。
