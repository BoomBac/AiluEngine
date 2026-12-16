# Progress

## Current Milestone

Completed — M1/M2/M3 static acceptance and the user-authorized default Debug build passed.

## Progress

- [x] M1 baseline / families / aggregate — static acceptance
- [x] M2 consumers / include boundaries — static acceptance
- [x] M3 codegen / static acceptance
- [x] Follow-up: default Debug build correctness

## Decision Log

- 2026-12-15 后续用户明确要求“编一下”，授权恢复 build-debug，覆盖本任务原先的禁止编译条款；不自动启动 Editor/GPU 或运行时测试。
- 2026-12-15：按当前仓库大任务规则拆分记录，来源 D:/Downloads/2026-12-15-component-family-split-execplan.md。
- 只做定义移动与依赖适配，13族不互相依赖；Component.h保留原全局资源 using 作为兼容入口。
- 禁止编译、链接、测试及Editor；现有AHT单独正常运行是唯一执行例外。

## Surprises & Discoveries

- 前置第三轮代码已实现，但其构建中断且存在未修复的Vector2UInt/LOG_INFO等诊断；本任务不把前置计划描述的“完成”视为build pass，也不重做这些优化。
- 当前组件26个，反射ASTRUCT10/AENUM9；现有AHT可递归扫描新目录，不自动删除取消generated include后的旧Component生成文件。M3验证新输出后仅删除被替代的旧pair。

## Validation

Baseline snapshot/hash/type bodies saved under F:/AiluEngine/TestArtifacts/ComponentFamilySplit-20261215/。尚未运行本任务codegen，不运行编译/测试。

