# Cloud Coverage: SceneView Paint

**Environment → Cloud Coverage**：`Blank (Paint)` 从空白开始，`Coverage Texture` 用线性 RGBA8 的 R 通道作为输入。NOAA 应以线性纹理导入；Remap 只调整采样后的值，不改源 PNG。Origin X/Z 是地图最小角，Map Size 是覆盖米数。不环绕。Inspector 的 **Reset Overrides** 只清除手绘层，可撤销。

**SceneView → Coverage Paint**：从 Inspector 选择一个已启用的 Region，点视口左上角进入绘制模式。它与区域框和晶格互斥。左键把鼠标投到该区域固定的云底 XZ 平面；投影接近平行时请抬高相机或点 **Top / Return**。顶视使用俯视的透视相机，让实时体积云仍能显示。重新点击返回原机位。

- **Add Clouds** 把覆盖率拉向 1；**Cut Hole** 拉向 0；**Restore Source** 擦除覆盖权重，不把底图画成 0。
- **Radius (m)** 输入后回车，**Strength / Falloff** 控制笔触。视口提示实际半径和每 texel 的世界尺寸；最小半径为一格。
- **Map Preview** 是同视口的只读缩略图：**Raw Source** 不经过 Remap，**Composite (No Wind)** 显示静止底图与手绘合成，**Paint Overrides** 青色加云/红色开孔。开启风场时，实际合成以 **Off (Live Clouds)** 下的云与云影为准。缩略图不参与绘制。
- 按住拖动实时预览；释放只提交一条 Undo；Esc、失去捕获或切换目标取消草稿。不改云型、厚度或原始资源。

覆盖率纹理是 **Environment 共享**的：写入范围被当前 Region 的 XZ 椭圆裁剪，同一世界位置上重叠的 Region 仍会使用同一份值。遮罩为 64×64 的 target/weight；场景格式没有变化。启用 Advect Coverage With Wind 时，128×128 底图随风走，64×64 手绘系数固定在世界 XZ。

拖动草稿只通过视口与渲染之间的临时接口传递，不存入 Environment 组件或场景。风场开启时沿用原始覆盖率烘焙，只更新独立的笔刷纹理。GPU 上传完成后才发布新的覆盖率纹理组合；等待期间云和云影继续使用上一组就绪纹理。

## 验证

`Test/CloudCoveragePaintSmoke.cpp` 覆盖三种笔刷、区域裁剪、强度和原有序列化/风场混合语义。原生 NOAA 对照固定场景和机位，对比未绘制、拖动中的草稿及释放后；检查云和太阳图集有响应、两种视角同一点、撤销重做、取消及源 PNG 不变。
