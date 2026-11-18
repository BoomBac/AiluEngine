# Surfel GI 算法原理详解、数学推导、伪码演示与 AI 验收指南

> **文档定位**：本文档的核心目的是**向你透彻解释世界空间 Surfel 全局光照（World-Space Surfel GI）的每一个算法环节**——从辐射度量学与渲染方程出发，推导每一步为什么这样设计、公式里的每个系数有什么几何与物理意义，并附上极简、可读的伪代码。文档最后提供一份**面向 AI 的分阶段验收指南**，确保你在把任何子模块交给 AI 实现时，都能牢牢掌握主动权。

---

## 目录

1. [第一性原理：为什么用 Surfel 做 GI？数学本质是什么？](#1-第一性原理为什么用-surfel-做-gi数学本质是什么)
2. [算法全景流水线：一帧内的 6 个核心步骤](#2-算法全景流水线一帧内的-6-个核心步骤)
3. [Step 1：透视等立体角半径与多级联空间网格（Cascaded Grid）](#3-step-1透视等立体角半径与多级联空间网格cascaded-grid)
4. [Step 2：GPU 对象池管理与 Surfel 生命周期维护（Pool & Maintenance）](#4-step-2gpu-对象池管理与-surfel-生命周期维护pool--maintenance)
5. [Step 3：基于前缀和的稀疏空间网格构建（Prefix-Sum Grid Build）](#5-step-3基于前缀和的稀疏空间网格构建prefix-sum-grid-build)
6. [Step 4：屏幕空间覆盖度评估与分块蓝噪声生成（Coverage & Tile Spawning）](#6-step-4屏幕空间覆盖度评估与分块蓝噪声生成coverage--tile-spawning)
7. [Step 5：蒙特卡洛光线追踪、多次反弹闭环与时域滤波（Ray Tracing & EMA）](#7-step-5蒙特卡洛光线追踪多次反弹闭环与时域滤波ray-tracing--ema)
8. [Step 6：屏幕空间核回归插值与抗漏光可见性（Gather & Visibility）](#8-step-6屏幕空间核回归插值与抗漏光可见性gather--visibility)
9. [复盘诊断：为什么工程里之前的 AI 实现效果不好且失控？](#9-复盘诊断为什么工程里之前的-ai-实现效果不好且失控)
10. [掌控 AI：分阶段量化验收指南与防作弊红线（AI Acceptance Guide）](#10-掌控-ai分阶段量化验收指南与防作弊红线ai-acceptance-guide)

---

## 1. 第一性原理：为什么用 Surfel 做 GI？数学本质是什么？

### 1.1 实时 GI 的核心矛盾与 Surfel 的定位

实时全局光照要计算场景中每个可见像素接收到的间接光。如果直接在屏幕的每个像素（例如 $1920 \times 1080 \approx 207$ 万个点）上发射光线追踪半球积分：
- **算力不够**：每像素 1 条光线（1 SPP）就已经有 200 万条射线，且噪声极大，必须依赖极其沉重的屏幕空间降噪器（SVGF / ReBLUR）；
- **视角受限**：屏幕空间缓存一旦相机转动，新露出的区域历史全部失效；
- **体积探针（DDGI）的局限**：在空中均匀摆放 3D 球面探针网格，会有大量探针浪费在空气或插在墙体内部，且空间分辨率受限于固定体素间距（容易漏光或丢失接触细节）。

**Surfel（Surface Element，表面元）的核心直觉**：
既然漫反射间接光只发生在**几何体表面**上，且在平坦表面上变化相当平缓（低频），我们为什么不在**世界空间的物体表面上**按需贴上一层“小圆盘（Surfel）”？
- 每个 Surfel $s$ 就是一个切平面小圆盘，由**世界坐标 $\mathbf{p}_s$、单位法线 $\mathbf{n}_s$、半径 $r_s$** 定义；
- 我们只在这些稀疏的圆盘中心（通常全场景只需 $1\sim 5$ 万个活跃点）发射光线并跨帧累积辐射度；
- 渲染屏幕像素时，每个像素只需找身边最近的几个共面 Surfel 做平滑插值即可！

### 1.2 渲染方程的漫反射解耦推导（为什么 Surfel 存的是 Irradiance $E$？）

对于非自发光表面点 $\mathbf{x}$（法线为 $\mathbf{n}$），沿观察方向 $\boldsymbol{\omega}_o$ 的反射辐射度（Outgoing Radiance）由半球渲染方程给出：

$$L_o(\mathbf{x}, \boldsymbol{\omega}_o) = \int_{\Omega^+(\mathbf{n})} f_r(\mathbf{x}, \boldsymbol{\omega}_i, \boldsymbol{\omega}_o) \, L_i(\mathbf{x}, \boldsymbol{\omega}_i) \, (\mathbf{n} \cdot \boldsymbol{\omega}_i) \, \mathrm{d}\omega_i$$

对于漫反射（Lambertian Diffuse）分量，双向反射分布函数 $f_r$ 与方向无关，仅取决于表面反照率（Albedo $\rho(\mathbf{x}) \in [0, 1]^3$）：

$$f_{r,\text{diffuse}}(\mathbf{x}) = \frac{\rho(\mathbf{x})}{\pi}$$

因为 $\frac{\rho(\mathbf{x})}{\pi}$ 与入射方向 $\boldsymbol{\omega}_i$ 无关，可以直接提到积分号外面：

$$L_{o,\text{diffuse}}(\mathbf{x}) = \frac{\rho(\mathbf{x})}{\pi} \underbrace{\int_{\Omega^+(\mathbf{n})} L_i(\mathbf{x}, \boldsymbol{\omega}_i) \, (\mathbf{n} \cdot \boldsymbol{\omega}_i) \, \mathrm{d}\omega_i}_{\text{漫反射入射辐照度 (Irradiance) } E(\mathbf{x}, \mathbf{n})}$$

> **关键设计结论**：
> 1. **Surfel 缓存的物理量必须是入射辐照度 $E(\mathbf{x}, \mathbf{n})$（单位：$\text{W}/\text{m}^2$），绝不能把表面自身的颜色 $\rho(\mathbf{x})$ 乘进去！**
> 2. 为什么？因为同一面墙上可能贴着高频的砖缝纹理（$\rho(\mathbf{x})$ 逐像素剧烈变化），但照射到这面墙上的环境间接光 $E(\mathbf{x}, \mathbf{n})$ 是非常平滑的。将两者解耦后，即使 Surfel 半径有十几个像素大，最后在屏幕空间乘上 GBuffer 的逐像素 $\frac{\rho_{\text{pixel}}}{\pi}$，依然能保留完美的高频材质纹理细节！

### 1.3 余弦重要性采样（Cosine-Weighted Sampling）与 $\pi$ 因子的约化

为了在 Surfel 中心 $(\mathbf{p}_s, \mathbf{n}_s)$ 用蒙特卡洛方法计算半球积分：

$$E(\mathbf{p}_s, \mathbf{n}_s) = \int_{\Omega^+(\mathbf{n}_s)} L_i(\mathbf{p}_s, \boldsymbol{\omega}_i) \cos\theta_i \, \mathrm{d}\omega_i$$

如果我们在半球上按**余弦概率密度分布**生成随机光线方向 $\boldsymbol{\omega}_k$：

$$p(\boldsymbol{\omega}_k) = \frac{\cos\theta_k}{\pi} = \frac{\mathbf{n}_s \cdot \boldsymbol{\omega}_k}{\pi}$$

代入蒙特卡洛估计器 $\hat{E} = \frac{1}{K} \sum_{k=1}^K \frac{f(\boldsymbol{\omega}_k)}{p(\boldsymbol{\omega}_k)}$，分子分母中的 $\cos\theta_k$ 完美约掉：

$$\hat{E}(\mathbf{p}_s, \mathbf{n}_s) = \frac{1}{K} \sum_{k=1}^K \frac{L_i(\mathbf{p}_s, \boldsymbol{\omega}_k) \cos\theta_k}{\cos\theta_k / \pi} = \frac{\pi}{K} \sum_{k=1}^K L_i(\mathbf{p}_s, \boldsymbol{\omega}_k)$$

**工程上必须统一的 $\pi$ 契约（最容易出错的地方）**：
- **若 Surfel 存储真实的物理辐照度 $E$**：光线追踪阶段每条样本必须乘以 $\pi$（即 `sample_E = incoming_radiance * PI`），而屏幕空间 `DeferredLighting` 合成漫反射辐射度时必须除以 $\pi$（即 `diffuse_Lo = (albedo / PI) * E`）。
- 可以看到，一乘一除刚好抵消：
  $$L_{o,\text{diffuse}} = \frac{\rho}{\pi} \cdot E = \rho \cdot \left(\frac{1}{K} \sum_{k=1}^K L_i(\mathbf{p}_s, \boldsymbol{\omega}_k)\right)$$
- 只要全管线严格遵守**“存 $E$ 乘 $\pi$，用 $E$ 除 $\pi$”**（当前 AiluEngine 的 `surfel_lighting.hlsl` 与 `deferred_lighting.hlsl` 正是这一约定），能量就绝对不会多乘或少除一个 $\pi$（$3.14$ 倍亮度偏差）。

---

## 2. 算法全景流水线：一帧内的 6 个核心步骤

在 GBuffer 光栅化完成后、延迟光照（Deferred Lighting）执行前，Surfel GI 按以下 6 个顺序相连的步骤运作：

```mermaid
flowchart TD
    GBuf["GBuffer 输入<br/>(Depth + World Normal)"] --> S1
    subgraph Placement["阶段 A：空间分布与网格构建 (SurfelPlacementPass)"]
        S1["Step 1: 计算多级联网格参数<br/>(Cascaded Grid Snapping)"]
        S2["Step 2: 存量 Surfel 维护与回收<br/>(Maintenance: 越界回收 / 半径自适应)"]
        S3["Step 3: 构建空间哈希/级联网格<br/>(Count -> Prefix Sum -> Fill)"]
        S4["Step 4: 屏幕 Coverage 评估与 Tile 生成<br/>(16x16 Tile 选最低覆盖点 -> 防冲突入池)"]
        S1 --> S2 --> S3 --> S4
    end
    subgraph Lighting["阶段 B：辐射度采样与累积 (SurfelLightingPass)"]
        S5["Step 5: 活跃 Surfel 光线追踪与时域滤波<br/>(Cosine Ray Query + NEE + Multi-bounce + EMA)"]
    end
    subgraph Gather["阶段 C：屏幕空间插值重建 (SurfelGather + Deferred)"]
        S6["Step 6: 屏幕像素 Gather 插值与抗漏光<br/>(查邻域 Cell -> 径向/法线/共面/可见性加权归一化)"]
    end
    S4 --> S5 --> S6 --> Out["输出 _SurfelIrradianceTexture<br/>合成至最终画面"]
```

下面我们从数学原理和伪代码逐一拆解这 6 步。

---

## 3. Step 1：透视等立体角半径与多级联空间网格（Cascaded Grid）

### 3.1 为什么 Surfel 半径必须随相机距离线性增长？

假设相机垂直视场角为 $\text{FOV}_y$，屏幕像素高度为 $H$。在距离相机深度为 $d = \|\mathbf{p} - \mathbf{p}_{\text{cam}}\|$ 的位置，屏幕上 $1$ 个像素对应的世界空间高度（World Units per Pixel）为：

$$s_{\text{pixel}}(d) = \frac{2 \, d \, \tan(\text{FOV}_y / 2)}{H}$$

如果我们希望无论物体离相机多远，每个 Surfel 圆盘投影到屏幕上都恒定具有约 $R_{\text{pix}}$ 个像素的半径（例如 $R_{\text{pix}} = 8\text{ px}$，即每个圆盘覆盖约 $16\times 16$ 像素块），那么该位置期望的世界空间半径 $r_{\text{raw}}$ 就是：

$$r_{\text{raw}}(\mathbf{p}) = s_{\text{pixel}}(\|\mathbf{p} - \mathbf{p}_{\text{cam}}\|) \cdot R_{\text{pix}} = \frac{2 \, \|\mathbf{p} - \mathbf{p}_{\text{cam}}\| \, \tan(\text{FOV}_y / 2)}{H} \cdot R_{\text{pix}}$$

**物理意义**：
- 离相机 $1\text{ m}$ 处的桌面：Surfel 半径约 $1.5\text{ cm}$，能捕捉书本夹缝里的精细间接阴影；
- 离相机 $50\text{ m}$ 处的远山/建筑：Surfel 半径约 $0.75\text{ m}$，用很少的点就能铺满远景，避免远处生成几百万个微型圆盘撑爆显存。

### 3.2 多级联均匀网格（Cascaded Uniform Grid）数学模型

既然近处圆盘半径是厘米级，远处是米级，我们无法用单一分辨率的均匀网格来索引它们。因此围绕相机建立 $L$ 级同心嵌套的 3D 均匀网格（通常 $L = 5$，每级分辨率 $M \times M \times M = 64^3$）：

1. **第 $l$ 级（$l \in \{0, 1, \dots, L-1\}$）的格子边长（Cell Size）**：
   $$c_l = c_0 \cdot 2^l \quad (\text{例如 } c_0 = 0.125\text{ m，则 } c_0\sim c_4 \text{ 依次为 } 0.125, 0.25, 0.5, 1.0, 2.0\text{ m})$$
2. **第 $l$ 级覆盖的世界空间总边长**：
   $$W_l = M \cdot c_l \quad (\text{当 } M=64 \text{ 时，} L_0 \text{ 覆盖 } 8\text{ m}^3\text{，} L_4 \text{ 覆盖 } 128\text{ m}^3)$$
3. **网格原点对齐（Grid Snapping —— 极其重要！）**：
   如果网格原点直接等于 $\mathbf{p}_{\text{cam}} - \frac{W_l}{2}$，那么相机每微动 $0.1\text{ mm}$，所有格子的分界线都在世界空间滑动，导致边界上的 Surfel 在相邻格子间疯狂跳变闪烁。  
   因此必须将网格中心**向下取整对齐到当前级联格子边长 $c_l$ 的整数倍**：
   $$\mathbf{center}_l = \left\lfloor \frac{\mathbf{p}_{\text{cam}}}{c_l} \right\rfloor \cdot c_l, \qquad \mathbf{min}_l = \mathbf{center}_l - \frac{1}{2} M c_l$$
4. **级联选择与半径钳制规则**：
   给定世界点 $\mathbf{p}$ 和期望半径 $r_{\text{raw}}(\mathbf{p})$，从 $l = 0$ 到 $L-1$ 寻找**第一个**同时满足以下两个条件的级联 $l$：
   - 点 $\mathbf{p}$ 落在第 $l$ 级网格包围盒内：$\mathbf{p} \in [\mathbf{min}_l, \mathbf{min}_l + M c_l)^3$；
   - 期望半径不超过格子边长的 $0.7$ 倍：$r_{\text{raw}}(\mathbf{p}) \le 0.7 \, c_l$。
   选定级联 $l$ 后，将实际半径钳制在 $[0.2 c_l, 0.7 c_l]$ 之间。

> **为什么要强制规定 $r_s \le 0.7 c_l$？**  
> 因为在三维网格中，只要一个球的半径 $r_s < c_l$，它最多只能与自身所在格子及其周围 $3 \times 3 \times 3 = 27$ 个相邻格子相交！如果允许 $r_s = 5 c_l$，一个大 Surfel 就会横跨上千个小格子，查询时无论如何都会漏查并切出硬边。

### 3.3 Step 1 伪代码演示

```python
# CPU / Shader 通用：计算第 level 级网格的原点与格子大小
def compute_grid_info(camera_pos: float3, level: int, grid_res: int, base_cell_size: float):
    cell_size = base_cell_size * (2 ** level)
    snapped_center = floor(camera_pos / cell_size) * cell_size
    world_extent = cell_size * float(grid_res)
    grid_min = snapped_center - 0.5 * world_extent
    return GridInfo(min=grid_min, cell_size=cell_size)

# 计算世界空间点 p 的期望级联与半径
def select_cascade_and_radius(world_pos: float3, camera_pos: float3, tan_half_fov: float, screen_h: float):
    dist = max(length(world_pos - camera_pos), 0.001)
    raw_radius = (2.0 * dist * tan_half_fov / screen_h) * TARGET_PIXEL_RADIUS

    for level in range(0, CASCADE_COUNT):
        info = compute_grid_info(camera_pos, level, GRID_RES, BASE_CELL_SIZE)
        cell_coord = floor((world_pos - info.min) / info.cell_size)
        in_bounds = all(0 <= cell_coord) and all(cell_coord < GRID_RES)

        # 找到第一个既能包住该点、又能容纳其半径的最小级联
        if in_bounds and (raw_radius <= 0.7 * info.cell_size or level == CASCADE_COUNT - 1):
            clamped_radius = clamp(raw_radius, 0.2 * info.cell_size, 0.7 * info.cell_size)
            return True, level, clamped_radius

    return False, 0, 0.0  # 超出最大级联范围（极远景），不生成 Surfel
```

---

## 4. Step 2：GPU 对象池管理与 Surfel 生命周期维护（Pool & Maintenance）

### 4.1 GPU 无锁对象池（HighWatermark + FreeList）

Surfel 是持久化的世界空间粒子，每帧有旧点死亡、新点出生。为了不在 CPU 和 GPU 之间每帧来回拷贝内存，分配器完全运行在 GPU 上：
- **`SurfelPool[MaxCount]`**：定长数组（如 `262144`）。
- **`HighWatermark`（高水位线）**：记录当前已经开辟到的最大槽位下标。初始为 `0`。
- **`FreeList[MaxCount]` + `FreeCount`**：一个先入后出（LIFO）的空闲槽位栈。当某个 Surfel 被回收时，把它的下标压入 `FreeList`；当需要分配新 Surfel 时，优先从 `FreeList` 弹出槽位，只有当 `FreeCount == 0` 时才原子递增 `HighWatermark`。
- **`ActiveSurfelIndices[MaxCount]` + `ActiveCount`**：紧凑存放所有当前存活的 Surfel 下标，供后续的光线追踪阶段直接按 `0 .. ActiveCount-1` 索引。

### 4.2 存量 Surfel 维护（Maintenance）的三个核心动作

每帧开始时，对池中所有存活的 Surfel 执行一次维护检查：
1. **越界淘汰（Out-of-Bounds Recycle）**：
   相机移动后，如果某个旧 Surfel 已经跑出了最高级联（$L-1$）的网格边界，立即将其标记为无效并压入 `FreeList`。
2. **相机走近时的细化（Zoom-In Refinement）**：
   当相机向一面墙走近时，墙上原有的粗大 Surfel（例如半径 $0.5\text{ m}$）高于当前距离下的期望半径 $r_{\text{desired}}$（例如 $0.15\text{ m}$）。如果放任不管，近看时 GI 分辨率会极其粗糙。  
   因此将 `surfel.radius` 向 `desired_radius` 平滑缩小（例如 `radius = max(desired_radius, radius * 0.95)`），并在缩小到下一级网格上限（$0.7 c_{\text{new}}$）后将其 `cascade_level` 移入更细的级联。半径缩小后留出的表面空隙，会在随后的 Step 4 中自然长出新的小 Surfel。
3. **相机拉远时的重叠清理（Zoom-Out / Overlap Recycle）**：
   当相机远离或级联迁移后，同一小块表面上可能挤着过多密集的旧 Surfel。如果一个 Surfel 发现同级联邻域内存在另一个采样更成熟（`sample_count` 更高，或者下标更小以打破平局）且与自己严重重叠的 Surfel，则主动回收自己，释放池容量。

### 4.3 Step 2 伪代码演示

```python
# GPU 无锁分配一个 Surfel 槽位
def allocate_surfel_slot() -> (bool, uint):
    # 1. 优先从 FreeList 栈顶弹出已回收的槽位
    old_free = atomic_sub_saturate(State.free_count, 1)
    if old_free > 0:
        return True, FreeList[old_free - 1]

    # 2. FreeList 为空时，推高 HighWatermark
    slot = atomic_add(State.high_watermark, 1)
    if slot < MAX_SURFEL_COUNT:
        return True, slot

    return False, 0  # 池已满

# GPU 回收一个 Surfel 槽位
def recycle_surfel_slot(surfel_idx: uint):
    SurfelPool[surfel_idx].flags &= ~FLAG_VALID
    free_pos = atomic_add(State.free_count, 1)
    FreeList[free_pos] = surfel_idx
    atomic_sub(State.active_count, 1)

# Maintenance Kernel（每个线程处理一个槽位）
def SurfelMaintenanceCS(surfel_idx: uint):
    surfel = SurfelPool[surfel_idx]
    if not (surfel.flags & FLAG_VALID):
        return

    in_grid, desired_cascade, desired_radius = select_cascade_and_radius(surfel.position, ...)
    if not in_grid:
        recycle_surfel_slot(surfel_idx)
        return

    # 相机靠近时平滑缩小半径，保留已累积的光照历史；相机拉远时保持原半径不放大（避免模糊已收敛细节）
    if desired_radius < surfel.radius:
        surfel.radius = max(desired_radius, surfel.radius * 0.95)

    # 更新所属级联（确保当前半径不超过目标级联 cell_size 的 0.7 倍）
    while desired_cascade < surfel.cascade_level:
        if surfel.radius <= 0.7 * GridInfo[desired_cascade].cell_size:
            surfel.cascade_level = desired_cascade
            break
        desired_cascade += 1
    if desired_cascade > surfel.cascade_level:
        surfel.cascade_level = desired_cascade

    SurfelPool[surfel_idx] = surfel
```

---

## 5. Step 3：基于前缀和的稀疏空间网格构建（Prefix-Sum Grid Build）

### 5.1 为什么要用前缀和（Prefix Sum）构建网格？

在 Step 4（计算 Coverage）和 Step 6（屏幕 Gather）中，每个屏幕像素都需要快速找到“距离 $\mathbf{p}$ 在半径 $R$ 以内的所有 Surfel”。  
全网格共有 $5 \times 64^3 = 1,310,720$ 个 Cell。如果为每个 Cell 预分配固定长度的数组（比如每个 Cell 预留 64 个 uint），仅索引表就要消耗 $1.31\text{M} \times 64 \times 4\text{ B} \approx 335\text{ MB}$ 显存，而且绝大部分空气 Cell 是空的！

**压缩稀疏行（Compact Cell List via Prefix Sum）方案**：
只用两张极小的表：
1. `GridCells[1,310,720]`：每个 Cell 只存两个整数 `{ offset, count }`（共 $10\text{ MB}$）；
2. `GridIndices[MaxSurfelCount]`：一维紧凑数组（当插入中心点所在 Cell 时，长度仅需 `MaxSurfelCount`，共 $1\text{ MB}$！）。

构建过程分为经典的 **Count $\to$ Exclusive Prefix Sum $\to$ Fill** 三步：

```text
假设 4 个 Cell 的 Surfel 数量 (Count) 分别为：
CellCount:   [  2,    0,    3,    1  ]

经过前缀和 (Exclusive Prefix Sum) 计算每个 Cell 的起始偏移 (Offset)：
CellOffset:  [  0,    2,    2,    5  ]   (总元素数 = 6)

最后 Fill 阶段把各 Surfel 下标填入紧凑的一维数组 GridIndices[0..5]：
GridIndices: [ s4, s9 | (空) | s1, s7, s2 | s5 ]
               Cell 0   Cell 1    Cell 2    Cell 3
```

### 5.2 “中心点单格插入” vs “27 邻域多格插入”

这里有一个非常关键的工程选择：
- **方案 A（中心点单格插入 —— 强烈推荐！）**：
  每个 Surfel 只插入它圆心 $\mathbf{p}_s$ 所在的 **1 个** Cell。构建极快，`GridIndices` 只需要 `1 × MaxSurfelCount` 大小。查询时（因为 $r_s \le 0.7 c_l$），只需遍历查询点周围的 $3 \times 3 \times 3 = 27$ 个相邻 Cell（而且由于 X 轴在内存中连续，每一行 3 个 X 格子只需要读头尾 `offset` 就能一次遍历完，实际只需 9 次循环！）。
- **方案 B（球盒重叠 27 格插入）**：
  在构建网格时把每个 Surfel 插入它球形包围盒碰到的所有相邻 Cell（最多 27 个），查询时只查 1 个 Cell。这会让构建阶段的原子操作膨胀最多 27 倍。

> **为什么之前的 AI 实现里同时存在 `_GridCells` 和 `_QueryGridCells` 两套网格？**  
> 因为最初 Phase 1 用了方案 B（给 Coverage 单格查），后来 Gather 半径扩大到 4~6 倍 Cell，方案 B 不够用了，AI 又另起炉灶加了一套方案 A 的 `_QueryGridCells`，却没把第一套删掉，导致每帧白白跑两遍前缀和、维护两套完全重复的网格！统一为**一套中心点插入网格**即可同时服务 Coverage、冲突检测和 Gather。

### 5.3 Step 3 伪代码演示

```python
# Pass 1: 清空网格
def SurfelGridClearCS(cell_idx: uint):
    GridCells[cell_idx].offset = 0
    GridCells[cell_idx].count = 0
    GridWriteCounters[cell_idx] = 0

# Pass 2: 统计每个 Cell 内的 Surfel 数量
def SurfelGridCountCS(surfel_idx: uint):
    surfel = SurfelPool[surfel_idx]
    if not (surfel.flags & FLAG_VALID):
        return
    cell_idx = world_pos_to_cell_index(surfel.position, surfel.cascade_level)
    if cell_idx != INVALID_CELL:
        atomic_add(GridCells[cell_idx].count, 1)

# Pass 3: 并行前缀和（Exclusive Scan），由 count 生成 offset
def SurfelGridPrefixSumCS():
    # 标准 Blelloch 扫描：GridCells[i].offset = sum_{k=0}^{i-1} GridCells[k].count
    parallel_exclusive_scan(in_counts=GridCells.count, out_offsets=GridCells.offset)

# Pass 4: 将 Surfel 下标填入紧凑数组 GridIndices
def SurfelGridFillCS(surfel_idx: uint):
    surfel = SurfelPool[surfel_idx]
    if not (surfel.flags & FLAG_VALID):
        return
    cell_idx = world_pos_to_cell_index(surfel.position, surfel.cascade_level)
    if cell_idx != INVALID_CELL:
        local_offset = atomic_add(GridWriteCounters[cell_idx], 1)
        global_offset = GridCells[cell_idx].offset + local_offset
        GridIndices[global_offset] = surfel_idx
```

---

## 6. Step 4：屏幕空间覆盖度评估与分块蓝噪声生成（Coverage & Tile Spawning）

### 6.1 覆盖度（Coverage）的切平面几何模型

怎么判断屏幕上某个像素位置 $\mathbf{p}_{\text{pix}}$（法线 $\mathbf{n}_{\text{pix}}$）是否已经被现有的 Surfel 覆盖好了？
对于邻域内的任意一个存活 Surfel $s = (\mathbf{p}_s, \mathbf{n}_s, r_s)$，我们不能只看欧氏距离 $\|\mathbf{p}_{\text{pix}} - \mathbf{p}_s\|$（那是一个球体），而要把位移向量 $\boldsymbol{\Delta} = \mathbf{p}_{\text{pix}} - \mathbf{p}_s$ 投影到 Surfel 的**切平面坐标系**上（这是一个扁平的圆盘/椭球）：

```text
              n_s (Surfel 法线)
               ↑
               |      * p_pix (像素世界坐标)
               |     /|
      d_perp   |    / |
   (法向偏离)   |   /  |
               |  /   |
      =========+======+=========  <-- Surfel 切平面圆盘 (半径 r_s)
              p_s   d_parallel (切平面内径向距离)
```

1. **法向距离（距离圆盘所在平面的垂直高度）**：
   $$d_{\perp} = |\boldsymbol{\Delta} \cdot \mathbf{n}_s|$$
2. **切向距离（在圆盘平面上的投影半径）**：
   由勾股定理：
   $$d_{\parallel} = \sqrt{\max\!\left(\|\boldsymbol{\Delta}\|^2 - d_{\perp}^2, \, 0\right)}$$
3. **三项几何权重相乘**：
   - **径向权重 $w_r$**：在圆盘中心为 $1$，到圆盘边缘 $d_{\parallel} = r_s$ 线性降为 $0$：
     $$w_r = \operatorname{saturate}\!\left(1 - \frac{d_{\parallel}}{r_s}\right)$$
   - **共面权重 $w_p$**：偏离切平面越远权重越低（防止台阶上下表面互相算作已覆盖）：
     $$w_p = \operatorname{saturate}\!\left(1 - \frac{d_{\perp}}{r_s}\right)$$
   - **法线权重 $w_n$**：要求像素法线与圆盘法线朝向一致（防止墙角垂直的两面墙互相算作已覆盖）：
     $$w_n = \operatorname{saturate}(\mathbf{n}_{\text{pix}} \cdot \mathbf{n}_s)$$

将该像素周围所有 Surfel 的贡献相加，即得到屏幕像素覆盖度 $C(\mathbf{p}_{\text{pix}})$：

$$C(\mathbf{p}_{\text{pix}}, \mathbf{n}_{\text{pix}}) = \sum_{s \in \mathcal{N}(\mathbf{p}_{\text{pix}})} w_r(s) \cdot w_p(s) \cdot w_n(s)$$

- 当 $C < T_{\text{spawn}}$（例如 $T_{\text{spawn}} = 0.2 \sim 0.5$）时，说明这个像素附近缺少同朝向的 Surfel，需要补充生成！

### 6.2 为什么要用 16×16 Tile 归约 + 蓝噪声抖动（Blue Noise）？

假设相机刚进入一个新房间，整面墙 $1000 \times 1000 = 100$ 万个像素的 Coverage 全都是 $0$。如果不加筛选地让所有 $C < T_{\text{spawn}}$ 的像素各自去生成 Surfel：
- 100 万个线程同时抢锁，瞬间塞满对象池；
- 相邻像素距离只有几毫米，生成的几千个半径 $10\text{ cm}$ 的圆盘完全重叠在一起！

**优雅的硬件级解法：16×16 屏幕块归约（Tile Reduction）**：
- 因为我们在 Step 1 设定了每个 Surfel 的目标屏幕半径 $R_{\text{pix}} \approx 8$ 像素（直径 $16$ 像素），所以在任何一个 $16 \times 16$ 像素的屏幕瓦片（Tile，正好对应一个 `[numthreads(16, 16, 1)]` 的 Compute Thread Group）内，**每一帧最多只需要生成 1 个 Surfel**！
- 在每个 $16 \times 16$ 线程组内部，256 个像素利用 `groupshared` 共享内存做一次树状归约（Parallel Reduction），选出**覆盖缺口最大（$T_{\text{spawn}} - C$ 最大）**的那 1 个像素作为该 Tile 的唯一代表（Candidate）。
- **为什么要加蓝噪声（Blue Noise）？**
  如果一面空白墙上 256 个像素的 Coverage 全都是 `0.0`，归约每次都会死板地选中每个 $16 \times 16$ 格子左上角的 `(0, 0)` 号像素，生成的 Surfel 在屏幕上就会排成机械的方格网阵列。加入随帧轮换的蓝噪声微扰：
  $$\text{Score}(\text{pix}) = \operatorname{saturate}\!\left(\frac{T_{\text{spawn}} - C}{T_{\text{spawn}}}\right) + \beta_{\text{noise}} \cdot \text{BlueNoise}(\text{pix} + \text{frame\_offset})$$
  就能让新长出的 Surfel 呈现自然的泊松盘（Poisson-disk）随机分布！

### 6.3 候选点冲突剔除与入池（Candidate Commit）

从全屏幕各个 $16 \times 16$ Tile 选出的候选点（例如 $1920 \times 1080$ 下最多有 $120 \times 68 = 8160$ 个候选点），在正式写入 `SurfelPool` 前还要过两道关：
1. **空间间距防冲突检查（Spacing Conflict Check）**：检查候选点周围是否已经有距离小于 `radius * spacing_scale` 且法线相近的存量 Surfel，或者同一帧相邻 Tile 生成的更高优先级候选点。
2. **每帧生成预算上限（`MaxSpawnPerFrame`，如 512）**：限制单帧最多入池的数量，保证帧率平稳，并且在候选点入池时，可以从身边已有的相邻 Surfel 插值拷贝一份初始 Irradiance（减少新点刚出生前几帧的黑斑闪烁）。

### 6.4 Step 4 伪代码演示

```python
# Kernel 1: 计算每个像素的 Coverage 并通过 16x16 线程组归约选出最多 1 个候选点
# [numthreads(16, 16, 1)]
def SurfelCoverageAndTileCandidateCS(dispatch_id: uint2, group_thread_id: uint2):
    local_idx = group_thread_id.y * 16 + group_thread_id.x
    depth = DepthTex[dispatch_id]

    if is_sky(depth):
        CoverageTex[dispatch_id] = INVALID_COVERAGE
        shared_score[local_idx] = 0.0
    else:
        world_pos = reconstruct_world_pos(dispatch_id, depth)
        world_nrm = unpack_normal(NormalTex[dispatch_id])
        in_grid, level, desired_r = select_cascade_and_radius(world_pos, ...)

        # 查询 3x3x3 邻域 Cell 累加覆盖度
        cov = 0.0
        for cell in get_neighbor_cells_3x3x3(world_pos, level):
            for i in range(cell.offset, cell.offset + cell.count):
                s = SurfelPool[GridIndices[i]]
                cov += compute_coverage_weight(world_pos, world_nrm, s)

        CoverageTex[dispatch_id] = cov

        # 若覆盖不足，计算带蓝噪声的竞争分数
        if in_grid and cov < SPAWN_COVERAGE_THRESHOLD:
            deficit = (SPAWN_COVERAGE_THRESHOLD - cov) / SPAWN_COVERAGE_THRESHOLD
            noise = sample_blue_noise(dispatch_id, FrameIndex) * BLUE_NOISE_STRENGTH
            shared_score[local_idx] = deficit + noise
            shared_pixel[local_idx] = dispatch_id
            shared_pos[local_idx]   = world_pos
            shared_nrm[local_idx]   = world_nrm
            shared_rad[local_idx]   = desired_r
            shared_lvl[local_idx]   = level
        else:
            shared_score[local_idx] = 0.0

    group_memory_barrier()

    # 256 -> 1 树状归约求最高分像素
    for stride in [128, 64, 32, 16, 8, 4, 2, 1]:
        if local_idx < stride and shared_score[local_idx + stride] > shared_score[local_idx]:
            copy_candidate(from=local_idx + stride, to=local_idx)
        group_memory_barrier()

    # 线程 0 将本 Tile 的胜出者写入候选缓冲
    if local_idx == 0 and shared_score[0] > 0.0:
        cand_idx = atomic_add(CandidateCount, 1)
        Candidates[cand_idx] = make_candidate(shared_pos[0], shared_nrm[0], shared_rad[0], shared_lvl[0])
```

---

## 7. Step 5：蒙特卡洛光线追踪、多次反弹闭环与时域滤波（Ray Tracing & EMA）

当 Surfel 稳定分布在几何体表面后，接下来就是为每个 Surfel 计算它的漫反射入射辐照度 $E(\mathbf{p}_s, \mathbf{n}_s)$。

### 7.1 光线预算调度（Scheduling）

假设场景里有 $N = 10,000$ 个活跃 Surfel，我们每帧的预算是更新 $B = 512$ 个 Surfel，每个 Surfel 发射 $K = 4$ 条光线（共 $2048$ 条主光线/帧）。如何挑选这 $512$ 个点？
- **切忌做复杂的全局排序**！只需要一个简单的**双路混排策略**：
  1. **刚出生的新点优先**：`sample_count == 0` 的新 Surfel 还没有任何光照数据，优先放入更新队列；
  2. **全局轮转游标（Round-Robin Cursor）**：维护一个跨帧递增的整数游标 `cursor = (cursor + B) % ActiveCount`，每帧顺序扫过 `ActiveSurfelIndices`，保证每一个存量 Surfel 每隔 $\lceil N / B \rceil$ 帧都必然被均匀更新一次，绝对不会饿死。

### 7.2 单条光线的辐射度求值（Direct NEE + Emissive + Sky + Multi-Bounce）

对于被选中的 Surfel $s$，从偏置起点 $\mathbf{o} = \mathbf{p}_s + \mathbf{n}_s \cdot \epsilon_{\text{bias}}$ 沿余弦重要性采样方向 $\boldsymbol{\omega}_k$ 发射一条最大距离为 $t_{\max}$ 的射线 `TraceClosest(ray, hit)`：

```text
                   ω_k (余弦采样光线)
                    ↗
                   /     命中表面 p_hit (法线 n_hit, 反照率 ρ_hit)
                  /     ┌───────────────────────────────┐
        n_s      /      │ 1. 自发光 L_e(p_hit)           │
         ↑      /       │ 2. 直接光阴影测试 E_direct(NEE) │
         |     /        │ 3. 查询上一帧 Surfel 场 E_prev  │
    =====o====          └───────────────────────────────┘
        p_s (当前更新的 Surfel)
```

分三种命中情况处理：
1. **命中背面（`hit.front_face == false`）**：
   说明光线从薄模型内部穿出或打到了单面几何体的背面，直接返回 $\mathbf{L}_i = \mathbf{0}$（防止从封闭几何体内部吸取外部光线造成漏光）。
2. **未命中任何几何体（Miss / 飞向天空）**：
   - **能量划分注意事项**：检查引擎的 `deferred_lighting.hlsl` 是如何处理天空环境光（IBL）的！
     - 在 AiluEngine 当前管线中，只要像素有漫反射 GI（`has_diffuse_gi == true`），`deferred_lighting.hlsl` 就**不再叠加默认的天空 IBL**（只在完全没有 GI 时才用 `EvaluateIBL` 兜底）。
     - 如果你让 `has_surfel_irradiance` 完全替代像素的漫反射环境光，那么光线 Miss 时**应当直接返回天空环境光辐射度 `EvaluateEnvironmentRadiance(ray.direction)`**！这样连室外半遮挡屋檐下的天空环境光遮蔽（Sky Occlusion）都能由 Surfel 光线一次性物理准确地算出来，根本不需要像之前代码那样在命中点再去额外打一条天空反射射线！
3. **命中几何体正面 $\mathbf{p}_{\text{hit}}$**：
   读取命中点材质的自发光 $\mathbf{L}_e$ 与漫反射反照率 $\boldsymbol{\rho}_{\text{hit}} = \text{Albedo} \cdot (1 - \text{Metallic})$，计算三部分出射辐射度之和：
   $$\mathbf{L}_i(\mathbf{p}_s, \boldsymbol{\omega}_k) = \mathbf{L}_e(\mathbf{p}_{\text{hit}}) + \frac{\boldsymbol{\rho}_{\text{hit}}}{\pi} \cdot \Big( \underbrace{\mathbf{E}_{\text{direct}}(\mathbf{p}_{\text{hit}}, \mathbf{n}_{\text{hit}})}_{\text{直接光 NEE}} + \underbrace{\mathbf{E}_{\text{surfel}}(\mathbf{p}_{\text{hit}}, \mathbf{n}_{\text{hit}})}_{\text{多次反弹闭环！}} \Big)$$
   - **直接光 $\mathbf{E}_{\text{direct}}$（Next Event Estimation）**：从场景光源列表中选一盏灯（如太阳平行光或局部点光/聚光灯），向光源投射一条阴影射线（`TraceAny`），若未被遮挡则计算直接光入射辐照度 $\mathbf{L}_{\text{light}} \cdot (\mathbf{n}_{\text{hit}} \cdot \mathbf{l})$。
   - **多次反弹闭环 $\mathbf{E}_{\text{surfel}}$（Infinite Multi-Bounce）**：
     直接在命中点 $(\mathbf{p}_{\text{hit}}, \mathbf{n}_{\text{hit}})$ 调用 Step 6 的网格查询函数，读取周围 Surfel 已经缓存的辐照度！
     - **为什么这能实现无限次反弹？** 第 1 帧 Surfel 场只有 1 次反弹光；第 2 帧光线打到墙面时读到了第 1 帧的 1 次反弹光，自动变成 2 次反弹；第 $k$ 帧自动包含 $k$ 次反弹！而且**不需要额外发射二级反弹射线**，也**不需要像之前 M6 那样建 4 个快照 Buffer 和复杂的负号控制变量**（只要自发光网格不重复进 NEE，或者只在 $E_{\text{direct}}$ 算解析光源、自发光走 BSDF 命中，就天然没有任何能量重叠！）。

### 7.3 时域滤波（Temporal Accumulation / 自适应 EMA）

当前帧为 Surfel $s$ 发射了 $K$ 条光线，得到单次更新估计值：

$$\hat{\mathbf{E}}_{\text{new}} = \frac{\pi}{K} \sum_{k=1}^K \mathbf{L}_i(\mathbf{p}_s, \boldsymbol{\omega}_k)$$

如何将 $\hat{\mathbf{E}}_{\text{new}}$ 与历史值 $\mathbf{E}_{\text{prev}}$ 混合？
采用**带最小响应下限的指数移动平均（Bounded EMA）**：

$$N_{\text{new}} = \min(N_{\text{prev}} + K, \, N_{\max}), \qquad \alpha = \frac{K}{N_{\text{new}}}, \qquad \mathbf{E}_{\text{curr}} = \operatorname{lerp}(\mathbf{E}_{\text{prev}}, \, \hat{\mathbf{E}}_{\text{new}}, \, \alpha)$$

**这个公式为什么既简单又强大？**
- **刚出生阶段（$N_{\text{prev}}$ 很小，比如 $0 \to 4 \to 8 \to 12$）**：$\alpha = 1, \frac{1}{2}, \frac{1}{3}\dots$，退化为严格无偏的蒙特卡洛算术平均，快速消除初始噪声；
- **稳定阶段（当 $N_{\text{new}}$ 达到上限 $N_{\max}$，例如 $N_{\max} = 128$ 或 $256$）**：每次更新权重恒定保持在 $\alpha_{\min} = \frac{K}{N_{\max}}$（例如 $\frac{4}{128} \approx 3.1\%$）。
- **当场景灯光或物体移动时**：因为 $\alpha$ 不会像 $\frac{1}{\infty}$ 那样衰减到 $0$，所有 Surfel 都会以时间常数 $\tau \approx \frac{N_{\max}}{K}$ 次更新自动平滑过渡到新光照状态！**根本不需要在 CPU 侧写几百行的 `SurfelLightingChanges` 去追踪 16 个 AABB 失效包围盒！**

### 7.4 Step 5 伪代码演示

```python
# 每个线程组 (8 个线程) 负责更新 1 个被调度的 Surfel
# [numthreads(8, 1, 1)]
def SurfelLightingUpdateCS(group_id: uint, lane: uint):
    surfel_idx = select_scheduled_surfel(group_id)
    surfel = SurfelPool[surfel_idx]
    lighting = SurfelLighting[surfel_idx]

    ray_sample_E = float3(0, 0, 0)
    if lane < RAYS_PER_SURFEL:
        # 1. 利用 R2 低差异序列 + 槽位扰动生成均匀随机对 xi
        sample_idx = lighting.sample_count + lane
        xi = r2_low_discrepancy_sequence(surfel_idx, sample_idx)

        # 2. 余弦重要性采样半球方向
        ray_dir = sample_cosine_hemisphere(surfel.normal, xi.x, xi.y)
        ray_origin = surfel.position + surfel.normal * max(0.001, surfel.radius * 0.02)

        hit = trace_closest_ray(ray_origin, ray_dir, t_min=0.001, t_max=MAX_RAY_DIST)
        incoming_L = float3(0, 0, 0)

        if not hit.valid:
            # 未命中几何体：若由 Surfel 统一负责漫反射天空光，则采样天空盒
            incoming_L = evaluate_sky_radiance(ray_dir)
        elif hit.is_front_face:
            surf = load_hit_surface(hit)
            mat  = load_material(surf.material_id)
            albedo = clamp(mat.albedo * (1.0 - mat.metallic), 0.0, 0.95) # 钳制 <=0.95 保证多次反弹绝对收敛

            # (a) 命中面自发光
            incoming_L += mat.emissive

            # (b) 命中面直接光 NEE (向光源打阴影射线)
            E_direct = evaluate_direct_light_nee(surf.pos, surf.normal, surfel_idx, sample_idx)

            # (c) 命中面多次反弹：查询上一帧 Surfel 场的 Irradiance
            E_prev_bounce = float3(0, 0, 0)
            if ENABLE_MULTI_BOUNCE:
                _, E_prev_bounce = query_surfel_field(surf.pos, surf.normal)

            incoming_L += (albedo / PI) * (E_direct + E_prev_bounce)

        # 余弦采样 PDF = cos(theta)/PI，约去 cos(theta) 后乘以 PI
        ray_sample_E = incoming_L * PI

    # Group 内部对 K 条光线求和取平均
    shared_E[lane] = ray_sample_E
    group_memory_barrier()

    if lane == 0:
        new_E = sum(shared_E[0 : RAYS_PER_SURFEL]) / float(RAYS_PER_SURFEL)

        # 带上限 N_max (例如 128) 的自适应 EMA 滤波
        eff_history = min(lighting.sample_count, MAX_HISTORY_SAMPLES - RAYS_PER_SURFEL)
        alpha = float(RAYS_PER_SURFEL) / float(eff_history + RAYS_PER_SURFEL)

        lighting.irradiance = lerp(lighting.irradiance, new_E, alpha) if lighting.sample_count > 0 else new_E
        lighting.sample_count += RAYS_PER_SURFEL
        lighting.last_update_frame = FrameIndex
        lighting.flags |= FLAG_LIGHTING_VALID
        SurfelLighting[surfel_idx] = lighting
```

---

## 8. Step 6：屏幕空间核回归插值与抗漏光可见性（Gather & Visibility）

### 8.1 为什么 Gather 必须用归一化核回归（Nadaraya-Watson Estimator）？

在 Step 4 计算 Coverage 时，我们把周围 Surfel 的权重直接加起来：$C(\mathbf{p}) = \sum_i w_i$。  
但在 Step 6 重建屏幕像素的辐照度 $\hat{\mathbf{E}}(\mathbf{p}, \mathbf{n})$ 时，**绝对不能直接用 $\sum_i w_i \mathbf{E}_i$**！因为表面上不同位置的 Surfel 疏密程度总是存在波动（有的像素周围有 3 个 Surfel，权重和为 $1.8$；有的像素周围有 1 个 Surfel，权重和为 $0.6$）。如果直接加权求和，Surfel 密的地方就会发亮，疏的地方就会发暗，整面墙全是明暗斑块！

因此必须使用**零阶核回归（Shepard / Nadaraya-Watson 归一化插值）**：

$$\hat{\mathbf{E}}(\mathbf{p}, \mathbf{n}) = \frac{\sum_{s \in \mathcal{N}(\mathbf{p})} w(\mathbf{p}, \mathbf{n}, s) \, \mathbf{E}_s}{\sum_{s \in \mathcal{N}(\mathbf{p})} w(\mathbf{p}, \mathbf{n}, s)}$$

**归一化插值的关键性质（常数再生性 Constant Reproduction）**：
只要一面墙上所有 Surfel 的辐照度都是同一个常数 $\mathbf{E}_0$，那么无论这些 Surfel 在墙面上怎么移动、怎么缩放半径、权重和是 $0.3$ 还是 $3.5$，分子分母约分后：

$$\hat{\mathbf{E}}(\mathbf{p}, \mathbf{n}) = \frac{\sum w_s \mathbf{E}_0}{\sum w_s} \equiv \mathbf{E}_0$$

**输出恒定等于 $\mathbf{E}_0$，连 $0.001\%$ 的明暗条纹都不会产生！**

### 8.2 Gather 权重核函数 $w(\mathbf{p}, \mathbf{n}, s)$ 的设计要素

为了使插值出的光照场在空间上处处平滑（无圆盘硬边）且不跨几何边界串色，单个 Surfel $s$ 对像素 $(\mathbf{p}, \mathbf{n})$ 的权重由四项乘积构成：

$$w(\mathbf{p}, \mathbf{n}, s) = w_{\text{radial}}(d) \cdot w_{\text{plane}}(d_{\perp}) \cdot w_{\text{normal}}(\mathbf{n}, \mathbf{n}_s) \cdot w_{\text{vis}}(\mathbf{p}, \mathbf{p}_s)$$

1. **$C^1$ 连续的径向平滑核 $w_{\text{radial}}(d)$**：
   设插值支持半径为 $R_s = \kappa \cdot r_s$（通常 $\kappa \in [1.5, 2.5]$，让相邻圆盘有充足重叠），归一化距离 $u = \operatorname{saturate}\!\left(1 - \frac{\|\mathbf{p} - \mathbf{p}_s\|}{R_s}\right)$。  
   不能用折线线性衰减（在 $u=0$ 处导数不连续，会在墙上看出圆圈边缘），而要用三次 Hermite 平滑曲线（Smoothstep）：
   $$w_{\text{radial}}(u) = u^2 (3 - 2u)$$
   它在中心 $(u=1)$ 和边界 $(u=0)$ 处的一阶导数均为 $0$，插值过渡极其丝滑。
2. **高斯共面惩罚核 $w_{\text{plane}}(d_{\perp})$**：
   利用点到切平面的垂直距离 $d_{\perp} = |(\mathbf{p} - \mathbf{p}_s) \cdot \mathbf{n}_s|$（同时也可对称检查 $|(\mathbf{p} - \mathbf{p}_s) \cdot \mathbf{n}|$），抑制不在同一平面上的 Surfel：
   $$w_{\text{plane}}(d_{\perp}) = \exp\!\left(-\frac{d_{\perp}^2}{2 \, (\sigma_p \, r_s)^2}\right), \quad (\text{典型值 } \sigma_p \approx 0.25 \sim 0.35)$$
3. **法线夹角核 $w_{\text{normal}}(\mathbf{n}, \mathbf{n}_s)$**：
   当 $\mathbf{n} \cdot \mathbf{n}_s \le 0.25$（夹角大于 $75^\circ$，如垂直墙角）时完全截断为 $0$：
   $$w_{\text{normal}} = \operatorname{saturate}\!\left(\frac{\mathbf{n} \cdot \mathbf{n}_s - 0.25}{0.75}\right)$$

### 8.3 薄墙漏光（Light Leaking）的成因与抗漏光方案

Look at the classic light-leaking geometry below:

```text
          亮房间 (Bright Room)        │ 薄墙 │       暗房间 (Dark Room)
                                      │      │
       (太阳直射) --->  * p_s ────────┼──────┼────> * p (暗室墙面像素)
                        n_s ↑         │      │       ↑ n
      ================================┴======┴================================
```

如上图所示：如果一堵薄墙（厚度 $10\text{ cm}$）垂直立在地面上，墙左侧亮房间地面上的 Surfel $\mathbf{p}_s$ 与墙右侧暗房间地面上的像素 $\mathbf{p}$：
- 它们都在同一水平地面上（共面距离 $d_{\perp} = 0 \implies w_{\text{plane}} = 1$）；
- 它们的法线都朝上（$\mathbf{n} \cdot \mathbf{n}_s = 1 \implies w_{\text{normal}} = 1$）；
- 它们的距离只有 $15\text{ cm}$，小于插值半径 $R_s = 25\text{ cm}$（$w_{\text{radial}} > 0$）。  
纯几何核无法知道它们中间立着一堵墙，于是亮房间的光就会穿过墙根漏进暗房间！

**三种实用的抗漏光可见性 $w_{\text{vis}}(\mathbf{p}, \mathbf{p}_s)$ 方案（由简到精）**：

| 方案 | 原理 | 优点 | 缺点 / 成本 |
| :--- | :--- | :--- | :--- |
| **方案 1：双端线段 `RayQuery` 遮挡测试（最直接准确）** | 对几何权重 $w > 0$ 的候选 Surfel（每像素最多测前 $4\sim 8$ 个），从 $\mathbf{p} + \mathbf{n}\epsilon$ 向 $\mathbf{p}_s + \mathbf{n}_s\epsilon$ 发射一条极短的 `TraceAny` 线段射线 | **物理上 100% 准确**，任何薄墙、立柱、缝隙都不会漏光，且无需额外显存 | 每像素有数条短距 RayQuery 开销（可在半分辨率 Gather 后双边上采样，开销立降 75%！） |
| **方案 2：Surfel 径向深度矩（Radial Depth Chebyshev，EA SEED 方案）** | 每个 Surfel 附带一个小八面体深度图（如 $6\times 6$），在 Step 5 打光线时顺便用 EMA 记录各个方向的平均命中距离 $\mu_t$ 与方差 $\sigma_t^2$；Gather 时用切比雪夫不等式估算遮挡概率 | Gather 阶段只需采样纹理，无需在屏幕像素上发射 RayQuery | 需要额外维护一张 Surfel Depth Atlas 纹理，且对极薄复杂几何体仍有切比雪夫软漏光 |
| **方案 3：法线锥偏折惩罚（无射线近似）** | 若连接向量 $\boldsymbol{\Delta} = \mathbf{p} - \mathbf{p}_s$ 上存在遮挡，通常伴随凹凸转折；但对上图纯平地面上的垂直隔断墙无效 | 零成本 | 无法解决共面隔断墙漏光 |

> **工程建议**：AiluEngine 已经具备现成的硬件 DXR Inline `RayQuery`（`SceneRayTracingProxy`）。你根本不需要像之前 AI 那样自己手写一套粗糙的二叉树 `SurfelVisibilityBounds`！在 `SurfelGatherCS` 中，直接按几何权重从大到小对前 $K$（例如 $K=4\sim 8$）个邻居调用现成的 `TraceAny` 测线段可见性，代码不到 15 行，效果干净彻底。

### 8.4 Step 6 伪代码演示

```python
# 屏幕空间 Gather：计算像素 (world_pos, world_nrm) 的漫反射辐照度
def sample_surfel_irradiance(world_pos: float3, world_nrm: float3) -> (bool, float3):
    in_grid, base_level, _ = select_cascade_and_radius(world_pos, ...)
    if not in_grid:
        return False, float3(0, 0, 0)

    # 收集邻域内几何权重显著的候选 Surfel（可查当前级联与上一级联以保证级联边界平滑）
    irradiance_sum = float3(0, 0, 0)
    weight_sum = 0.0

    for level in [base_level, min(base_level + 1, CASCADE_COUNT - 1)]:
        for cell in get_neighbor_cells_3x3x3(world_pos, level):
            for i in range(cell.offset, cell.offset + cell.count):
                s_idx = GridIndices[i]
                s = SurfelPool[s_idx]
                l = SurfelLighting[s_idx]
                if not (s.flags & FLAG_VALID) or not (l.flags & FLAG_LIGHTING_VALID):
                    continue

                delta = world_pos - s.position
                support_r = 2.0 * s.radius
                dist = length(delta)
                if dist >= support_r:
                    continue

                # 1. C1 径向权重 (Smoothstep)
                u = 1.0 - dist / support_r
                w_radial = u * u * (3.0 - 2.0 * u)

                # 2. 法线夹角权重
                w_normal = saturate((dot(world_nrm, s.normal) - 0.25) / 0.75)

                # 3. 共面距离权重
                d_perp = max(abs(dot(delta, s.normal)), abs(dot(delta, world_nrm)))
                sigma_p = max(0.3 * s.radius, 0.001)
                w_plane = exp(-0.5 * (d_perp * d_perp) / (sigma_p * sigma_p))

                w_geom = w_radial * w_normal * w_plane
                if w_geom <= 1e-4:
                    continue

                # 4. 短距线段可见性测试（防止穿墙漏光）
                if not is_segment_visible_rayquery(world_pos + world_nrm * 1e-3,
                                                   s.position + s.normal * 1e-3):
                    continue

                irradiance_sum += w_geom * l.irradiance
                weight_sum += w_geom

    if weight_sum <= 1e-5:
        return False, float3(0, 0, 0)

    # 归一化加权平均 + 边缘极低权重平滑淡出
    final_E = (irradiance_sum / weight_sum) * smoothstep(0.0, 0.05, weight_sum)
    return True, final_E
```

---

## 9. 复盘诊断：为什么工程里之前的 AI 实现效果不好且失控？

对照上面清晰的标准算法，回看当前代码库（M0–M6）里的实现，你可以一眼看穿之前 AI 陷入的 **5 个典型工程泥潭**：

1. **为了刷过“相机往返同位 RMS 降低 50%”指标，把滤波半径强行拉大到 6 倍 Base Cell**：
   - 在 `surfel_query.hlsli:249` 中，AI 写了 `support_radius = support_scale * max(surfel._radius, 1.5f * _SurfelBaseCellSize)`，而 `support_scale` 在单次反弹下被设为 `4.0f`（Fallback 为 `5.0f`），相当于最小插值半径恒定高达 **$6.0 \sim 7.5$ 个 Base Cell（约 $0.75\text{ m} \sim 0.94\text{ m}$）**！
   - 后果：哪怕相机贴到物体跟前生成了半径 $2\text{ cm}$ 的精细 Surfel，Gather 时依然把方圆近 1 米内的所有 Surfel 糊成一团，导致近处间接阴影细节荡然无存。
2. **在未完全收敛的 Monte Carlo 样本上强行拟合二维切平面梯度（Tangent-Plane Covariance Fit）**：
   - 在 `surfel_query.hlsli:46-77` 中，AI 用邻域 Surfel 的一阶矩和二阶矩求 $2\times 2$ 协方差矩阵逆矩阵来外推线性梯度。
   - 当不同 Surfel 之间存在哪怕一点点 Monte Carlo 采样方差时，线性拟合就会把噪声当成真实的空间光照斜率进行外推放大，产生奇怪的亮暗条带；为了压住这种伪影，AI 又叠加上了 `effective_count` (4~6)、`conditioning` (0.01~0.15)、`leverage`、2 倍方差截断以及双边 Guide 滤波（`SelectSurfelGuide`），导致整套插值变成了一个极度非线性的黑盒。
3. **造了两套冗余网格 + 一套手写二叉树 BVH**：
   - 既有 27 格插入的 `_GridCells`，又有单格插入的 `_QueryGridCells`；
   - 明明已经有硬件 DXR / 软件 BVH 的 `TraceAny`，又在 `surfel_visibility_bounds.hlsl` 里重新造了一套只支持特定紧凑顶点布局的完全二叉树 AABB 层次结构，遇到不支持的顶点布局又退回射线测试，徒增大量代码与状态。
4. **把简单的 EMA 动态响应拆成了复杂的 CPU 失效域追踪 + 双轨历史**：
   - 原本只需限制 `history_count <= 128` 就能让所有点时刻具备动态响应能力；
   - 之前实现却让静态点无限累加（`1/N` 权重趋于 0，彻底失去响应能力），然后不得不在 CPU 侧写 `SurfelLightingChanges` 去猜测哪些物体/光源动了、生成 16 个 AABB 传给 GPU 把框内的点切成 `64-sample Responsive` 模式，导致框内和框外噪声水平断层，且阴影变化时还得全局回退。
5. **为了解决二次反弹中自发光网格的双重计数，引入了带符号的负值控制变量（Signed Control Variate）**：
   - 在 M6 中，因为自发光三角形既被当成解析光源做了 NEE，又在二次反弹查 Surfel 场时被算了一遍，AI 没有从源头隔离两者的职责，而是把“二阶 Surfel 场贡献减去 $\pi \times$ 一阶三角形 NEE 样本”存入 `SurfelSecondLightingData`（允许负数的 Irradiance！），最后合成时再 `max(E1 + E2, 0)`，并且为了迁就这套改动把单次和二次的查询半径改成了两套完全不同的常数（`4.0/5.0` vs `1.0/1.5`）。

---

## 10. 掌控 AI：分阶段量化验收指南与防作弊红线（AI Acceptance Guide）

当你清理完现有实现、准备让我（或其他 AI）按模块重新填写算法实现时，**请务必按以下 5 个独立阶段逐一放行**。每个阶段都有明确的**可视化自检手段**、**量化指标**和**防作弊红线**。

### 10.1 全局防 AI 作弊红线（任何阶段违反立即打回）

1. **禁止篡改滤波半径掩盖问题**：Gather 的查询支持半径必须严格与 `surfel._radius` 成正比（如 `2.0 * surfel._radius`），**严禁设置与 `surfel._radius` 无关的大尺度世界空间半径下限（Floor）**来把画面糊平。
2. **禁止增加冗余网格与冗余池**：全管线只允许存在 **1 套** Cascaded Grid（`_grid_cells` + `_grid_indices`）、**1 套** `SurfelPool` (48B) 和 **1 套** `SurfelLighting` (32B)。
3. **禁止先看 Gather 模糊图跳过圆盘直视图**：每一阶段必须先开启 `Debug Draw Surfels`（配合 `Opaque Debug Disks`）检查圆盘本身的分布或颜色是否正确，绝不允许用下游 Gather 的大范围插值掩盖上游圆盘的错误。
4. **禁止在 Shader 中硬编码场景坐标、曝光乘子或特定法线分支**。

---

### 10.2 分阶段验收清单

#### 阶段 1：空间网格构建与静态屏幕生成（Grid & Placement）
- **实现范围**：仅实现 `SurfelGridBuild`、`SurfelCoverageCS`、`SurfelCandidateGenerateCS`、`SurfelCandidateCommitCS`（暂不开启光线追踪，不对已生成点做缩放迁移）。
- **如何用 Debug 工具一眼验收**：
  1. 勾选 `Manual Spawn` + `Draw Screen Tile Grid` + `Debug Draw Surfels`（`Cascade / Status` 模式）：
     - 每点击一次 `Spawn Once` 按钮，观察每个 $16 \times 16$ 紫色方格内是否**最多只长出 1 个圆盘**，且不会突破 `Max Spawn Per Frame` 上限。
  2. 取消 `Manual Spawn` 让其自动运行 30 帧，切换到 `Debug Coverage` 视图：
     - 画面中所有可见不透明几何体表面应迅速从黑色变为**均匀的浅灰/白色（Coverage $\ge$ Threshold）**，没有长期无法填补的黑洞死角。
  3. 切换回 `Debug Draw Surfels` 观察圆盘几何：
     - 圆盘必须紧贴物体表面（法线与表面一致），由近及远呈现清晰的 L0（青）$\to$ L1（绿）$\to$ L2（黄）$\to$ L3（橙）$\to$ L4（紫）同心级联过渡。
- **量化验收标准**：
  - 静止相机下运行 60 帧后，`spawned_this_frame` 应降为 `0`（覆盖饱和后停止无意义生成）；
  - 屏幕有效像素中 `Coverage >= SpawnCoverageThreshold` 的比例 $\ge 95\%$。

#### 阶段 2：对象池维护、半径自适应与回收（Maintenance & Recycling）
- **实现范围**：加入 `SurfelMaintenanceCS`（越界回收、相机靠近时半径缩小与级联迁移、重叠淘汰）。
- **如何用 Debug 工具一眼验收**：
  1. 在场景中大幅度推拉、旋转相机（从远处拉近到墙面特写，再退回原位）；
  2. 观察 `Debug Draw Surfels`：靠近墙面时，原本粗大的黄/绿色圆盘应平滑缩小并切换为青色（L0），空隙处自然长出新青色圆盘；
  3. 观察控制台 Readback 日志中的 `active_count` 与 `free_count`。
- **量化验收标准**：
  - 相机在场景中连续漫游 1000 帧，`active_count` 稳定在合理水位（如 $5,000 \sim 30,000$），**绝不发生单调递增直至撞满 `MaxSurfelCount` 的槽位泄漏**；
  - `active_count + free_count == high_watermark` 恒成立（无槽位丢失）。

#### 阶段 3：单次反弹光线追踪与时域 EMA 收敛（1-Bounce Lighting & EMA）
- **实现范围**：实现 `SurfelLightingUpdateCS`（轮转调度 + 余弦半球采样 + 直接光 NEE + 天空光 + 带上限 $N_{\max}$ 的 EMA 滤波）。
- **如何用 Debug 工具一眼验收**：
  1. 开启 `Debug Draw Surfels` 并点击 Inspector 中的 **`Sample Count`** 按钮：
     - 观察所有圆盘颜色是否从深蓝均匀过渡到青、绿、黄、白（达到 256 次采样），不存在某些圆盘永远停留在深蓝色（饥饿）。
  2. 点击 **`Update Age`** 按钮：
     - 观察圆盘颜色是否呈均匀的周期性刷新，无大面积纯红死区。
  3. 点击 **`Irradiance`** 按钮（勾选 `Opaque Debug Disks`）：
     - 在每个圆盘上直接检查其照度颜色：朝向受光面的圆盘应呈现被照亮表面的反射色（如红墙旁的地面圆盘呈红色），背光死角平滑变暗，**不存在品红色（未初始化）圆盘残留**。
  4. **动态响应测试**：在 Editor 中直接拖动太阳光角度或开关点光源，观察圆盘上的 `Irradiance` 是否在 $1\sim 2$ 秒内平滑过渡到新的光照状态，无需任何手动 Reset。
- **量化验收标准**：
  - 关掉所有光源与天空后，圆盘 Irradiance 在 $\le 120$ 帧内衰减至 $< 1\%$；
  - 静态场景下连续帧之间圆盘的平均 Irradiance 相对波动 $< 2\%$。

#### 阶段 4：屏幕空间 Gather 插值与薄墙抗漏光（Screen-Space Gather & Visibility）
- **实现范围**：实现 `SurfelGatherCS`（$3\times 3\times 3$ 邻域查询 + $C^1$ 径向/法线/共面核归一化 + 短距线段 `RayQuery` 可见性）并接入 `DeferredLightingPass`。
- **如何用 Debug 工具一眼验收**：
  1. 关闭 `Debug Draw Surfels`，观察实际场景的间接光渲染结果（或在延迟着色中单独输出 `diffuse_irradiance`）；
  2. **平坦度测试**：观察平坦白墙，必须过渡均匀，**看不出单个圆盘的圆形边界或蜂窝状网格印记**；
  3. **墙角与接触阴影测试**：观察两面垂直墙交界处、柱子贴地处，应有清晰的间接接触暗部，没有被大半径模糊抹平；
  4. **薄墙漏光测试**：在一堵单层薄墙一侧放置强光源，另一侧处于全黑阴影中，观察暗侧墙根与地面。
- **量化验收标准**：
  - 常数场再生测试：若在 Shader 中将所有有效 Surfel 的 `_irradiance` 临时赋为固定常数 `float3(0.5, 0.5, 0.5)`，则全屏已覆盖平面上的 Gather 输出必须精确等于 `0.5`（误差 $< 10^{-5}$）；
  - 薄墙暗室一侧的漏光亮度 $< 10^{-4}$。

#### 阶段 5：多次反弹闭环（Multi-Bounce Feedback）
- **实现范围**：在 `SurfelLightingUpdateCS` 命中表面时查询上一帧的 Surfel 场 `E_prev_bounce`，乘上 `clamp(albedo, 0.0, 0.90) / PI` 计入入射辐射度。
- **如何用 Debug 工具一眼验收**：
  1. 在 Cornell Box 或封闭房间场景中切换 `_two_bounce`（Multi-bounce）开关；
  2. 开启后，原本一次反弹照不到的天花板或二级背光面被柔和照亮，色彩渗透（Color Bleeding）饱和度自然提升；
  3. 将房间所有墙面材质改为高反照率纯白（`Albedo = 0.95`），连续运行 1000 帧观察是否出现亮度失控过曝或闪烁。
- **量化验收标准**：
  - 连续运行 1000 帧无任何 `NaN` / `Inf` 像素；
  - 闭腔体平均亮度在 120 帧后进入稳态平台，第 200 帧至第 1000 帧的均值漂移 $< 2\%$；
  - 理论能量上界校验：多次反弹总能量与单次反弹能量之比不超过几何级数理论上限 $\frac{1}{1 - \rho_{\max}}$。
