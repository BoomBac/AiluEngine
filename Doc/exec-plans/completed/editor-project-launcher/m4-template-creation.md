# M4 — 模板与可启动 Empty 工程

## Purpose / Scope

实现真实模板列表、创建表单与安全文件创建；独立生成能被原有带路径入口打开的工程。
前置：M3 PASS；本阶段无需等待 M5 同进程交接。
只读 README、progress、本文件及 Project、asset-system/scene serialization 相关入口。

## Baseline / Target Outcome

现有 CreateProject 会设置当前工程，没有启动场景；empty 模板缺少描述文件所引用的 Main.almap。
目标：从完整模板产生文件闭合的新工程，创建操作不需要已经打开项目，也不改变当前运行工程。

## Relevant Files

ProjectManager/Project/ProjectDescriptor/ProjectSettings、正式 SceneAssetDocument/Scene 保存入口、AssetRegistry，
Engine/Res/ProjTemplate、拟新增模板读取/创建逻辑、Launcher 新建页、Test 中隔离 fixture/故障注入。

## Implementation

### 1. 模板清单与内容

清单建议放 ProjTemplate/templates.json，v1 包含 templates 数组。
每项：id、name、description、content_directory、project_descriptor、startup_scene；预览图可省略。
路径相对受信模板根，startup_scene 使用 project://；拒绝重复 ID、未来不支持版本和越界内容路径。
只显示真正可创建的模板；坏模板显示具体不可用原因，不默默用空目录替代。

Empty 包含有效描述文件、Config 必要内容、Assets/Scenes/Main.almap 与实际依赖。
场景由正式 Scene 保存/资产序列化路径生成或核对正式格式，不手写未经验证的简化 JSON。
优先使用项目局部 Scene 与内置资源；不为示例画面引入额外纹理/模型。
允许空场景，但进入 Editor 后 SceneView/工作区必须有效，黑画面不能被误判为加载成功。
验证直接引用与必要元数据闭包，不能从开发机已有 Library/DDC 偷取资源填补模板缺失。

### 2. GUID 与工程描述

新工程每次生成 project_guid，写 project_name 与当前明确的引擎版本来源，保存到 <name>.ailuproject。
startup_scene 统一为 project://Scenes/Main.almap，目录字段按 ProjectDescriptor 的现有约定。
先核对 Project/AssetRegistry 的 GUID 命名空间：
若两个新项目在不同会话/独立 registry 下复用模板资产身份安全，则保留内部资产 GUID；
若存在跨项目共享 registry 的冲突，则建立完整映射并同时改全部引用。不得只替换 Scene 的 GUID。
把结论和双项目验证写 Decision Log；工程 GUID 必须不同，不要求无依据地重写所有资产。

### 3. 创建 API 与表单

通用创建文件操作放 Project 模块，输入为父目录、工程名、已校验模板配置，输出最终工程文件路径和结构化结果。
模板展示/选择与最近列表在 Editor；不把卡片元数据塞进 ResourceMgr，不使用 CreateProject 改变当前工程。
复用原 CreateProject 的目录/序列化语义时抽公共小函数，保留旧调用方行为，避免引入宽泛工程框架。

新建页：真实模板选择、名称输入、父目录输入及浏览、最终路径预览、创建并打开、返回/取消、错误区域。
校验覆盖空名、仅空白、Windows 保留设备名/非法字符、尾随点/空格、路径分隔符与目录穿越。
保留合法 Unicode 名称，明确路径长度错误；不静默改名。目标目录必须不存在，不能合并已有目录。
父目录选择取消不改变表单，错误定位到对应字段；提交后禁止编辑与重复创建。

### 4. 文件事务与取消

1. 解析并核对最终父目录、目标目录、模板根；拒绝会把目标放进模板源的路径。
2. 在父目录下创建本次唯一暂存目录，记录拥有者/request ID；目标仍不存在。
3. 只复制模板规定源文件，排除 Library/Intermediate/Saved/Build、锁和缓存。
4. 拒绝或显式验证 symlink/junction/reparse point，不能跟随链接逃逸模板根或暂存根。
5. 写新描述/设置；验证模板依赖与必需文件，检查实际落盘结果，不能只信 Save 返回值。
6. 同卷移动暂存目录至目标，提交时再次检查目标不存在，禁止覆盖竞态中出现的目录。
7. 成功返回最终路径；M5 尚未实现时通过旧带路径入口验证，不能在 UI 提示已进入工作区。

文件复制可在现有任务设施执行，使用主线程消息/显式取消标记；每个文件间检查取消。
复制中的单次系统调用不承诺强制中断；关闭窗口先停止提交并等待任务收尾。
提交前取消只清理本次暂存；提交后工程归用户所有，取消后续打开也保留工程。
失败清理前验证绝对目标位于本次父目录且名称/拥有标记匹配；清理失败显示残留路径，不能扩大递归删除。
不宣称普通移动在断电时提供数据库级持久事务；启动时发现残留只诊断，不盲删未知目录。

## Validation

| ID | 场景 | 判定 |
| --- | --- | --- |
| T1 | 两次 Empty 创建 | 名称/工程 GUID 独立，Scene/引用与描述有效 |
| T2 | 新工程冷缓存带路径打开 | 不依赖模板/开发项目缓存，进入有效可编辑工作区 |
| T3 | 非法名、中文/空格名、冲突、不可写父目录 | 合法可用；非法/冲突不写用户目录 |
| T4 | 复制中失败、序列化失败、提交目标竞态 | 不覆盖目标；暂存清理范围正确 |
| T5 | 复制取消、提交后取消打开 | 前者清理暂存，后者保留完整新工程 |
| T6 | 链接逃逸、坏清单、缺 Scene/依赖 | 拒绝并给路径/原因，无源模板修改 |
| T7 | 重复提交、任务运行时关闭 | 最多一个创建任务，无 UI 悬空回调或孤儿线程 |

验证前后 hash 模板和既有用户目录；临时 fixture 全部在任务产物目录。
执行最小创建 smoke、冷缓存正常 Editor 打开及正常退出，再 build-debug。
不把目录和 .ailuproject 存在作为“可打开工程”的充分证据。

## Acceptance Criteria

- [x] T1–T7 完成，新建工程由正式 Editor 入口实际打开且正常退出（含 `LauncherProjectTemplateSmoke` 覆盖 T1/T3 不可写父目录与非法名/T4/T6 坏/未来/重复清单与缺 Scene/hash 不变、冷缓存打开、`m4_create_cancel_open` 验证提交后取消加载仍保留新工程、`--launcher-template-create-smoke` 与 close-during-copy）。
- [x] Empty 模板闭合，工程 GUID/资产身份策略有明确证据。
- [x] 创建不改变当前工程，不覆盖已有目录，不复制缓存，不删除已提交工程。
- [x] 错误/取消/并发提交路径有安全且可诊断结果。
- [x] 新建页 Light/Dark 视觉（`visual_v2/{Dark,Light}_create`）及 Widget 合成事件路由可用，`build-debug`/progress/diff 检查完成（用户 2026-11-18 明确允许 OS 原生输入验收放行；不把合成事件证据描述为原生输入）。

OS 输入验收政策：按用户 2026-11-18 的明确指示，本里程碑不阻塞于物理键鼠/Win32 输入验收。以 `Widget::OnEvent` 路由的鼠标按下/抬起、焦点文本输入事件和 Light/Dark backbuffer 视觉检查验收 UI 行为；源代码仍需单独标明 OS 输入未运行。

## Handoff

交付最终工程路径与创建结果；M5 在同一进程消费该路径。
创建成功和工程激活成功保留两个独立状态。

