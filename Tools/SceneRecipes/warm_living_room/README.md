# Sunroom Stories · 日光客厅交付

使用 Kenney Furniture Kit 完成的风格化客厅。工作开始于 2026-12-03，交付跨至 2026-12-04（Asia/Hong_Kong）。
正式场景通过 Editor 保存，再切换至 empty 场景并重新打开，最终五张图均来自重新打开后的正式场景。

## 场景与资产

- [正式场景](F:/AiluEngine/AiluTestProj/Assets/AI%20Content/SunroomStories/SunroomStories.almap)
  对应 `project://AI Content/SunroomStories/SunroomStories.almap`，GUID `1f0b3088-8d4d-4055-b73e-d7b42c71e387`。
- [素材目录](F:/AiluEngine/AiluTestProj/Assets/AI%20Content/Kenney_Furniture_Kit)：35 个选用 FBX，另外 5 个 Combined 导入版本；137 个注册资产文档，含 48 Mesh、89 Material。
- [专属材质](F:/AiluEngine/AiluTestProj/Assets/AI%20Content/SunroomStories/Materials)：15 个已保存材质。
- 创作内容共 152 个网格/材质资产文档，另有正式场景；诊断场景、Recipe 重放测试场景不计入创作资产数量。
- 最终场景 125 个实体：114 个静态网格实体、4 个光源、1 个环境、1 个后处理体积、5 个相机。
  实际引用 25 个不同网格和 58 个不同材质。其中 23 个网格来自项目素材，2 个网格是引擎既有 cylinder / torus。

## 设计与实现

约 7.2 × 6 米的开放剖面客厅，以奶油白、暖橡木和鼠尾草绿为主。前景留出入口与活动空间，中央为会客组团，靠窗为阅读角，后墙提供储物与画廊层次。

| 功能 | 实际实现 |
| --- | --- |
| 休息区 | 2.45 米双人沙发、转向茶几的扶手椅、条边地毯、橡木茶几、双色抱枕 |
| 阅读区 | 高背椅、脚凳、圆毯、落地灯、近手矮书架和窗台植物 |
| 储物 | 高书架、矮书架、抽屉边柜、双门收纳柜，书组与收纳盒均有支撑面 |
| 自然采光 | 真实窗洞、窗框、深窗台、14 条组合窗帘褶皱，太阳光与冷色窗边补光 |
| 生活细节 | 茶托、咖啡杯、咖啡色杯口、平放书组、多肉、收音机、抽象装饰画 |

画作使用现有网格组合成框、卡纸和色块；窗帘与杯子使用引擎既有基本几何组合。没有生成图片、使用 Blender、直接写入场景文件或为创作新增引擎功能。
此前用户单独授权的 FBX 包围盒修复见 [独立修复记录](../../../Doc/exec-plans/completed/fbx-submesh-bounds.md)，与本次恢复后的场景创作分开记录。

## 重点检查

尺寸来自公开 `asset.get_bounds` / `scene.get_bounds` 的 CPU 几何结果；书架支撑高度额外使用 `scene.raycast` 检查。
旋转模型通过原始包围盒和旋转偏移落地，最终同时检查俯视与实际相机画面。

| 检查项 | 最终结果 |
| --- | --- |
| 沙发外廓 | 约 2.45 × 1.025 × 1.15 米；茶几约 1.619 × 0.98 米，高 0.5635 米 |
| 沙发与茶几 | 保守包围盒间隙约 0.458 米 |
| 茶几与会客椅 | 间隙约 0.500 米；会客椅朝向会客组团 |
| 边柜与收纳柜 | 修正边角重叠后，间隙约 0.062 米 |
| 右侧活动空间 | 会客椅外廓至房间右边界约 1.660 米；前景中央留有入口 |
| 落地 | 11 件核心落地家具/植物的底部均为 y=0；地毯局部压入脚下属于软装接触 |
| 桌面 | 书、多肉与托盘距桌面约 2–2.5 毫米，避免共面闪烁；视觉检查无可见悬空 |
| 书架 | 依真实 shelf raycast 修正书组底部，保留约 1 毫米接触容差 |
| 地板 | 基座顶面改为 y=-0.04，木板顶面 y=0、底面 y=-0.044；消除了原共面深度冲突 |

详见 [layout_audit.json](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/layout_audit.json) 和
[shelf_supports.json](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/shelf_supports.json)。
包围盒间隙是尺寸检查，不等同于角色碰撞或导航测试；未添加玩法控制器。

## 灯光、相机与后处理

- 太阳方向约 pitch 36° / yaw 65°，暖色强度 1.7；冷色窗边 Area 补光强度 1.2；两盏暖色灯补光 0.8 / 0.35。
- 保留太阳主阴影，关闭额外补光灯的阴影，避免灯罩产生遮挡干扰；太阳 bias 为 0.1 / 0.2（引擎内部使用平方缩放）。
- 程序天空/IBL 强度 0.08；AgX、曝光 0.5、gamma 2.2、Bloom 强度 0.12 / 半径 0.003，景深关闭以检查摆放。
- 持久化五个相机，近裁面 0.05、远裁面 100，开启当前 API 支持的 AA 模式 2。
- 最终全景使用剖面陈列构图；室内近景保留更接近日常观看的视角。

