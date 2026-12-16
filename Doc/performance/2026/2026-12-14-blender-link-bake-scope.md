# 收窄 Blender 材质烘焙：二维处理、通道路由与运行时 UV

> 2026-12-14。有限范围实现与验收完成，R8未实施；完整M4仍OPEN。以下区分局部实测、静态规则和完整场景未验收部分。

## 问题与背景

原转换器以材质为路由单位：某个通道不符合直接PBR合同，整个材质进入几何烘焙。再叠加对象/atlas身份，一份源材质会生成许多派生输出。
The Shed原失败前缀有1200份唯一编码纹理、约23.3GB完整mip载荷；已有同源分析为123个材质、1085个规划烘焙身份。这些数字范围不同。
单纯缩窄GPU格式不能消除多余输出；本次先减少工作和资源数量，用户明确暂停R8，并允许Standard Lit加入纹理缩放偏移。

## 根因与分析

两层成本必须分开：材质整体回退让可直传通道也重新采样、编码；对象独立身份又让同样的输入按对象重复处理。
但共享不能只凭材质名或图像路径。另一材质可能改变整对象atlas；modifier可能改变evaluated UV、面掩码和法线；空间/对象输入还可能依赖旋转和位置。

二维预处理也不是通用等价替代。例如过滤两个纹理后相乘，通常不等于先逐像素相乘再过滤。节点频率最高的纹理×纹理模式因此没有直接放行。
本次先选择单图仿射运算，并保持完整输入范围不发生新增clamp；未知第二输入、Factor、UDIM、非线性和空间采样继续回退。

## 实现机制与性能原理

### 单图二维recipe

`texture_processing.Plan`只读解析实际socket/group实例，不读像素或创建GUID。图像头用于限制已知byte格式、尺寸及alpha解释。
支持通道提取、有限Math加减乘、与常量的RGBA Mix/Multiply、严格中性的Hue/Saturation下Value缩放和有限Invert。
Export在节点线性域运算，再按既有RGBA8 PNG合同编码；没有引入R8。未知sRGB STRAIGHT alpha或dirty buffer不能仅凭文件头证明，继续回退。

输出按源和运算共享，不包含材质/对象ID，也不包含运行时UV变换。既有bounded prepared cache校验源proof、实际读取像素SHA和输出文件SHA，
miss发布新路径，不覆盖排队包引用的旧文件；PNG worker仍须完成ready barrier。缓存命中仍有像素读取/哈希成本，不宣称warm零工作。

### 逐通道选择

单一Principled closure且实际导出UV合同一致时，分别证明color、normal、roughness、metallic和emission。
仅未证明的通道保留原生target；其余使用常量、源图或二维recipe。Coverage和原alpha分类保留，linked/非opaque alpha不绕过base packing。
独立atlas、active/render UV不一致及分层closure保留原路径。混合batch按guid选择target，丢弃面的dummy不成为共享输出。

独立审查发现旧native标量图显式取RGB的Red，而旧direct标量路径使用亮度值。此轮不统一该历史差异；partial route对未显式选通道的RGB scalar继续native，
并增加非灰度对照。这样不会因为优化另一个通道而静默改变原回退材质。

### 运行时UV缩放偏移

每个Standard Lit纹理槽使用作者full `[sx,sy,ox,oy]`向量，沿用既有材质序列化。UV是材质采样行为，不进入Texture资源recipe。
GPU另有六bit派生mask：零mask表示identity，置位时读取full向量，避免用`scale-1`编码丢失极小scale。Raster CB利用现有padding放mask，仍为256B；
MaterialData保留原128B前缀，新增六向量和mask后stride为240B，所有既有消费者同步。

Blender传输会翻转V，故source `[sx,sy,ox,oy]`必须转换为Engine `[sx,sy,ox,1-sy-oy]`。
POINT/TEXTURE/VECTOR无旋转Mapping可在有限规则内转换；TEXTURE使用逆映射，零除和未知输入拒绝。协议新增可选feature，旧peer未协商时继续烘焙非单位Mapping。
光栅六槽、alpha depth/shadow/motion及现有Compute/DXR/CPU材质与发光三角消费者保持同一变换；不新增原本不存在的CPU/RT normal BSDF行为。