- M1：39 个顶层类型逐段比较通过（26组件、9AENUM、10ASTRUCT），只允许 Render 资源及 Math::Colors 的等价限定；字段顺序、函数体、稳定名称与反射标注未改变。独立审查通过。
- 13族相互无依赖/循环，无返回聚合入口的路径；组件共享指针资源前声明，Terrain/Sprite AssetRef 的 dependent Resolve 不因字段声明实例化。DebugWireframe分别归Physics3D/GI，保留签名和默认绿色。
- Component.h仅兼容聚合include与原全局资源using；8个反射族的正常生成输出待M3刷新，不声称可编译。
- 兼容审计补充：旧聚合还公开前声明Render::Texture2D，新族实际均不需要它；仅在兼容入口保留这一不透明前声明，避免无关资源实现include，同时保留旧指针/引用声明使用者。入口不含组件定义或业务inline。
- 全范围静态基线（含Tools、AiluMath和插件Inc解析）：直接聚合消费者151、可达422个第一方文件；该数含头/CPP，不是实际TU数量。已有31条头边界基线全部通过。
- M2：Engine/Editor/Test/Player/Plugins 的直接及隐式使用者按实际族迁移，Tools/AHT无组件业务类型；聚合白名单为空。当前唯一聚合使用者为待M3退役的旧Component.gen.cpp，公共头无直接/间接聚合路径。
- AssetDocument 保留 Light/Script/Environment/GI 的值/inline需求，其余组件引用前声明；独立审查发现 PhysicalCameraSettings 和 TextureSamplingSettings 的真实值头遗漏，已补 Camera.h/SamplerTypes.h。前声明使用嵌套Ailu/ECS块，避免AHT qualified namespace缺陷。
- 原全局Render using依赖改为等价限定或局部using，数学和资源使用补真实owner头。Scene.h的Vector2UInt显式限定Math::Vector2UInt（同类型的最小依赖适配）；其他前置编译诊断不在本任务扩大处理。
- Component.cpp排除include/using后与迁移基线一致；各范围diffcheck通过。M2图报告无错误，31条已有合同通过，16个新生成输出明确待M3；未编译、链接或测试。
- M3：直接运行现有AHT成功退出0（m3-aht.log）；兼容前声明收尾后再次正常刷新也退出0（m3-aht-compat-refresh.log）。没有调用构建系统或编译器。
- 19个原反射块规范化SHA256一致、各注册恰好一次；8个新gen.cpp include各自owner，经Engine递归Glob和REMOVE_DUPLICATES归属一次。核验备份后仅移除旧Component.gen pair。
- 127个反射owner、277个GENERATED_BODY行号/CURRENT_FILE_ID匹配，ID无重复，own generated include均为最后依赖include；原有gen.cpp除退役者外均未变化。m3-static.json保存生成、符号及归属证据。
- AHT命名规则额外正常生成空的 .ailu/lua/scriptcomponents.lua，无Lua API/binding；保留此可再生产物，原19个Lua/config状态未变，不改生成器。
- 最终完整图：1965个第一方文件，聚合直接/可达0，39类型指纹通过，族间无依赖/循环，白名单空（final-component-families.json）。既有/新增47条合同全部通过，127 owners无缺失生成输出（final-header-boundaries.json）。
- 98个未解析引号include/FT_FREETYPE_H宏及条件/PCH/目标搜索顺序属于文本分析限制；组件相关路径无未解析。既有较窄扫描根的工具报111个未解析include，统计口径不同。
- 全工作区git diff --check退出0，新增手写族头空白检查通过，未跟踪的族头/生成pair/静态工具/合同/Lua伴随产物均已核对。
- 后续编译：用户授权后执行 `cmake --build --preset build-debug`。首次诊断归并后中断并集中修复，后续按编译实际报错补齐依赖；最终 build-debug-attempt5.log 对应构建退出码0。
- 修复范围：真实值/方法/派生转换/dynamic cast 所需的 Guid、AnimationControllerAsset、Mesh、TerrainAsset、Type、Log 头；Editor 公共头合法资源前声明、同类型 Render 限定和实际 Math 导入；Vector helper 改用不冲突的 VectorFormatDetail；Shader/ComputeShader 名称 wrapper 按原归属及锁顺序恢复，独立复核通过。
- VectorFormatEngineSmoke 的复制失败源于该 target 定义时 ENGINE_ROOT_PATH 尚未设置，改用 CMAKE_SOURCE_DIR/Engine 的既有正确路径。Math-only 和 raw Engine importlib 两个格式化目标都已编译、链接、部署成功，但未执行。
- 最终默认构建覆盖 Engine、Editor、插件及默认工具/测试可执行目标；Player 明确 EXCLUDE_FROM_ALL，独立SDK和其他被排除的测试目标未单独构建。没有运行 Editor、测试、GPU/视觉流程或性能复测。
- 编译修复后的47条依赖合同再次通过，组件族检查无错误/聚合消费者0，git diff --check通过。证据为 build-verified-*.json 和 build-fix-diff-check.log。

## Blockers

None for the validated default Debug build. Player/independent SDK/excluded targets, runtime serialization/UI/Lua and performance checks are outside this build run.

## Next Step

本次编译请求已完成，不自动扩大到 Player、独立SDK、运行时测试或性能采样。

## Outcomes

补充实现完成：39个顶层类型按迁移表归属13族，其中26个组件；反射覆盖9枚举、10结构体（其中8个也是组件，数量有重叠）。兼容入口保留旧公开资源using及Texture2D前声明；运行实现/唯一注册中心留Component.cpp。
Engine/Editor/Player/Plugins/Test实际消费者已迁移，聚合直接消费者151→0、静态可达422→0，非目标公共值依赖按真实owner补足。各族具体范围见性能笔记和最终JSON，不能作为TU或速度提升。
正常反射生成、全部静态门和后续授权的默认 Debug 编译/链接已通过。未运行测试/Editor、资产迁移或性能复测；不把默认目标成功表述为所有排除目标或运行时通过。
性能笔记：Doc/performance/2026/2026-12-15-component-family-split.md。