## 截图

| 阶段 / 视角 | 文件 |
| --- | --- |
| 首次完整搭建，98 实体，1600×1000；保留当时曝光和编辑叠加状态 | [01_first_complete.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/01_first_complete.png) |
| 最终全景，1920×1200 | [final_panorama.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/final_panorama.png) |
| 最终俯视，1920×1200 | [final_overhead.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/final_overhead.png) |
| 最终室内近景，1920×1200 | [final_interior.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/final_interior.png) |
| 最终阅读角，1920×1200 | [final_reading_corner.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/final_reading_corner.png) |
| 最终桌面细节，1920×1200 | [final_coffee_detail.png](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/final_coffee_detail.png) |

全部为引擎实际 PNG 捕获；没有对交付截图做拼接、涂改或生成式编辑。中间迭代图和原生 transport 一并保留在证据目录。
原生工具临时写入项目 Saved 的已完成 job，按绝对路径校验后归档至 `capture_transport`；旧路径与归档路径见 `capture_archive.json`。

## 保存、重开与视觉验收

[reopen_result.json](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/reopen_result.json) 记录最终正式场景重开检查：

- 125 个实体数量与 GUID 保留，全部可读组件属性比较无变化（浮点比较容差 1e-5）。
- 83 个被引用网格/材质资产 GUID 保留；58 个材质的实际属性值保持一致。
- 114 个静态网格实体 bounds 有效，无 singular/不可用 bounds。
- 所有材质槽 `resolved=true`，无 fallback；检查时相关资产无 dirty 标记。
- 最终五张图均在此次重开后捕获并逐张观察，确认布局、方向、书架支撑、桌面与材质表现。

前后完整快照见 `validation_before_reopen.json` / `validation_after_reopen.json`。这属于当前视角的实际视觉验收，不宣称长时间时序稳定性或性能测试通过。

## 工具与失败恢复

实际场景写入由 Node 脚本批量调用公开 Editor Automation 完成，使用其运行时返回的 schema。没有依赖 Computer Use 操作编辑器。

| 问题 | 恢复方式 |
| --- | --- |
| 初始沙箱访问管道 EPERM、进程查询受限 | 使用获准的外部执行连接本机公开管道；只读检查不推断进程不存在 |
| 原会话策略拒绝 asset.import | 用户保存内容并授权重启，原工程以 `--automation-grant=all` 重新连接 |
| Computer Use 查看窗口未获批准 | 未进行 UI 操作；后续使用公开 Automation 与原生渲染捕获 |
| 全目录 combined 导入连接中断并退出，未证明具体原因 | 改为逐个 FBX 导入；保存现有输出，不重复整库导入 |
| 5 个模型没有预期同名根 Mesh | 查询实际导入结果，再将它们另导入 Combined 子目录 |
| asset.query limit=1000 被拒绝 | 改为 256，并检查 has_more=false |
| 未保存场景切换被拒绝 | 通过 scene.save 保存检查点，再使用 scene.open |
| rugRectangle 渲染越界崩溃 | 按用户明确授权从最终 submesh indices 计算 AABB；独立 CPU/Debug/真实渲染回归记录见修复计划 |
| 构建审批两次 403 Forbidden | 用户恢复审批后重试；主工作区仍被无关 atomic 编译错误阻塞，原 Editor 所属隔离源码的 Debug 构建通过 |
| SceneView 仍显示网格和灯光图标 | 使用持久化 camera 的原生捕获；EditorDebug 开关本身不能隐藏全部编辑叠加 |
| 新相机默认 near=10 导致前景裁切 | 公开设置 near=0.05、far=100，重新捕获 |
| 窗帘检查 entity_not_found、随后 ENOENT | 项目会话文件被另一个实例覆盖；固定原存活 Editor 管道并检查场景 GUID 后继续，避免写错实例 |
| 地板条带最初被误判为阴影问题 | 几次 bias 对照后核对实际几何，确认基座与木板共面；移动基座后消除。保留全部失败迭代图 |
| 批量 mesh summary 检查包含相机而被拒绝 | 将组件快照与静态网格 summary 分开请求 |
| 一次脚本诊断尾句 Set 名称遮蔽 JS Set 构造函数 | 场景已保存；后续统计使用 globalThis.Set，不影响保存内容 |
| Recipe 首次重放包含只读属性 | 读取 reflection.get_type_schema，仅写 editable=true 字段，再在独立诊断场景重放 |

公开响应、请求重试和传输失败分别记录于 `calls.jsonl`、`requests.jsonl`、`transport_failures.jsonl`。
独立包围盒修复的证据位于 `F:/AiluEngine/TestArtifacts/fbx_submesh_bounds_20261203`。

## 能力边界与替代

