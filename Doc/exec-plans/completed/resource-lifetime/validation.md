# Resource Lifetime validation — 2026-11-30

## Result
M1 / M2 Accepted。入口：Graphics Analyzer → Content → Resource Lifetime。支持 Captured frame / Live。
使用原生UIElement、InputBlock、Dropdown、CheckBox、SplitView和虚拟化UITable；时间轴自身按可见行列裁剪。

## Build and CPU
产物根：`F:/AiluEngine/TestArtifacts/ResourceLifetime/20261130-01/`。

| Check | Evidence / result |
| --- | --- |
| Debug Engine/compiler/model | m1-build.log；PASS |
| Compiler endpoints and footprint | compiler-smoke.log；2035 checks，write-only/imported/versions/recompile/EndFrame/BC/3D/1000×200 |
| Logical memory model | model-smoke.log；33 checks；手算、unknown、去重、筛选排序、1000×200及200000访问；Debug初建70.08 ms（单次） |
| Shared navigation | navigation-model.log；181 checks；band选择、cursor、Live新ID/version、same-scene guard、失效清除 |
| Existing DAG canvas | canvas-model.log；4495 checks |
| Final Editor | m2-label-fresh-pdb-build.log；PASS |

小图独立手算：3个transient请求64/32/16 B，总112 B，inclusive peak96 B；Imported256 B被排除，A多个versions仅一次。
旧压缩Editor.pdb的增量写入发生LNK1201。旧生成文件保留在build-pdb-backup，重新生成后通过；未修改构建配置。

## Native interaction and images
产物根：`F:/AiluEngine/TestArtifacts/ResourceLifetime/20261130-native-02/`。
私有PID39560，独立bin/project/engine-res/profile，Desktop资源锁；场景M2Subresources。最终exit.json为0。
初始client1491×902，完整展示复验1920×1080，content_scale1。未保存测试场景。

| Phase | Result |
| --- | --- |
| probe | 36/36资源；14 transient；estimated25.96MiB / peak19.69MiB P12（原1491×902 scene viewport） |
| navigation | Fit、Zoom in/out、middle drag横纵滚动通过；复位横向origin |
| filters | 搜索、Texture/Buffer、Transient/Imported/Exported、Size/Lifetime；全图metrics不随显示筛选改变 |
| themes / themes-full | Light → Dark → Light原生切换、几何一致、恢复原theme；完整1920×1080host亦通过 |
| selection | pass header、resource band、Inspector实际access；Resources/Graph/Lifetime共享record/version/boundary/index |
| live | 不同frame/execution保留同资源角色；P0存活筛选36→3（Imported），transient demand0；scene Main往返并清旧选择 |
| restoration | host尺寸/主题恢复；原M2 scene GUID恢复，两个scene SHA256不变；正常退出 |

实际打开检查的图像：probe/probe.presented.png、selection/resource-access-selected.presented.png、
themes/theme-light-0.presented.png、live/live-at-current-pass.presented.png、themes-full/theme-light-0.presented.png。
Inspector实际显示格式、维度、mips/layers/samples、estimated size、Unknown allocation/alignment、compiler区间、各version与访问列表。
原生图像与流程证明对应条件下的功能及显示；截图数值非空sanity、引擎PNG传输和模型看图为不同证据。
最终仅将状态栏计数文字澄清为Live transient，之后单独Debug build PASS；没有重复所有原生用例。

## Source checks and limits
- 新资源DTO采集只由atomic Live-page gate或active capture触发；关闭分支不遍历资源、不分配lifetime DTO（源码检查）。
- 生命周期复用compiler区间；资源id合并versions，导入physical wrapper由原Import映射去重；Editor只持有immutable values。
- allocation/alignment未知，不推测heap/aliasing/residency；known-size subtotal遇unknown明确incomplete。
- Export分类反映采集时已观察到的Export调用；snapshot在pass录制前生成，不提供后续execution-time Export事件历史。
- 不提供本次关闭工具的allocator trace/A-B；不宣称1000资源UI的特定帧率。1000×200是compiler/model压力验证。
- 常规原生点击、选中、滚动及主题状态已覆盖；未逐控件截图验收pressed、键盘focus-visible/Tab导航或穷尽DPI矩阵。
- 浏览器URL policy拒绝file协议打开附件，未绕过；参考来自已读HTML布局/语义，无HTML渲染截图或逐像素对照。
- 首轮native-01缺共享ShaderInterop头导致黑图，保留失败证据，未把它算视觉通过；补齐真实相对依赖后native-02通过。
