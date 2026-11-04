# M1 validation — 2026-11-04

**M1 PASS**：Engine/Editor Debug 构建、离线逻辑、运行时生命周期/序列化、Transform/HitTest/裁切数值、Dirty/OnDemand、双主题演示与实际 PNG 检查通过。M2/M3 未实施。

## Source and environment

- Checkout：`C:\Users\liusongchen_e\OneDrive\AiluEngine`，`master`，实施基线 `da907319`。
- `F:\AiluEngine\build\debug\CMakeCache.txt` 的 `CMAKE_HOME_DIRECTORY` 指向本 checkout。
- CPU：Intel Core i7-8700 @ 3.20 GHz，6C/12T；GPU：GTX 1050，驱动 `31.0.15.5161`。
- 配置：Debug、D3D12 debug layer、异步 command recording；`SEPARATE_LOGIC_THREAD` 未启用，仅源码审计。
- 所有证据根目录：`F:\AiluEngine\TestArtifacts\ui-animation-m1-20261104-001`。
- `evidence-manifest.json` 保存实际运行 Editor.exe/Engine_d.dll/UIAnimationSmoke.exe SHA256；隔离副本与本次构建对应文件一致。
- 构建源为当前工作树，包含用户原有未提交修改；独立 M1 提交不纳入这些修改，因此本报告不是 clean-checkout 构建证明。

## Acceptance

| M1 门槛 | 结果 | 证据 |
| --- | --- | --- |
| Engine + Editor 构建 | PASS | `cmake --build --preset build-debug`，最终 `build-debug-07.log`，exit 0；最终增量无新增编译警告/错误 |
| 插值/异常输入/端点 | PASS | `runtime-smoke-03.log`：四种 easing、不同步长、dt=0/负/NaN/Inf、负 duration、类型错误、精确端点与活跃数归零 |
| Handle/替换/并行 | PASS | 40% 接管、数组增长、slot generation、旧 handle、重复 Cancel/Complete、三属性并行 |
| 回调与生命周期 | PASS | 目标/父节点移除、外部 Ref 保留、Widget Destory/析构/注销、跨 owner、完成队列撤销、捕获析构重入、递归注销、Replace 中关闭 Widget |
| 非序列化 Presentation | PASS | 内存 JSON 实际保存/重载：旧动画取消、旧子项离树、fresh presentation 中性、基础 Translate/Scale/Rotate 保留 |
| Transform/HitTest/裁切 | PASS | base + offset/base * multiplier、嵌套 Canvas、ScrollView viewport 数值、非平移父子矩阵及逆命中独立三角函数 oracle |
| Dirty/OnDemand/空 Tick | PASS | 三组真实 Renderer 基准均 Layout=0；活跃帧同帧唤醒；完成后更新/paint=0、cache hit=1/miss=0；空 Tick 不遍历静态元素 |
| Debug 演示 | PASS | `visual-03/result.json`：Light/Dark 各 Move/Scale/Rotate 终点、中途反向、移除活跃目标、关闭注销、静止停止失效 |
| 实际图像 | PASS | 已查看两主题正向/中性 PNG；Rotate 完整、文字可读、无越出面板；`visual-03/image-analysis.json` 双主题主体面积门槛通过 |

离线单独运行也通过：`cpu-smoke-03.log`。最终运行时测试在无 Editor 并发的隔离项目运行，exit 0；最终隔离 Editor 自然退出，`editor-visual-03-runtime.log` 记录 normal exit / lifecycle PASS。

## Implementation and decisions

- 新增 `UI/Animation/UIAnimation.h`、`UIAnimationSystem.h/.cpp`。Manager 独占 owner；typed To、Cancel、Complete、CancelAll、CancelProperty、CancelWidget、Clear、Shutdown、Tick/TickFrame、ActiveCount、Stats。
- 唯一 Tick 点为 Prepare 采集 Widget/NeedsUpdate 前；应用 frame ID 去重，事件已分发，Widget 更新与动画在同一线程，回调创建动画下一 Tick 推进。
- Element 仅新增一个按需分配 Presentation 指针；Update/Arrange 共享合成。完成 Hold Endpoint、取消/离树 Hold Current、Reset 明确恢复中性值。
- 完成队列在求值遍历后发送；slot 先失效才释放回调捕获；创建 replacement 先登记实例才取消旧捕获；注销操作保留局部 Widget Ref，覆盖递归重入。
- 修正现有 UI 行向量矩阵组合为 `local * parent_world`，防止子 scale/rotation 变换父级窗口位移。保留现有 self-slot pivot 与角度方向。
- AppendQuad/DrawImage 共享逐顶点 SDF anchor 编码，令既有 VS 的 `(position.xy - rect.xy) / rect.zw` 在旋转后仍得局部 UV；无新 Shader、顶点流、Style/反射字段或资产版本。
- Debug 菜单 `UI Animation Demo` 和 `editor.ui_animation_demo` 共用真实原生 Widget 演示；定位 Canvas + 局部零 Slot 目标，默认不透明 Border surface，Weak 回调。
- 正常 codegen 仅更新 UIElement generated 宏的源码行号，没有手改生成文件。

## Performance observations

