# M15 本机最终关键验收 — D114

2026-11-03 · **PASSED_KEY_CORRECTNESS** · 当前计划 COMPLETE。D111 是另一主机的历史阻塞，本轮使用本机独立原始证据闭环，不回写其原始 FAIL。

## 环境与版本

- checkout：`C:/Users/BoomBac/OneDrive/AiluEngine`，HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`；原 M11–M15 dirty 保留，本轮未提交。
- Windows 11 Pro Insider 10.0.26220，RTX5070，驱动 32.0.16.1742，MSVC 14.52.37025 / VS2026；Debug preset，profiler ON。
- 原始产物：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/rtx5070-01/`；入口 `delivery-manifest.json`、`independent-final-review.json`。
- Core B Engine：`EBBA4562E693C984B12CDD26717D68E91E71E2377930873DCD9365F3065EC113`；最终 Engine：`A0EEAFD34C54A23D2414CEA6CB050ECA468F9AF384E4DC3EFA30BBE0F11E9054`。
- 同源干净构建 Engine：`19157A1F9CF328F035BCF1D8EE356691201C17F7917745CBCEB3E6BCAD95A9ED`。独立源码路径/Debug 信息导致二进制 SHA 不同；1516 份 C++/Shader/CMake 输入逐文件同源，不把不同 DLL 的运行结果混为同一版本。

## 必要实现与发现

1. `GizmoPass` RG/legacy 两条路径把 `DrawMesh(world, sub_mesh, pass_index, instance_count)` 误传为 `(world, 0, 1, grid_pass)`；3D 实际提交零实例。仅交换两处实参。修复前 M0 黄金 FAIL/截图保留，修复后空/3D 原生 payload 与 M0 完全相同。M14 历史受控前后相同不代表当时已经通过严格 M0 对照。
2. Player 的 `player.json.userDataRoot` 可选绝对无父级目录，沿用既有 user-data/cache owner；未指定时维持系统 profile 默认值。仅为 F 盘隔离运行所需，4 类非法值均在 GPU 初始化前以 stderr 明确拒绝。
3. 导出现有 RayTracingGeometry/Scene 和 VertexBuffer::SetGpuStream，使夹具直接调用同一 Engine DLL 的生产实现，没有复制 AS owner/registry。
4. 新真实 DXR oracle 覆盖在途 Upload 顶点换版、BLAS build/update、TLAS build/refit 与 DispatchRays；真实旧 texture 读取 manifest 的 cooked sidecar，验证原 key、序列化与 GPU bytes；旧 Shader cache 验证显式版本失效及当前格式 roundtrip。

## 最终门禁

| 门禁 | 本机结果与边界 |
| --- | --- |
| FINAL-01 | PASS：CPU26、native Debug/GBV16、最终定向生产五类两模式、严格 STATE/ST-AS 与真实 DXR。已关闭阶段沿用原历史决定；本轮只补关键正确性。 |
| FINAL-02 | PASS：F 盘完整源/依赖副本，全量 clean-first build-debug、正常 AHT、显式 Player/夹具构建；1516 个编译输入与当前源码哈希相同。 |
| FINAL-03 | PASS：16/16 MSVC 独立公共头编译，18 头依赖闭包、26 受控 native include 边，0 静态错误。未声明其他平台编译。 |
| FINAL-04 | PASS（基线兼容范围）：真实 M0 Scene/Material 与缓存加载；100 旧纹理枚举 CPU roundtrip；2026-10-26 真 cooked texture 2 mip/20 bytes 两模式精确 GPU 读回；452 旧 v2 Shader cache 明确失效，240 当前 v3 载荷字节 roundtrip。失效不等于复用旧字节码。 |
| FINAL-05 | PASS：实际 Editor 空/3D 各240帧、前台/恢复；真实 strict cooked 包 CLI 提交/verify430，PlayerApp120帧/FinalBlit2/零运行时编译，实际 PlayerMain 前台呈现与 WM_CLOSE 自然 exit0，无强制停止。 |
| FINAL-06 | PASS（已测范围）：native/生产/STATE 的 Debug/GBV 消息证据与0 errors；PIX probe90帧0errors。RenderDoc capture 消息证据 unavailable/null，不能当0errors；回放是另一证据层。 |
| FINAL-07 | DEFERRED D036：未重跑完整性能矩阵，不作为本轮关键正确性阻塞；冻结阈值与原 FAIL 不变。 |
| FINAL-08 | PASS：沿用 M15 精确 no-caller/类型 owner 审计；有真实业务/存盘用户的 adapter 继续保留，不宣称旧 API 全删或所有服务完全后端无关。 |
| FINAL-09 | PASS（关键正确性）：本机恢复 M0/M14 raw，空/3D 严格 M0 native 黄金相同；actual DXR12帧、最终 clean DXR oracle、当前 PIX/RenderDoc capture 与 SHA 绑定原生 replay。 |
| FINAL-10 | PASS：命令/源快照/原始 raw/二进制 hash 与恢复入口可查；用干净构建的实际产物重演 STATE/ST-AS/DXR 两模式。独立审查319项，failures=[]、pending=[]。 |