- 窗帘采用现有细圆柱组合表现褶皱，没有布料仿真或新建布料网格。
- 杯子使用现有圆柱、圆环和咖啡色表面表达；没有制作真实中空内壁。画作与托盘也采用已有几何组合。
- 成品为两面墙的剖面场景，窗外使用暗色陈列背景/现有天空，没有制作可游览室外环境；采光由实际太阳、窗洞和补光实现。
- 美术采用素材包一致的低多边形平色风格；没有增加写实纹理、外部 HDRI 或路径追踪渲染。

## 可重复执行 Recipe

`scene_recipe.json` 是通过公开检查 API 导出的命令数据，不是引擎场景序列化文件。`replay.mjs` 通过公开 create/add_component/set_property 事务重建场景。
它按资产 URI 重新解析 GUID，过滤 runtime schema 的只读字段；默认只做资产前提检查，`--apply` 创建另一个场景。
使用已经导入的这份项目资产与保存材质；不将工程私有缓存或引擎内置资产复制为新的素材。

实际重放已通过：独立 `Diagnostics/RecipeReplayVerified.almap` 保存为 125 个实体，全部组件属性与正式场景相同，仅新生成的 Persistent GUID 不同。
见 [replay_result.json](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/replay_result.json) 与 `recipe_replay_panorama.png`。
测试后已再次打开正式场景并捕获最终全景，当前 Editor 保留在正式场景中。

```powershell
# 在当前仓库根目录运行；先使用目标 Editor 会话实际返回的管道名。
$env:AILU_EDITOR_PIPE = '\\.\pipe\<目标会话名>'
node Tools/SceneRecipes/warm_living_room/replay.mjs
node Tools/SceneRecipes/warm_living_room/replay.mjs --apply 'project://AI Content/SunroomStories/MyReplay.almap'
```

原始搭建与迭代过程保留为 `import.mjs`、`setup.mjs`、`build.mjs`、`iterate.mjs`、`polish.mjs`、`finish_and_capture.mjs` 和 `final_adjustments.mjs`。
它们记录实际创作过程；精确重建最终版本应使用最终 `scene_recipe.json` 和 `replay.mjs`。
`validate.mjs` 验收正式场景，`layout_audit.mjs` 生成尺寸报告。
本次源码交付不包含旧崩溃复现、进程诊断、隔离工作区同步和读取本机聊天日志的统计脚本；下方统计保留为原交付时的历史快照。

## 耗时、调用与 Token

<!-- METRICS -->
统计快照：12/04 00:13，Asia/Hong_Kong；从首个预检 RPC 起约 105.81 分钟。

| 阶段 | 本地时间 | 分钟 | RPC 响应 | 外层工具 | 主场景实体检查点 | 创作网格/材质资产 | 记录到的 Token 增量 |
| --- | --- | ---: | ---: | ---: | --- | ---: | ---: |
| 预检与素材导入 | 12/03 22:27–12/03 22:36 | 9.44 | 146 | 27 | 原场景 7 / 新场景 0 | 137 | 3,211,162 |
| 首次结构搭建 | 12/03 22:36–12/03 22:49 | 12.55 | 286 | 35 | 40 已保存检查点 | 149 | 6,630,279 |
| 用户要求的崩溃诊断 | 12/03 22:49–12/03 23:06 | 17.12 | 59 | 28 | 40 主场景检查点 | 149 | 7,266,361 |
| 用户授权的索引包围盒修复与验证 | 12/03 23:06–12/03 23:27 | 21.14 | 20 | 43 | 40 主场景检查点 | 149 | 15,588,240 |
| 恢复至首次完整搭建 | 12/03 23:27–12/03 23:29 | 2.09 | 186 | 4 | 98 | 149 | 1,567,597 |
| 美术迭代、重开验收与交付 | 12/03 23:29–12/04 00:13 | 43.48 | 1272 | 81 | 125 | 152 | 15,395,500 |

总计 **1,969 个公开 RPC 响应**：成功 1,958、明确失败 11；
请求日志含重试共 2,908 条，传输失败记录 7 条。
成功事务中包含 1798 个操作；外层工具调用快照为 230 次。
正式成品为 125 实体、25 个不同网格、58 个不同材质；导入资产 137、自建材质 15，另有正式场景文件。

最近可获取的聊天计量（12/04 00:12）：输入 50,243,582，其中缓存输入 49,762,304；
输出 157,814（其中 reasoning 63,354，已包含在输出内）；累计 total 50,401,396。
未缓存输入差值为 481,278。
<!-- END_METRICS -->

统计包括用户要求的暂停诊断、单独授权的源码修复、审批恢复和观察等待；不是纯建模或 CPU 用时。
公开 RPC 响应、带重试请求、外层工具调用和事务内操作是不同计数口径。
Token 来自本聊天日志提供的累计遥测，包含大量缓存输入及重复上下文；不等同于独立文本量或费用。
阶段 Token 按最近前置遥测采样点差分，交付说明最后几次整理调用可能晚于快照。
完整机器可读统计见 [metrics.json](F:/AiluEngine/TestArtifacts/warm_living_room_20261203/metrics.json)。
