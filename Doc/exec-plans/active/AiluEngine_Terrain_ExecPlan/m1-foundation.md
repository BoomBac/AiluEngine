# M1 — Terrain Foundation

## Purpose / Scope

建立唯一权威 CPU 数据、稳定资产 identity、可序列化场景实例及可独立测试的 TerrainQuery。不实现渲染、物理、编辑器或 MCP 写接口；允许创建 flat/import fixture 验证本阶段。阶段结束后无需 GPU 即可创建、保存、重载、查询、打包地形。

## Relevant Files

先读 `Doc/architecture/{asset-system,scene-ecs,reflection-codegen,runtime-lifecycle}.md`，以及 README 的资产/Scene 落点。重点：`AssetHandlers.cpp`、`AssetDocument.h/.cpp`、`AssetRegistry.h`、`AssetRef.h`、`ResourceMgr.cpp`、`Component.h`、`EntitySerializer.cpp`。对照 Mesh durable sidecar 与 Widget/Prefab 新资产注册；搜索 build closure、asset type/name mapping、dependency walker、AssetDoctor、Player runtime payload 接口，确认真实扩展点。建议新增 `Terrain/TerrainAsset.h/.cpp`、`Terrain/TerrainQuery.h/.cpp`；可合并小文件。

## Implementation

### 1. Canonical payload 与类型

先写只依赖 Engine common/math 的 CPU fixture。以下结构为概念合同，资产基类、数组/Handle/反射按照仓库真实模式，不要机械复制。

```cpp
struct TerrainLayer
{
    Guid _guid;
    String _name;
    AssetRef<Texture2D> _albedo;
    AssetRef<Texture2D> _normal;
    AssetRef<Texture2D> _mask;
    f32 _tile_size = 4.0f;
    f32 _roughness = 0.8f;
    f32 _normal_strength = 1.0f;
};

struct TerrainData
{
    Vector2f _size = {1024.0f, 1024.0f};
    Vector2u _height_resolution = {1025, 1025};
    Vector2u _weight_resolution = {1024, 1024};
    Vector<f32> _heights;
    Vector<TerrainLayer> _layers;
    Vector<u8> _weights; // texel-major RGBA; inactive channel = 0
};

struct TerrainComponent
{
    AssetRef<TerrainAsset> _terrain;
    f32 _lod_error = 2.0f; // pixels, used in M2
    bool _cast_shadow = true;
    bool _enable_collision = true;
    bool _visible = true;
};
```

- `TerrainAsset` 对外提供 const view/metadata；mutable candidate 仅由构建、import、后续 Authoring 使用。不要在 Component 保存高度数组或 runtime derived state。Asset GUID 不因 edit 改变；layer GUID 创建一次，名字只是标签；默认至少一层，其他通道 0。首版不可随意重排 channels；删除/重排 API 若以后增加必须同时 remap 权重。
- 检查 size、height range、resolution、layer GUID 唯一、材质 texture type、finite values、tile size、weight sum、乘法 overflow、byte limit；在 allocation/IO 之前验证 count。`ValidateTerrainData` 返回可定位字段/采样坐标的错误；错误资产不发布。Missing texture 可显式使用统一默认材质，并报告 dependency warning，不能制造 invalid handle。
- Tile id `(tx,tz)`；source sample rect inclusive `[tx*128,(tx+1)*128]` 等。Dirty tile 计算以 cell 影响范围为准：高度采样 [i0,i1] 影响 cell [i0-1,i1] clamp 后；在 Tile 接缝/角修改会影响相邻 Tile，禁止漏掉边界。权重 texel 为 cell-centered，dirty 不需每个 height sample 边缘扩张；后续 normal/filter 支持域另行扩张。
- 通过统一函数计算 source bytes 与 memory ownership，使用已有容器/allocator/内存诊断设施；报告真实 CPU payload 与未来 GPU/physics bytes 分离。不记录虚假的 CPU malloc 全量统计。

### 2. 空间约定及 CPU Query