## 原始证据入口

| 范围 | 目录/文件 |
| --- | --- |
| Debug 与干净构建 | `build-debug-grid-final-04.*`、`clean-build-final-04.*`、`clean-targets-final-04.*`、`final-source-manifest.json` |
| CPU / native / public headers | `cpu-02`、`native-final-01`、`public-headers-02` |
| 最终生产 | `production-final-01`仅选TEXTURE-INTEGRATION/TEXTURE-CPU两模式；其余选`production-retry-02`，原失败不覆盖 |
| 最终 clean 状态/真实 AS | `clean-state-final-02`：两模式各9 checks/4射线读回、在途Fence与顶点版本；另有`dxr-editor-01`实际RenderThread12原生帧 |
| M0 黄金 | `golden-empty-grid-02` / `golden-3d-grid-02`；各704×384、DXGI26、1,081,344 native payload bytes，与原M0逐字节相同 |
| 历史/当前 Shader | `historical-shader-02`：452 EXPECTED_VERSION_INVALIDATION；`current-shader-roundtrip-01`：240 exact roundtrip |
| Player | `player-config-negative-02`、`cooked-short-06.report.json`、`short-cooked-gpu-final-03`、`short-cooked-player-final-04`；最后实际窗口图已查看 |
| PIX | `pix-final-01`、`pix-replay-final-01`；capture SHA `081DC4D1F632EEB5FE04F8CD634389C9117BDF06BF94C03C83B432E22254BD8D` |
| RenderDoc | `rdc-final-01`、`rdc-replay-final-01`；SHA `D8A8BC3CB8578134766C51A15FE26BEB46AD52E88B4DAC7106D3927D60233EE3`，native replay一轮/thumbnail已查看 |

## 原失败与 Known Follow-ups

- WindowsApps Python alias 哈希失败、旧 PSO EXE 与新 DLL 不匹配、VS 环境探测失败、早期 Player 窗口就绪/遮挡、历史纹理夹具误读 JSON 主文档、Editor 与 smoke 同时执行触发 source guard，全部保留原失败；后续使用真实解释器/统一重建/PID前台验证/正确 sidecar/串行验证独立通过。
- 长路径项目两次 stage commit AccessDenied：进程结束后任务内移动与独立 verify 成功，但不冒充 CLI build PASS。另建短路径隔离项目，完整 CLI build/commit/verify 独立 exit0；最终 GPU 与 PlayerMain 直接使用该自动提交包。具体 Windows rename 根因未定位，作为路径/环境后续项，不改打包器源码。
- `legacy-player-01` 的旧 document-v1 不完整运行包报告缺少初始化资源并退出3，不计为兼容运行通过。其文件未改写；历史 Shader/texture 载荷及 M0 Scene/Material 分别使用上表真实样本验证。
- 原 M11/M12 USER_RELEASED、D033长100k GBV环境失败、Cloud完整质量FAIL、mipmap尾链NOT_NUMERICALLY_VALIDATED、未配置SDK、allocator/异常清理与性能问题继续保留；没有重写成实测PASS，也不声称全引擎无泄漏。

## 恢复与回退

从归档 README → progress → m15-closure → ValidationReport / 本文件 / F盘delivery manifest恢复。计划止于M15，没有M16。
重现关键验证使用 `Test/RunRhiClosure.ps1` 的具体 group/case 与真实 Python 路径；当前源码和干净快照的命令及版本由 raw summary 保存。
所有临时项目、源码/依赖快照、日志和图像位于F盘任务目录；原工作树dirty保留。回退仅逆向本轮review补丁，不能对整个dirty树reset/checkout。
