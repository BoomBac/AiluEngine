# Blender World 简单环境图的直接转换

## 问题与定位

The Shed 的 `PS16-06/shed-repeat` 中，Blender World 导出累计 23.182 秒。
`world_sync._bake` 为光照和相机背景各调用六次 Cycles CPU 渲染，每次 128×128、1 sample、2 线程，
还会把每面写入 EXR 后重新读取，再投影成两张 512×256 纬经图。已有日志记录了十二次 face.exr 写入。
这一段在几何发送之前执行。历史日志无法证明 The Shed 的实际节点图符合简单环境图条件。

## 实现与原理

`_simple_world_branches` 识别常量 Background，或直接连接到 Background 的线性浮点等距柱状 Environment Texture。
也支持仅以 Is Camera Ray 选择两条 Background 分支的 Mix Shader。输入节点带动画、映射连接、其他光线路径、
Volume、非线性或非浮点图像等情况保留原 Cycles 烘焙路径。匹配成功后 `_simple_pixels` 按目标方向读取源像素，
在场景线性空间双线性采样并乘 Background 强度。光照与背景分别使用相反方向，沿用原导出与引擎的约定。
`_bake_simple` 将结果写成原协议要求的两张 32 位 EXR，现有 World revision 和会话缓存继续使用。

该路径仍需要读取源像素、重采样和写出 EXR。直接传原文件路径会丢失光照方向变换，且无法表达独立背景强度。
引擎现有 World 接口的强度与旋转对两张图共享，因而保留单位强度、零旋转，在图像中完成转换。
没有修改 World JSON、引擎组件或着色器。复杂节点继续走已有路径。

省掉的是十二次渲染和中间面文件读写。采样直接使用源图，空间权重与原 128² 面投影的离散采样有所不同，
高频 HDR 的像素值可能不同。接近极点和经线接缝时依赖纬经坐标及环绕插值。
大图读取会占用源图大小的浮点数组，当前仅接受 Blender 已加载的四通道 Linear Rec.709 浮点图。

## 验证与限制

`PS16-08/world-final/result.json` 和 `world-final.log` 记录 Blender 5.0.1 后台合成测试。
用户随后授权测试最终实现。`PS16-09/world` 首轮失败于映射默认值判断，诊断日志保留在 `world-diagnose.log`。
Blender 节点初始化值与 RNA 声明默认值存在差异，已依据诊断修正 scale、轴映射和颜色映射默认值。
`PS16-09/world-fixed/result.json` 和 `world-fixed.log` 最终回归通过，覆盖映射、投影、颜色空间、动画、Volume、静音和文件 EXR。
文件测试使用合成 EXR，真实 HDR 文件和 The Shed 的实际匹配情况仍待原生场景观测。
测试使用有方向变化的彩色图与不同的光照和背景强度，并与原 Cycles 方案比较。
光照和背景平均绝对误差分别约 0.00490、0.00172，95 分位分别约 0.01538、0.00538。
测试也检查 EXR 往返、缓存复用、常量输入，以及不支持的映射和光线路径回退。
这些误差包含原方案的低分辨率面投影误差。合成测试不能证明 The Shed 实际触发快路径。
静态审查增加了 Color 输出检查、纹理与颜色映射默认值检查、负值与非有限值回退，以及映射参数的缓存签名。
文件图像通过现有缓冲区访问尝试加载，未调用 reload。合成文件 EXR 的匹配与回退已通过。
新增 `world_direct_exports`、`world_cycles_exports` 计数和对应计时，后续可确认实际采用的路径。

## 节点组与旋转支持

`PS16-09/world-inspection-groups.json` 的隔离副本检查确认 The Shed 使用 `goegap_1k.hdr`。
活动链经节点组、Generated 坐标、Z 旋转映射和 Background 输出，组输入提供旋转 −4.8 和强度 8。
未连接到输出的 Mix 节点不会改变该活动链。此前匹配器拒绝节点组，因此仍执行 Cycles。

现在按 socket identifier 和类型解析节点组接口，只计算 Value、RGB、Combine XYZ 等常量输入。
映射仅接受零平移、单位缩放、Z 轴旋转以及 Generated 坐标。方向在纬经采样之前旋转，之后按 Background 强度输出。
复杂映射、链接类型转换、动画、递归组和其他活动节点继续使用原烘焙路径。

