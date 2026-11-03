# M15 Validation Report

2026-11-03 **性能补测完成：16轮有效，独立审查109/109 PASS；M0冻结比较113 PASS / 25 FAIL，FINAL-07实测FAIL，按D036延期优化。** 四组CPU/GPU队列耗时通过，descriptor/private commit及部分计数仍超限；见 [性能报告](performance_report.md)。本次没有生产优化，Engine/Editor不变，测试EXE修复独占捕获冲突后单独冻结。

2026-11-03 · **D114：本机 PASSED_KEY_CORRECTNESS，计划 COMPLETE 并归档。**

原D111的光追同步、同源干净构建、历史资产/黄金图、actual cooked Player自然退出和可恢复交付缺口均由本机独立证据闭环。**319项独立审查通过，failures=[]、pending=[]。** 完整门禁表、实际命令/版本边界、原失败与恢复顺序见 [本机最终验收](evidence/M15/rtx5070-validation.md)。

- 最终主Engine `A0EEAFD3`；同源clean Engine `19157A1F`，1516个C++/Shader/CMake输入哈希一致；不同产物不混版。
- clean Debug/Player与正常AHT、CPU26/native16/public headers16、严格STATE/真实AS两模式、最终生产五类、空/3D各240帧和M0逐字节黄金、真实历史载荷、自动提交strict cooked包/Player自然退出、PIX/RDC当前捕获及SHA绑定原生回放均通过。
- 修复GizmoPass两处DrawMesh pass/instance实参颠倒；Player可选userDataRoot使运行数据留在F盘，四类非法路径提前拒绝。
- FINAL-07按D036延期；原性能FAIL、M11/M12用户放行、D033、Cloud质量FAIL、mipmap尾链未数值验收与未配置SDK保留。RDC消息证据仍unavailable/null，非0errors。长路径stage rename失败保留，短路径完整自动提交与最终运行独立通过。
- 原始证据：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/rtx5070-01/`，入口`delivery-manifest.json`、`independent-final-review.json`；工作树原dirty保留，本轮未提交。

## 历史D111：另一主机原报告（不覆盖上述本机结论）


2026-11-03 · 当前仅M15 · **未通过封版关键验收**。可行的实现、构建及回归记录如下；不推进、不归档、不以旧阶段用户放行替代本阶段证据。D036完整性能矩阵延期，原阈值/FAIL保留。

## 源码、设备与版本

- checkout：`C:/Users/liusongchen_e/OneDrive/AiluEngine`，master，起始/当前HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`。未提交；全部原有M11–M14 dirty保留。
- 产物根：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/session-01/`。原始失败、重试、源码和二进制manifest分别保存，不覆盖旧结果。
- 当前环境：Windows10 19045、GTX1050、驱动31.0.15.5161；不支持DXR。FSR/Streamline/OIDN_GPU为OFF/Not Configured，不报告这些SDK运行PASS。
- Core A Engine：`F5F17AD3373843D0752D46A710C2F3141D47A49FF84F149C6627ED0EA3754A51`。
- 最终B Engine：`9CB0FC6697CDAEDF979DDFD029D04A3D15B18116AC84BAC011519E2B9760E475`。
- 两轮Editor EXE：`3D7BCF55F3C92B29FA47008F0BAD952CCE9E3205280DA4BB7A02F8494A4A5E69`。EXE不变不表示DLL未变；每轮以实际runtime哈希为准。

Core A的1174项生产源码哈希已冻结。最终B相对Core A仅`Engine/Src/RHI/DX12/D3DTexture.cpp`的提前格式验证增量，见`final-production-delta.patch`；不能将Core A全部运行重标成B。`core-a-runtime/manifest.json`保留原91个exe/dll精确哈希，供旧证据查询，不放宽版本校验。

## 实现与设计判断

1. 全库调用/反射/资产审查后，仅移除无用户的`IsShadowMapFormat`、两个`ToRhiPixelFormat`、`DepthTexture`、`TotalGPUMemeryUsage`和`GetMainGPUSRVHandle`。`ColorTexture`、旧view selector、Render DTO/facade及存盘枚举仍有调用，保留并给出现有使用者和迁移路线。
2. 公共RHI头自动发现、native token/include及前端依赖闭包检查、精确Render/native include例外和逐头独立编译进入可重复脚本。没有为第二后端增加抽象层或新的owner。
3. D109真实正确性修复：在legacy texture基类分配前拒绝非法格式，防止构造抛错后析构扣减尚未Upload记入的内存；2D失败ReCreate在原资源释放前拒绝非法格式。不改通用GpuResource计账/registry/Fence协议，不承诺所有非法desc均事务式ReCreate。
4. D108测试移植：旧native fixtures从硬要求InfoQueue1改为复用现有严格callback/poll采集；缺消息证据不能当0errors。
5. D110测试readiness：BUSINESS-BRIDGE在上传提交后显式等待GPU并检查IsReady，再做legacy binding。原GBV两处未初始化root错误和0读回保留；shader、像素期望及生产提交语义未改。

详细调用/owner/布局审计见`evidence/M15/{legacy-audit,static-audit,creation-fix-review}.md`、`migration_summary.md`及`contracts/migration-map.md`。反射生成物由正常AiluHeadTool更新，没有手改。

## 已完成验证及边界

| 项目 | 实际结果 | 证据目录/文件 |
| --- | --- | --- |
| 完整Debug及正常codegen | 最终exit0；不是clean pull | `build-final-debug-01.log` |
| 显式Player/最终测试目标构建 | exit0；默认构建不包含Player | `build-final-targets-01.log` |
| 公共头/静态负测 | 16 roots/18闭包头/26受控native include边；16/16独立MSVC编译；8负测通过 | 日根`public-headers-msvc-01`、`static-negative-02` |
| 最终B CPU | 26步骤全部PASS；包含8个无GPU非法构造，global及RT计数前后相同 | `cpu-final-01` |
| D109 RED | Core A原4例均失败且计数下溢；保留原失败 | `creation-red-01` |
| Core A native | Debug/GBV共16步骤全部PASS、完整poll消息证据；原E_NOINTERFACE失败保留 | `native-02`；原`native-01` |
| Core A生产矩阵 | 39用例×2运行+58分析，共136步骤，原17失败保留 | `production-01` |
| BASE06/07合法参数重试 | 8步骤PASS；runtime仍为BASELINE，不升级性能/正确性结论 | `production-parameter-retry-01` |
| 最终B定向生产 | 5用例×2模式+6独立分析，共16步骤全部PASS/0验证错误 | `production-final-01` |
| LIFE | Debug100k及GBV10k独立分析PASS；Debug原180秒超时保留 | `lifetime-debug-retry-01`、`lifetime-01` |
| 静态RG | Debug/GBV各1000连续帧/32000像素、三transient、有界state/retirement | `lifetime-01` |
| 资产/材质CPU | record/replay/MaterialShaderLifetime/PlayerBootstrap四项PASS；Prefab为derived v1 schema | `asset-02` |
| Core A实际Editor | 240连续帧/0验证错误、前台截图已查看、正常退出/9文件恢复；不是M0黄金图 | `editor-01` |
| Core A PIX | 实际capture及独立pixtool replay exit0，绑定capture SHA | `pix-core-a-01`、`pix-replay-core-a-01` |
| 最终B实际Editor | 8类capture/32业务帧独立分析PASS，真实SendInput选中/清空、截图已查看、runtime设置/相机/临时Volume Undo/工作区恢复PASS | `editor-rg-final-02`；原参考图缺失失败保留`editor-rg-final-01` |
| 最终B RenderDoc | 实际capture及独立native replay loops1/缩略图导出exit0，缩略图已查看；显式CaptureOnly消息证据unavailable/null | `rdc-final-01`、`rdc-replay-final-01` |

最终格式用例在两个模式各验证4 ordinary/13 artifact uploads（12种格式）/4 depth资源、59 mip读回、5负创建及计账；新增4个live RG8失败ReCreate保留native指针、physical/legacy metadata、typed view、70字节CPU数据和计数。BUSINESS同时验证typed/legacy volume精确通道与两次在途Shader发布/替换的像素，不以进程exit0替代这些oracle。

LIFE100k Debug最终active0/pending0/state_entries=resident2/retired100000/submitted=completed6273；10k GBV最终retired10000/submitted=completed647。RG两模式state63→peak/final66、pending0、submitted=completed3091。只支持这些工作负载的有界性，不宣称全引擎无泄漏。

原17失败中：BASE参数及相应分析8、FORMAT负测及分析4、ST-AS及分析4、BUSINESS GBV1。参数/FORMAT/BUSINESS由独立新目录复验；ST-AS仍严格FAIL。完整尝试分类、case-specific CSV独立检查与原始日志入口见`evidence/M15/validation.md`及最终delivery manifest。

`selected-runtime-review.json`独立核对Core A147项/最终B42项选择性成功证据，failures=[]，明确不授予整套验收。`core-a-original-strict-review-02.json`仍严格保留失败历史。汇总工具把已知native诊断与Device进度行从断言区分，8真实样本/7篡改负测通过；callback不可用SKIP保留为review。最初62条schema混合派生诊断的报告保留，修正后的50条历史派生诊断不代表50个独立新回归。

## FINAL门禁

| 门禁 | 状态及理由 |
| --- | --- |
| FINAL-01 全部适用Gate | **BLOCKED**：ST-AS/真实DXR同步缺证；其余选择性复验与原矩阵分版本记录 |
| FINAL-02 干净拉取构建 | **NOT RUN**：本轮为既有dirty集成树的增量完整构建；尚无包含全部实现的干净源快照及干净构建证据，不能用增量代替 |
| FINAL-03 公共头隔离/独立编译 | **PASS（MSVC/本机）**；不冒充其他平台编译 |
| FINAL-04 旧资产兼容 | **PARTIAL**：当前资产/derived schema及材质CPU通过；原旧录制、旧Shader/Texture烘焙包证据不足 |
| FINAL-05 实际引擎/Editor/Player | **PARTIAL**：Editor/资源压力/多窗口生产用例有证据；实际cooked Player GPU运行与自然退出未完成 |
| FINAL-06 Debug/GBV | **BLOCKED**：已测适用最终增量0errors；ST-AS及真实DXR仍缺，原失败不改写 |
| FINAL-07 性能冻结比较 | **DEFERRED D036**，不作为本轮关键正确性门禁，未测PASS |
| FINAL-08 类型owner/迁移审计 | **PASS（明确保留adapter）**；不宣称旧API全删或服务已经完全后端无关 |
| FINAL-09 旧M5/M6全部Gate | **PARTIAL/BLOCKED**：现有case覆盖和当前Editor证据；DXR/黄金图/旧证据恢复仍缺 |
| FINAL-10 可恢复交接 | 有命令、版本、源快照及保留dirty的回滚边界；外部证据/clean build未恢复，**不宣称封版恢复演练全通过** |

`Application::GetUserHomePath`/PlayerApp目前把用户数据固定到系统profile下`AiluEngine/Player/`；按本仓库测试产物必须位于F盘的规则，本轮没有改生产路径或制造假Player运行。PlayerBootstrap只验证bootstrap/root规则，不能代替PlayerMain自然退出。

M0–M14原始F盘证据本机缺失，M14文档来自另一主机RTX5070；保留历史决定，不据此宣称当前二进制或当前截图等同原黄金图。D084/D090只放行旧M11/M12，不自动放行M15。Cloud原完整quality FAIL、mipmap尾部NOT_NUMERICALLY_VALIDATED、OFF SDK与历史性能FAIL均保留。

## 恢复顺序

读`README.md → progress.md → m15-closure.md → 本报告/相关evidence`。先核对delivery manifest、源码/Binary哈希及已选新旧尝试；不要重写原summary。随后在支持DXR的Windows机器补齐严格STATE-CORRECTNESS两模式与真实ASBuild/DispatchRays同步，恢复原黄金/历史资产证据，提供同源clean build和实际cooked Player自然退出。只有适用关键门禁闭环才能批准M15/计划COMPLETE；本计划没有M16。
