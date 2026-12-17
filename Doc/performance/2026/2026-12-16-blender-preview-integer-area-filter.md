# Blender 预览纹理：在线性光中直接做整数区域缩图

## 问题与背景

本机 Debug CPU probe（`PS16-03`）中，真实4096²颜色图缩至512²的sRGB过滤中位数为1526.870ms，同文件linear对照为310.576ms。
源解码约0.85s、两次源hash约0.55s也占成本，所以缩图优化不能直接等同整个预览链的收益。
用户当前只关注preview_ready速度，不等待后台原图；本机无录制轻量采样参考为198.461s，异机94s不参与比较。

## 根因与分析

原路径对任意大比例缩图使用DirectXTex非WIC TRIANGLE。库源码的LoadScanlineLinear/StoreScanlineLinear按typed sRGB执行转换，
它保证颜色语义，但在大幅降采样时仍处理大量源颜色样本。probe确认sRGB过滤阶段更长；具体热函数尚无采样，不把差异全部归因于某个pow调用。
整数缩放可以改用不重叠区域的BOX积分，每个源像素只累加一次，并以256项查表替代对相同8bit编码值反复求解传递函数。

## 实现机制与性能原理

只为RGBA8 UNORM/SRGB、源宽高均整除目标宽高且确实缩小的情况启用 `ResizeIntegerRgba8`。
对每个输出像素覆盖的源区域，sRGB RGB通过标准分段函数的256项double表解码；double求和后除以区域像素数，最后只编码量化一次。
alpha用u64累加后直接数值平均；linear/data/normal RGB直接平均数值，不新增归一化、swizzle或预乘。
双精度避免大区域累加饱和和反复8bit中间量化；16K尺寸上限下alpha累加不溢出u64。按rowPitch访问每行。
只分配目标RGBA8图和约2KiB不可变查表，不分配整幅float图，不提高现有准备预算。
非整数比例、HDR/float、其他格式保留原DirectXTex路径；原图DecodeExternal、并发、source proof和发布生命周期均不变。

## 工程权衡

BOX区域核与旧TRIANGLE空间权重不同，边缘/脉冲的像素会改变；保持的是线性光过滤语义，不是与旧图逐字节相等。
不采用每级typed sRGB的2x BOX链，因为每级都重新解码/编码并量化；也不采用整幅float中间图，以避免4K图额外256MiB存储。
本次不使用关闭sRGB的办法，不拓展到非整数核或任意通道格式，也不放宽内存调度额度。
收益上限受源解码、hash、Mesh和producer工作限制；当前仅针对已测的一项预览成本。

## 正确性与效果验证

新增独立区域积分参考，覆盖梯度、白色脉冲、alpha，以及sRGB和numeric对照；RGB允许1个8bit量化单位误差。
已有checker要求50%黑白sRGB平均约188，linear平均约128；HDR负值/超1值、DDS、NPOT和单轴缩图继续复用原smoke。
当前产物目录 `F:/AiluEngine/TestArtifacts/PS16-05/`。定向Debug构建通过，预览smoke 302 checks、准备队列smoke 57 checks通过。
同manifest的48 samples通过。首轮跨运行比较中4K sRGB resize约305ms，但总wall未改善、未改动的路径也变慢，故未将其当成整链路收益。
为隔离运行环境变化，probe增加同worker/同进程的旧DirectXTex参考：在正式wall区间外重新解码同源RGBA8，按旧BOX2x/TRIANGLE flags计时，
参考过程暂停collector，避免把额外解码/打包污染生产阶段数据。它仅比较过滤阶段，两个核空间权重不同，正确性由独立区域积分保证。

| 案例（3次中位数） | 新区域核 | 同进程旧过滤参考 |
| --- | ---: | ---: |
| 真实4K sRGB颜色 | 128.343ms | 1435.691ms |
| 同文件linear | 180.794ms | 278.114ms |
| 真实4K linear法线 | 179.859ms | 280.933ms |
| 真实1K sRGB JPEG | 49.274ms | 100.814ms |
| 非方形4K sRGB fixture | 63.209ms | 707.199ms |

参考probe的48 samples均通过，已确认正式source_decode计数每次为1，参考解码未混入正式计时。
这是Debug受控过滤阶段数据，不是Release或整场景加速比。The Shed无录制轻量采样preview-only复测已完成，不等待后台原图。

### 原生预览观测

`PS16-05/comparison.json` PASS：当前缩图实现下preview_ready首次观测144.243s，之前`PS16-04/light`为198.461s，
本次减少54.218s（27.3%）。每侧仅一次、OS cache与系统噪声不受控，称为观测改善，不作为稳定Release收益。
两侧Editor、Plugin、Blender、源、add-on、EngineConfig、全部源依赖内容、消息计数和几何载荷字节一致；Engine DLL随本次优化改变。
本轮End确认144.079s，Blender generation89.484s，说明预览链还有明显的producer/Mesh/解码/hash成本，20s目标仍未达到。
预览失败数仍为84，未通过忽略失败获得收益；这是owner就绪信号，不是最早显示像素的精确时间或全源视觉通过。
原源/依赖未变，全部自有进程exit0、共享配置恢复、D3D error0；后台原图仍有待处理项，按用户范围正常取消收尾。

## 可迁移经验

对取值域很小的编码信号，先查表解码、在高精度空间累加、最终一次编码，可以避免重复传递函数和中间量化。
优化前应区分颜色语义、滤波核与输出精度：保留sRGB并不要求保留原核，但换核必须有独立能量、梯度和alpha断言。
快速路径要有精确的格式/整除前提，其余输入复用已有通路；不为常见情况的提速扩大资源预算或改变资产生命周期。

## 源码索引

- `Engine/Src/Assets/TextureImporter.cpp`：ResizeIntegerRgba8、DecodeExternalPreview。
- `Test/TextureExternalPreviewSmoke.cpp`：CheckAreaFiltering与既有色彩/HDR/DDS/NPOT断言。
- `Test/TexturePrepareProbe.cpp`：单worker同源阶段计时。