`dx=size.x/(Nx-1)`，`dz=size.y/(Nz-1)`；格点 `(i,j)` 坐标 `(i*dx,h[j*Nx+i],j*dz)`。局部坐标包含上边界，取 `i=min(floor(x/dx),Nx-2)`，`u=x/dx-i`（上边界为 1）；z 同理。严格拒绝 non-finite 和越界，避免把场外物体吸到边缘。仅允许数值 roundoff 量级的内部 clamp，输入错误返回 `out_of_bounds`。

每 cell 三角形：`p00,p01,p11` 与 `p00,p11,p10`，这里 `p01=(x,z+dz)`，`p10=(x+dx,z)`。正面法线朝 +Y，实际 index winding 与引擎 raster convention 对齐。对角线 h00—h11：

```text
if v >= u: h = h00 + v*(h01-h00) + u*(h11-h01)
else:      h = h00 + u*(h10-h00) + v*(h11-h10)
```

这与 Jolt 5.6.0 的 surface interpolation 分支一致（M2 再用实际 SDK 验证）。不能改成 bilinear（saddle cell 将不一致）。`SurfaceSample` 返回 hit/local_position、几何 normal（triangle cross，normalize）、slope_deg = acos(clamp(normal.y,-1,1))*180/pi、layer weights 及 dominant layer GUID。Tie 固定选择最低 active index。Smooth normal 可另提供中心差分（边缘 one-sided）供渲染/植被或 UI 使用，命名明确，不伪装几何法线。

Weight 查询使用 `(x/size.x,z/size.y)` 映射到 cell-centered texture，线性 clamp 与 shader 对齐；整数源 weight 和 255，浮点插值归一后求 dominant。CPU 几何不根据材质图改变。

建议 API（可用普通 namespace 函数）：

```cpp
bool SampleHeight(const TerrainData &terrain, Vector2f position, f32 &height);
bool SampleSurface(const TerrainData &terrain, Vector2f position, TerrainSample &sample);
bool RaycastTerrain(const TerrainData &terrain, const Ray &local_ray, f32 max_distance, TerrainHit &hit);
TerrainRegionStats AnalyzeRegion(const TerrainData &terrain, const TerrainRegion &region);
```

M1 实现 height/surface、矩形 region stats（min/max、sample count、projected area、坡度统计，明确采样步长）。Raycast 供 M3 editor：用 AABB intersection + 2D grid DDA 遍历 cell，在 ray interval 中检测两个三角形，返回最近非负距离。处理垂直 ray、水平 ray、边界起点、负方向、tie、zero length、平行及最大距离；禁止全地形每次 brute force（允许小 fixture brute oracle）。区域不重叠返回空结果，不能报告 0m 为有效 sample。

World wrapper 接受 `TerrainComponent` + 经过验证的 world translation，从 world position 减 translation 取局部 XZ，高度加 translation.y，法线不变。无资产、invalid transform、disabled entity 明确返回状态。CPU-only Scene 不需要 `Application` 或 GPU。

### 3. Asset document、Payload 与 Save/Load

在既有资产 handler/registry/type mapping 增加 Terrain。`.alasset` 元数据：尺寸/分辨率、layer metadata/dependencies、payload filename/content hash/version；持久 payload 存储 float height 与 RGBA weights。可复用现有 AssetArtifact 容器或同等带版本的简洁格式，遵循 Mesh native sidecar 的 durable 语义，而非把原创数据放在 DDC。