### 有证明的输出共享，保留协议身份

本轮没有修改BakeIdentity/GUID规则，而是在既有payload cache旁增加有界weak index：`shared input digest → (canonical GUID, expected input digest)`。
只有actual UV一致且无独立atlas、proper非奇异TRS、所有槽实际依赖为UV且无native normal pass时，才进一步计算完整geometry、graph/image、槽位、scale和材质recipe proof。
同源mesh且这些输入相等的对象可共享已完成输出文件；alias仅deep-copy小型JSON，改回自己的GUID/name，建立自己的原有input/output proof。
因此可少做bake/PNG、让Engine复用相同编码纹理，同时保留原场景/材质身份和独立绑定验证。

Index不拥有RNA、像素或payload，受既有4096上限约束；canonical被淘汰、覆盖或输出被改写就miss。命中须等待真实PNG ready并重验输出SHA，
已验证输出proof可传给alias，避免Flush把同一输出当未完成任务重复建立初始proof。worker失败和发送失败透传中止snapshot，不能吞作miss再烘焙。

NormalMap不能无条件归为UV-only：例如`NormalMap.Normal → SeparateXYZ.X → Roughness`会把世界法线分量带入标量，两个旋转对象即使local geometry相同也可能不同。
通用walker因此保持拒绝NormalMap/Bump；受控normal-role及非退化TBN证明不在本次共享范围。原保守atlas策略也未放松。

## 效果与验证

- 真实Cycles小混合材质：pass **4→2**，颜色像素保留原测试容差，normal源图复用、roughness保留源图分辨率。透明度及非灰度Red回退另有对照。
- 二维处理原生测试包括独立Cycles sRGB/HueValue像素oracle、输入/输出篡改失效与不覆写旧文件；原identity-only 202检查继续通过。
- runtime UV producer验证POINT/TEXTURE/VECTOR、负/零/极小scale、V翻转共轭和旧peer回退。
- Debug集中构建完成Engine/Editor/Plugin/Player及相关测试；SamplerSmoke缺Windows include顺序经窄修复通过编译。
- CPU材质实采样106 checks、Live Link严格解析/复用107 checks通过。GPU 16样本、极小scale相对误差、256B实际material block/序列化和五组raster capture像素分析通过，正常退出。
- BUFFER-POOL真实GPU PASS，debug errors=0，验证240B MaterialData相关材质表上传/增长/读回。该结论不扩展为完整渲染场景验收。
- 共享原生43项：首次2pass，平移/旋转的第二对象0pass/1hit；独立第二次原生重烘焙的color输出差0，GUID/name分别保留。
- 真实installed operator冷暖两个End独立source→wire→actual各223项PASS，含四流/拓扑和逐槽UV。cold仅1batch/2pass/1共享hit；warm无新增bake/PNG job，3次material reuse。
- fresh严格重开PASS，三Mesh完整内容和非identity UV向量一致，无transient豁免；所有owned正常退出、12共享文件恢复。capture传输通过并查看GBuffer中的重复图案，未声称完整源视觉等价。
- 最终同源只读规划身份仍1085；39个绑定（均Material.001）仅满足共享前置条件，还需runtime完整proof才能命中。候选通道数不是新增省略次数，零emission等原有裁剪已存在。
  尚无完整The Shed新耗时或峰值下降数据。

证据根：`F:/AiluEngine/TestArtifacts/BlenderBakeScope_20261214/`；实际GPU通过为`buv-g04`、`buv-b01`，原生为`buv-n02/s0/scene_0`、fresh为`buv-r02`。
最终zip/source/隔离installed共24模块一致（package03）；native使用冻结package01，后续仅能力感知只读Analyze修复由r3policy01覆盖，03较02仅行宽格式、AST相同。
旧失败保留：r1a动态operator mock计数失效、r1rgb01误以材质乘数代替纹理值、旧feature合同测试未显式隔离、首次GPU夹具缺shader依赖头。
这些失败分别修测试观测/合同或fixture；没有放宽实际像素容差或覆盖原报告。
另外g02发现真正的MotionVector ALPHA_TEST局部变量作用域错误，已加正确block并经后续runtime shader编译通过；g03触发旧standalone smoke未真正Present的ImGui断言，
仅修测试frame/Present收尾。n01复制fixture时PNG位于source目录外，实际源也缺图；新fixture自包含且fail-closed，n02再验收。
n01/r01唯一strict binding差异是magenta回退颜色保存/加载的1个f32 ULP，原FAIL保留；n02/r02使用正确纹理后按原严格规则通过，未调整阈值。