`PS16-10/world-group-r3/result.json` 的合成回归通过。正负旋转与原 Cycles 对照的平均绝对误差约 0.00482，
测试同时确认输入图具有空间变化，平移和非均匀缩放会回退。`world-shed-match.log` 确认隔离副本识别了 HDR、强度和旋转。
首次测试发现 VECTOR 模式没有 Location socket，已修正并保留失败日志。尚未测量新实现的整场景预览收益。
未运行 Editor 或整场景计时，实际预览就绪收益尚未测量。
当前只修改仓库add-on，未覆盖AppData已安装的旧版本。后续原生验证应加载仓库版本，或受控同步后核验实际模块SHA256。

### The Shed 原生与节点组只读检查

`PS16-09/shed`使用仓库新模块的原生preview-only测试PASS，World累计18.766s，`world_cycles_exports=1`，未命中direct路径。
只读加载该测试的disposable副本，`world-inspection-groups.json`确认实际World `goegap` 顶层Surface接Group.001。
组内活动链是Texture Coordinate.Generated → Mapping(Vector) → Environment Texture(`goegap_1k.hdr`，1024x512 float Linear Rec.709)
→ Background → Group Output；Group Input控制Background Strength=8，以及经Combine XYZ控制Mapping Z rotation=-4.80000019。
另有未接入输出的Mix/Overlay节点，不影响当前活动链。它确实是单HDR加旋转/强度的组封装；当前保守匹配器拒绝GROUP，因此仍烘焙。
该检查未保存或修改原blend，进程退出；没有把未命中宣称为World直传性能收益。

后续若要覆盖该场景，需要显式解析组接口中的常量强度与Z旋转，匹配Generated/Mapping语义，并独立核验方向/旋转约定；
本轮测试只定位该缺口，不扩大匹配范围或忽略组节点。整体就绪118.921s不能归因于World快路径。

### 组封装修复后的原生命中验证

以上PS16-09为修复前历史。修复后支持有界活动链Group接口与常量强度、Generated/Mapping的纯Z旋转，
PS16-10正负旋转的非恒定图合成35项通过，world_sync.py源码SHA256为2085e54db12f5e34829eb78e6e92ddbb1590c160e19a394259bace8bddb3cf2d。
用户恢复构建/测试后，PS16-11原生实际加载相同仓库模块：world_direct_exports=1、world_cycles_exports=0。
World总区间18.766→0.252s，其中直接转换0.224s；不再执行该场景的12次Cycles渲染。
原生预览就绪118.921→93.892s，同时包含LiveLink懒BVH修复及glTF合入等变化，不能将整体差值只归于World。
源/依赖不变、配置恢复、进程退出0、D3D error0；保留原有84项纹理预览失败，未等待原图升级。
全场景HDR像素/光照视觉一致性未作独立捕获，本证据是路径实际命中、合成方向/强度对照和就绪观测，非全源视觉验收。
原生比较与模块/二进制hash见`F:/AiluEngine/TestArtifacts/PS16-11/comparison.json`；安装目录的旧add-on未被覆盖。

### 组封装修复后的原生命中验证

以上PS16-09为修复前历史。修复后支持有界活动链Group接口与常量强度、Generated/Mapping的纯Z旋转，
PS16-10正负旋转的非恒定图合成35项通过，world_sync.py源码SHA256为2085e54db12f5e34829eb78e6e92ddbb1590c160e19a394259bace8bddb3cf2d。
用户恢复构建/测试后，PS16-11原生实际加载相同仓库模块：world_direct_exports=1、world_cycles_exports=0。
World总区间18.766→0.252s，其中直接转换0.224s；不再执行该场景的12次Cycles渲染。
原生预览就绪118.921→93.892s，同时包含LiveLink懒BVH修复及glTF合入等变化，不能将整体差值只归于World。
源/依赖不变、配置恢复、进程退出0、D3D error0；保留原有84项纹理预览失败，未等待原图升级。
全场景HDR像素/光照视觉一致性未作独立捕获，本证据是路径实际命中、合成方向/强度对照和就绪观测，非全源视觉验收。
原生比较与模块/二进制hash见`F:/AiluEngine/TestArtifacts/PS16-11/comparison.json`；安装目录的旧add-on未被覆盖。

## 可迁移经验与源码

可明确解释的节点图可以转换为数学采样，减少通用渲染器的启动和文件往返成本。
识别应保守，节点图扩展时需要同步补充方向、色彩和分支测试。
关键实现位于 `Tools/Blender/ailu_live_link/world_sync.py`，验证脚本位于 `Test/BlenderWorldDirectSmoke.py`。
