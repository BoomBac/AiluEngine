# 静止相机插值的浮点幂等性与抓帧误差

## 问题与背景

Blender Link M3 的持久化 payload 对照和绑定检查通过，但同一近景的连续 GBuffer 像素不稳定，导致保存重开比较失败。
SceneView 已用 SnapTo 对齐，抓帧前也观察到连续32帧相同相机状态；这仍不能证明随后每一张图都使用了相同矩阵。

## 根因与分析

FirstPersonCameraController 每帧使用 `(1-t)*src+t*dst` 插值位置，权重随帧耗时改变。即使两个端点数值相同，两个乘法再加法
也不保证逐 bit 返回原值。例如 float32 的 `x=-0.9313333630561829`、`t=0.37123456597328186`，结果可偏移 `-5.96e-8`。
旋转 NLerp 也会再次归一化完全相等的端点。

在 RenderGraph 所选 pass 录制时复制相机值，并经同一个 readback 回调写入 capture manifest，补足实际帧关联。
修复前 replay01 的两对象 GBuffer 首对相机值/VP相同、像素完全相同；下一对出现位置/矩阵微漂，同时分别1509/196个全图像素变化超过1LSB。
这与源码机制和数值模拟一致。CPU recording snapshot 不是 GPU 常量独立读回，不以这项关联单独证明所有像素变化的原因。

## 修改机制

- 位置精确相等时不调用 Lerp。
- quaternion 在已有 hemisphere 对齐后，四分量精确相等时不调用 NLerp；不用 quaternion 的带容差相等比较。
- 仍每帧设置 rotation 并重算矩阵，保持镜头、投影和 viewport 变化生效。
- 非相等端点继续使用原运动插值公式；没有增加位置或角度 deadzone，也没有改变平滑参数。

## 性能与数值原理

静止端点上的插值没有业务意义，却会消耗算术/归一化并引入舍入变化。先识别已满足的不变量，可同时避免无用工作和误差传播。
像素采样依赖投影、三角形插值和纹理梯度，微小相机变化在纹理细节处可能变成多LSB差异；不能从世界空间位移很小推断像素也不变。
本次没有测量整帧CPU收益，不将跳过少量运算描述为已证实的性能提升。

## 工程权衡

精确相等保护 Snap 后静止状态，不尝试提前终止仍在收敛的运动。对不相等但很接近的目标，原有行为保留。
抓帧元数据是可选值；独立图没有 Camera 时写 null，后台不持有 Camera 或 frame-owned 引用。
不修改渲染算法、不关闭体积雾、不调整图像阈值或替换 golden。

## 效果与验证

- 整合 Debug build 通过；BlenderCameraSmoke 使用 Blender 5.0.1 独立生成的36组投影参考通过，最大投影误差0.000732422px。
- 新增两组现实位置、各2048个变化权重的静止 position/rotation/VP 检查，并验证 antipodal 等价旋转和正常运动。
- 修复后 visual02 的两对象 GBuffer 三连续帧均保持相同 recording position/VP 和相同像素。
- visual02/fresh reopen02 原26项严格近景检查全部通过。共同内部螺丝239591px的 GBuffer/Final 差均为0；木板477016px的
  GBuffer差为0，Final最大差1LSB，与原方法实测baseline噪声相等。精确资产对照14项通过，22份TextureArtifact payload保持不变。
- 背景仍有小幅时变噪声，不能把整张PNG hash不同当成材质失败。默认体积雾的逐帧blue-noise是源码候选，未做开关因果实验，未认定唯一原因。

证据根：`F:/AiluEngine/TestArtifacts/blp3-resume-20261213/`，包括修复前失败、逐帧元数据、数值参考、`strict-visible-fixed-camera.json`。
这是该固定双对象fixture的数值/图像验收，不是完整 The Shed 或人工实时视觉验收。

## 可迁移经验

1. 数值函数的数学恒等式不自动等于浮点实现的幂等性；静止状态和精确已完成状态值得单独验证。
2. 时间相关的图像问题需要把数据绑定到实际生产帧；抓帧前轮询稳定不能代替逐帧证据。
3. 从最小源码机制、数值复现、实际帧关联再到修复后同条件回归逐级建立结论，不以payload一致或少数截图替代时序验证。

## 源码索引

- `Editor/Src/Common/CameraControllers.cpp`：FirstPersonCameraController::Interpolate。
- `Test/BlenderCameraSmoke.cpp`、`Test/BlenderCameraReference.py`：幂等性、运动与独立Blender投影参考。
- `Engine/Src/Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.cpp`：所选 pass 的相机值复制。
- `Engine/Src/Render/ImageCapture/ImageCaptureService.cpp`：同readback的可选逐帧元数据与manifest。
- `Test/BlenderLinkValidation/m3_analyze_camera_frames.py`、`m3_compare_visible.py`：关联诊断及未改阈值的严格比较。
