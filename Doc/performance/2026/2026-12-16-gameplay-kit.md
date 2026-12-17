# Gameplay Kit：按操作查询与 project-local 模块复用

## 问题与背景

M4 从 RPG 的 transform 移动、交互和 First Person 的输入/相机约定提取薄 Lua 模块。原 RPG Controller 在 on_update 中遍历所有交互点以更新最近目标；这种做法适合需要每帧提示的样例，但只在按键发生时交互的游戏无需支付相同查询频率。两个新增 3D 样例分别是格网 park 与移动训练场，均通过正常 ScriptAsset/Prefab/Widget authoring 创建。

## 根因与分析

已确认的源码事实：RPG/Assets/Scripts/Controller.lua 在 update 内计算每个 place 的距离。新的场景没有持续最近目标提示需求，所以将实体距离查询绑定到交互 action edge。这里没有采集 RPG 前后运行时间，两个场景也不是同一负载，不能声称实测加速。

## 方案与数据流

控制器轮询既有 InputAction，只在 Interact 触发时调用 interaction:perform(actor,candidates,callback)。候选由具体游戏提供，模块验证有效实体、排除 actor，以距离及 GUID 确定目标。查询函数同样只在 perform 内执行。没有 Scene 全局索引、新的碰撞查询或持久 singleton。

安装器读取固定版本 bundle，验证内容 hash、依赖与项目 owner 身份；相同版本的模块复用已登记 GUID，不重复创建 ScriptAsset。项目内的独立副本不依赖工具目录。两种样例复用相同模块源；Cook 依赖必须通过控制器 typed Script 字面量保留，require 本身不是依赖证明。

## 性能原理

若有 N 个候选、F 次更新与 A 次交互，最近目标计算由每次更新 O(N) 变为每次操作 O(N)，总距离计算从 O(FN) 降为 O(AN)。仍有少量 action 轮询、临时候选表和 Lua 调用成本。occupancy 用整数 cell key 的 Lua table 实现，在当前小格网中进行常规哈希查询，不能由此保证任意负载常数时间。

## 工程权衡

不再自动提供每帧最近目标提示；需要该提示的游戏可以自行按明确频率调用查询。候选集合由控制器维护，实体销毁后每次操作仍验证 handle。设施创建 callback 必须明确成功，异常/拒绝不扣费；任意 callback 的外部副作用没有跨系统回滚保证。模块文件更改沿 M2 要求停跑重启，occupancy 不尝试迁移进 bounded scalar reload state。

安装是逐资产提交，保留 partial receipts；不同 hash 或人工改动一律冲突，不用覆盖换取效率。引擎 registry、revision、Undo、保存与 Cook 权限契约不变。

## 效果与验证

证据等级：机制与复杂度为源码分析，实际时延收益未测；没有网页 A/B 或稳定倍数结论。M4 验收结果及独立 run 路径在当前 ExecPlan/progress，测试产生的失败不追改为 PASS。模块复用数量、运行断言、Cook/Player 与实际图像审查在完成真实验收后补记。

## 可迁移经验

先区分“连续展示需要的数据”与“用户操作需要的数据”，将查询放到真正消费的边界。低频操作的有界线性扫描往往比常驻维护一个新索引更简单；需求出现持续高频查询后再依据数据决定索引策略。文件级版本复用可以降低创作重复工作，但不能用缓存内容跳过身份/源修改检查。

## 源码索引

- `Tools/GameCreation/kits/gameplay-1.0.0/gameplay/interaction.lua`：操作时查询、距离/GUID 排序。
- 同目录 `economy.lua` / `placement.lua`：余额、创建提交与 occupancy。
- `Tools/GameCreation/ailu/kit.py`：安装 preflight、owner 登记与派生 manifest。
- `Tools/GameCreation/examples/gameplay_kit/`：两种独立场景的实际组合。
- `Engine/Res/ProjTemplate/rpg/Assets/Scripts/Controller.lua`：本次提取所参考的既有连续交互查询模式，保留原样例。

## M4 实际验证收口（2026-12-16）

证据根 `F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4/`：Python67/67、Debug build05、Lua16/16、Physics3D Script、Character26、Scene/Prefab189通过。真实ScriptComponent probe26条中，查询调用前计数0、操作后仅调用1次，且钱包两实例互不影响；这是调用边界证明，不是整场景CPU时间比较。

两个项目安装同源五模块，实际共同消费camera/interaction/economy；movement用于training，placement用于park。模块共350物理行（314非空非注释行），控制器125/83行（120/79非空非注释行）。仅统计Lua，不借排除SDK/文档/测试声称总工程代码量。源hash一致、重复安装复用GUID，正式park Cook为23资产。

native-run05通过两项目保存重开/玩法/重启/reload策略，源码隐藏后的relocated标准Player16项检查通过，包含实际实体GUID/位置/删除、余额和native key消息。native-visual01原生尺寸及Player画面实际可读；强制resize Editor capture漏HUD保留未修复，不混入PASS。

没有逐帧扫描方案的同负载前后Tracy/CPU时间、冷启动收益或网页A/B；O(FN)到O(AN)仍是静态模型。源生成、hash/owner检查、首次import/Cook都有成本，版本复用降低重复实现和资产创建操作，不能推导零安装成本或稳定加速倍数。
