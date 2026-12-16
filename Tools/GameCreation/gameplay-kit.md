# Gameplay Kit

在已打开的可写项目中安装模块。可信 Editor host 仍需授予对应写权限。

~~~python
receipt = game.Kit().Install(["camera", "interaction", "economy", "placement"])
print(receipt["created"], receipt["reused"])
~~~

模块列表、版本、许可证、来源、依赖和公开 API 位于 [kit.json](kits/gameplay-1.0.0/kit.json)。
各模块的用法见 [模块说明](kits/gameplay-1.0.0/README.md)。安装会按依赖顺序通过
`asset.create` 创建普通 ScriptAsset 和同名 Lua 源文件。控制器放在项目 Scripts 目录，可用
`require("gameplay.camera")` 加载模块。项目运行不依赖 SDK 或本地引擎源码路径。

安装记录保存在项目 `.ailu/game-creation/gameplay-kit.json`，包含实际资产 GUID、编辑 revision、
源 SHA256、许可证和依赖。重复安装会核查资产身份、revision 和源文件。遇到改动、同名未登记文件、
版本冲突或缺失依赖时停止，不覆盖用户内容。可将模块复制到新路径后自行调整引用，或明确处理冲突后重试。
每个资产分别创建和保存，跨模块安装没有整体回滚。失败时检查 `KitInstallError.receipts`、
项目文件和已写入的 manifest；超时也可能已经创建资产。不要直接重放不确定的写入。

Lua 的 `require` 不会自动成为 Cook 依赖。控制器应通过直接赋值的固定 typed
`Script("project://Scripts/gameplay/camera.alasset")` 等引用声明实际使用的模块（不要求 `@property`；需要 Inspector 暴露时才声明 property），
并在目标 Build Profile 下验证依赖闭合。仅有源文件或 manifest 不足以证明打包包含模块。
模块运行状态由调用方创建和持有，场景销毁时按模块说明释放输入及订阅。