## 工程权衡与可迁移经验

### 补充：The Shed单次Quick Preview计时

用户随后要求开启编辑器实测一次快速预览。2026-12-14以当前Debug二进制和package03运行可见Editor、隔离工程及原源副本，
待Blender加载和连接完成后由runner显式触发一次Preview。触发至sender drained且本次Engine End成功应用为**244.436s（约4分4秒）**；
Engine自身Begin→End为244.043s。准备目录、依赖hash、源复制和Editor/Blender启动均不在该同步窗口，OS文件缓存不受控。

Blender生成阶段122.391s，其中发送capacity wait累计80.409s；生成后排空102.675s，registered operator至排空225.119s。
World环境处理11.320s保留在生成阶段；没有材质bake batch/pass。Engine Apply累计128.197s，material parse/bind61.589s、mesh upsert66.037s，
texture.load_external48.410s、scene.update_gpu_scene68.029s。这些是含子阶段或跨阶段重叠的累计指标，**不能相加重建总耗时**，
逐消息queue wait之和同样不是用户等待时间。数据支持这次预览已受接收端导入/场景维护与背压限制，而非材质烘焙。

Engine纹理完整mip decoded累计6,604,629,912B；PSAPI采样Editor private峰值22,359,703,552B，working set峰值13,072,142,336B，
两种口径分开，不能用它们宣称全质量内存收益。单次Preview会近似材质，未运行图像等价或完整M4验收，也不是优化前后对照。

原生完成、实际wire与两端计数审计通过；Editor/Blender均exit0、12个共享文件恢复、原source/deps不变，测试进程已退出。
证据：`F:/AiluEngine/TestArtifacts/shed-preview-20261214-02/s0/scene_0/summary.json`及`preview-timing.json`。
首次01误读用户旧installed add-on而缺Preview operator，未开始同步；其FAIL保留，02显式使用隔离package03，24模块源码/installed字节相同。

先明确每种输出依赖，再选共享层级：原图及二维recipe可以跨对象，而最终atlas图还依赖geometry和覆盖。运行时参数能够表达的采样变换不应烘进每对象像素。
优化必须保存完整分支、颜色空间和过滤次序；未知图回退通常比新增通用图解释器更简单可靠。
布局扩展既要检查stride/offset，也要检查zero初始化、旧资产缺省、序列化和所有CPU/GPU消费者；只修可见的GBuffer采样会留下阴影和光追不一致。

## 源码索引与尚未完成项

- `Tools/Blender/ailu_live_link/{texture_processing,material_sync,material_bake,connection}.py`：recipe、通道路由、生命周期和feature gate。
- `Engine/Res/Shaders/hlsl/{material_uv,standard_lit_common}.hlsli`、`Engine/Inc/Render/ShaderInterop.h`：变换与材质布局。
- `Engine/Src/Render/{Material,SceneRenderPreparation}.cpp`及LightTransport/RayTracing材质采样：作者数据到各消费者。
- `Plugins/BlenderLiveLink/{Inc/LiveLinkReuseCache.h,Src/LiveLinkSession.cpp}`：严格导入、语义proof和持久化。
- `bake_dependencies.py`、`material_bake.py::{SharedBakeEligibility,_SharedBakeProof,_ReuseSharedBake}`：实际依赖、输入/输出proof和weak alias index。
- 本次合并的是有证明的工作与输出，身份未改。完整The Shed M4冷暖/增量、图像与durable-only重开仍须单独验收。