真实 Renderer：800×400、1000 个 Button、一个 OnDemand Widget、UI dt=1/60；每组 12 暖帧 + 60 采样。下表来自最终 `runtime-smoke-03.log`，数值为 mean / P95。

| 指标 | 静态 1000 | 活跃 100 Tween | 完成后静态 1000 |
| --- | --- | --- | --- |
| Layout count | 0 / 0 | 0 / 0 | 0 / 0 |
| Widget update count | 0 / 0 | 1 / 1 | 0 / 0 |
| Geometry cache hit / miss | 1 / 0 每帧 | 0 / 1 每帧 | 1 / 0 每帧 |
| Paint build ms | 0 / 0 | 9.60921 / 15.2375 | 0 / 0 |
| Animation Tick ms | 0 / 0 | 0.062825 / 0.0834 | 0 / 0 |
| RenderUI wall ms | 100.934 / 117.240 | 119.530 / 166.164 | 95.6865 / 106.225 |

离线 1000 个无文本元素，60 暖帧 + 600 采样：空 Tick 外部计时 mean 0.0000528 ms / P95 0.0001 ms；100 活跃实例求值+失效 mean 0.008881 ms / P95 0.0096 ms。内部空 Tick 不读时钟，Stats 耗时为 0；外部极小数接近计时分辨率。

RenderUI wall 包含 GPU/Present/资源与 shader 工作，存在明显波动；这些数据只记录本场景成本与恢复行为，不是受控的代码前后 FPS 比较，也不代表纯 CPU 帧耗时或固定改善百分比。活跃 Tween 会使整个 Widget paint cache 失效，实际重画 1000 控件的成本已保留，未绕过。

## Image evidence and failed controls

- `visual-01`：driver/transport PASS，但实际图片 FAIL（父级位移参与子级 Scale/Rotate，Light backdrop 对比度不足）。
- `visual-02`：矩阵与不透明背景已正确，但旧屏幕坐标 SDF 把 Rotate 切为三角形，实际图片 FAIL。最终像素 oracle 对该失败控制仍 exit 1，面积比 Light 0.4303、Dark 0.4297。
- `visual-03`：两个主题各一张 forward、一张 neutral，均 1421×791，共 4 PNG；capture manifest 分别记录 engine_frame，没有声称是连续动画帧序列。
- 最终固定阈值 0.85～1.15：Light 2115/2194 = **0.96399**，Dark 2187/2213 = **0.98825**，exit 0。RGB 欧氏距离容差 6；主体/背景分离 >40；独立 ROI 不覆盖其他按钮。已实际查看四张图，不只依赖读回断言。
- 像素 oracle 初版旋转方向符号错误，曾对正确截图假 FAIL；按 `Transform2D::ToMatrix` + row-vector 公式修正，未调整阈值，失败/成功两组控制重新验证。原报告保留为 `image-analysis-pre-oracle-fix.json`。

## Reproduction

从 checkout 构建：

```powershell
cmake --build --preset build-debug
```

隔离运行目录已有最终二进制与依赖；为使默认日志也在 F 盘，测试从该目录运行：

```powershell
Set-Location F:\AiluEngine\TestArtifacts\ui-animation-m1-20261104-001\runtime
.\UIAnimationSmoke.exe
.\UIAnimationSmoke.exe --runtime ..\project\animation.ailuproject .\EngineConfig.json
```

启动本次 Debug Editor 后，指定对应 PID，并为每轮提供新的输出目录：

```text
node Test/UIAnimationValidation.mjs <isolated-project-directory> F:/AiluEngine/TestArtifacts/<fresh-output> <editor-pid>
python Test/UIAnimationImageValidation.py F:/AiluEngine/TestArtifacts/<fresh-output>
```

## Scope and preservation

- 原有 `RenderView.cpp`、`dock_layout.json` 和 Widget.cpp 的 Profile 注释改动保留。三个隔离 Editor 的布局自动保存均先备份，再严格哈希恢复；最终 Dock SHA256 为 `A859CA6DFD95B8A3D29611FD64C0063CBDB0EF329A0E95EE6C43706D4E25FC77`。
- 临时项目、二进制副本、日志、缓存和 PNG 均在任务 F 盘目录；测试进程已退出，原主题已恢复。
- M1 独立提交仅纳入本阶段代码、测试、架构文档和本报告。用户提供且原本未跟踪的 README/progress/m1/m2/m3 计划基线保留原跟踪状态，更新后的恢复状态在工作区 `progress.md`。
- 本阶段证明原生 Widget 的程序化行为与实际捕获图片，不声称人工鼠标点击验收、完整 Editor 设计一致性或连续帧视觉稳定性。
- 保留既有非零 self-slot pivot、轴对齐 clipping、零/奇异缩放等数学边界；没有扩展布局 Tween、Style/Opacity、Popup Enter/Exit。后两项分别待 M2/M3。
- Debug runtime 观察到渲染/Material teardown 诊断；本阶段未做基线归因，也未把全引擎告警或分配器输出等同于动画生命周期验收。

**Next：M2 已解除 M1 前置阻塞，等待下一次按 README/progress/当前 Milestone 执行；本次未读取后续实现详文。**