- 定义 magic/version、endian（little-endian）、显式 section/count/byte length/checksum；不 dump C++ struct padding、指针或 vector object。校验 header 和数据大小后才 allocate；读取失败保留旧 valid snapshot，首次加载失败可明确显示 missing/corrupt 状态。
- 保存采用现有文件提交 helper；若没有安全多文件提交策略，先写新的 content-addressed/versioned payload（temp+rename），再以 temp+atomic replace 提交 `.alasset` 指针/manifest，旧 payload 至少保留至成功提交且没有依赖它的有效 manifest。Crash/failure 不应让旧 manifest 指向半写文件。可清理 orphan，但不要删除当前/历史 Undo 所需数据；不宣称跨多个资产文件原子。
- 所有路径经 mount/project 检查，不让 manifest payload 路径越界。资产 GUID 与 metadata identity 稳定；save 失败 dirty 状态可见，不改变已有 durable 版本。创建 flat 默认数据与 import CPU 高度图（复用现有 image decode/raw，首版支持 R16 UNorm / 明确 raw float32；不必须支持所有文件类型）。导入高度转换 `min_height + value*(max_height-min_height)`，记录 source path/options；拒绝 sRGB/gamma 或自动垂直翻转未定义语义，明确 row orientation；保存后原输入文件不是加载必需依赖，除非明确 reimport。
- Build/Player 依赖 closure：layer texture refs 作为 runtime dependency；terrain payload 按现有 native asset packaging 处理。开发/Player 能读取最终 baked payload，不依赖 Editor 或 DDC；运行时不需要源图、编辑操作 JSON。用现有 build 验证工具至少确认 closure/manifest 与 CPU-only packaged load（若完整 Player GPU 启动在 M2/M5，先用可复用的严格包加载 fixture）。

### 4. ECS 持久化与 lifecycle

注册稳定 type name `Ailu.ECS.TerrainComponent`；参照现有 EntitySerializer/document schema/Prefab 与 reflection property，完整支持 create/duplicate、save/load、Prefab/Play clone；只序列化配置和 asset ref identity。验证 asset reload/publish 后通过 AssetRef/registry 解析新对象；共享资产的两个实例同一 snapshot，不共享 transform。Transform 只允许 world translation，错误状态有解释，不偷偷忽略 rotation/scale。

避免新增 Scene-owned giant map；M2 再由 SceneRenderPreparation/Physics3DSystem 管理 runtime state。组件删除、禁用、Scene retire/clone 不产生悬垂 AssetRef。允许旧场景没有 terrain 字段；不修改旧 GpuTerrain 资产以绕过新类型注册。

## Validation / Acceptance Criteria

建议新增 `TerrainFoundationSmoke`（真实 target 名在 progress 中记录），CPU-only，不启动 Editor。至少以下独立 oracle：

| ID | Case | Pass 条件 |
|---|---|---|
| M1-A1 | 129²、1025² flat h=-3 与 plane `h=2+0.1x-0.2z`；非方形 size/res | height 误差 ≤ 1e-4m（测试范围内）；几何 normal/slope 与解析值一致；边界角、中心和 world translation 正确 |
| M1-A2 | saddle 单 cell h00=0,h10=0,h01=0,h11=4 | u=v=0.5 → 2m（bilinear 为 1，必须拒绝错误实现）；两个三角形各采样一次；法线朝 +Y |
| M1-A3 | raycast 与 brute-force 对照 | 多方向/垂直/边界/outside/miss 的最近 hit 与 oracle 在 1e-4m 内；有步数上界，无死循环 |
| M1-A4 | dirty region | tile 内部/边/四角/地形外边界修改覆盖正确 affected cell/tile 集合；无 duplicated editable samples |
| M1-A5 | asset round trip + publish | height/weight bytes 与依赖、GUID、size、layer id 一致；修改候选前旧引用仍有效；invalid candidate 不替换 old snapshot；新 publish revision 单调 |
| M1-A6 | negative IO/input | 非有限数、overflow、恶意长度、bad hash/truncated payload、非法引用/transform/越界失败；保存失败后旧资产可重开 |
| M1-A7 | scene/prefab/clone/packaged closure | 两个实例正确共享资产但不同世界高度；删除/重载不悬垂；打包闭包包含 native payload 与必要材质，CPU-only 从包读取成功 |
| M1-A8 | build & diff | `cmake --build --preset build-debug` 成功，相关旧资产/scene smoke 无回归；无 Editor/Jolt/RHI 依赖进入核心数据/Query |

记录 fixture（尺寸、seed、hash）、失败测试结果与最终证据；补充 `Doc/architecture/terrain.md` 的当前基础契约和 asset/scene 必要链接。通过后更新 progress → M2；不要提前实现 GPU terrain。
