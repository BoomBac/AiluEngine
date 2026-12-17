# Lua 文件迭代（M2）

使用已打开的任务私有 Editor 和 M1 的 `connect`。源文件由原 ScriptAsset / AssetSystem owner 管理，SDK 不修改资产索引或场景 JSON。

```python
uri = "project://Scripts/Mover.alasset"
review = game.ScriptStatus(uri)
checked = game.ScriptValidate(uri, new_source)  # 只编译，不执行 chunk
if not checked["valid"]:
    raise RuntimeError(checked["message"])
receipt = game.ScriptUpdate(uri, new_source, review["source_hash"],
                            expected_asset_guid=review["asset_guid"])
print(receipt)  # saved / compiled 与 live adoption 是不同阶段
```

更新要求 `allow_write=True` 和可信 host 的 destructive-write 权限；查询/校验默认只读即可。`expected_asset_guid` 来自同次审查的 status/创建收据，
防止 URI 被重建后误覆盖另一 GUID；hash 为 owner 返回的原始 UTF-8 源字节 16 位 token，不自动读取新 hash 再重试。单次更新最多 4MiB。
`ScriptValidate` 返回 `valid=false` 是有效诊断，写入仍会在 owner 内重新校验；没有一次额外的 SDK 隐藏 validation 请求。

| 状态/字段 | 含义 |
| --- | --- |
| `saved`, `compiled` | 源已保存、语法编译通过；不代表 chunk 初始化或有效运行已完成 |
| `source_hash` / `active_hash` | 当前磁盘源 / 当前 active prototype 的源字节 hash |
| `generation` | 实际 active prototype 的版本，不是文件保存次数 |
| `instance_count`, `adopted_count` | 已有实例 / 采用当前 prototype 的实例数量 |
| `observed_count` | owner 已观察到当前版本运行的实例；仍应结合本任务事件和位置等验证效果 |
| `pending`, `not_loaded` | 等待 owner safe point 或尚无 active prototype，不能标 ready |
| `failed`, `restart_required` | 保留 message/line（可用时含 Lua stack），按下述恢复策略处理 |
| `unavailable` | Lua backend 关闭，不假装成功 |

更新后用 `ScriptStatus` 查看真实状态，再通过既有 gameplay snapshot/event 检查新版本的事件、位置或 HUD。manual run 的队列在合法 step safe point 推进；
查询不会偷偷执行 step。SDK 不 busy-wait，也不把“写入成功”当作第一有效帧。

- 普通热更仅迁移显式 `self.state`：无 metatable、一层 string key → bool / 有限 number / string，条目和字节有预算；Lua integer 保持整数精度。
  其他自有字段、闭包、userdata、协程和 C++ 引用不迁移。`on_reload` 重新获取 UI handles、重绑订阅；缺少该 hook 时延续原 owner 的重建语义。
- 语法错误：tool 更新拒绝，旧 source / prototype 保留。直接编辑磁盘时坏源可保留以便修正，旧有效 prototype 继续运行，status 明确失败与 active/source 区别。
- 初始化/回调错误：fault 与安全点清理由 ScriptSystem 执行。可信 caller 在诊断后对本 task 执行 `gameplay.stop(cancel:true)`，再用已确认源码修复/重启。
  不自动关闭 Editor，不宣称 Lua 全局、ECS、UI、physics 副作用可任意回滚；禁止失败后继续声称 ready。
- 共享模块：沿原 require/searcher 记录实际已解析的项目路径。已知模块变化保守报告 consumer `restart_required`（模块资产本身可能仍 not_loaded），不自动重建无关脚本。
  caller 显式停止/启动本任务 run；最后旧实例销毁后仅失效已知受影响 `package.loaded`，不重置 Lua VM。
- 直接全局写、循环/复杂依赖或 schema/state 不可安全迁移时要求重启。嵌套对象和 native 副作用不属于事务保证，不把它们伪装为可回滚。
- 文件写先校验/准备临时源，再重查 hash 和资产身份并原子替换。Windows 对任意非协作外部 rename 没有路径级 CAS，最后检查和替换之间的窄竞态仍是限制。
  避免同一路径多个不协作写者；检测到冲突应重新审查，不自动覆盖或重放未知请求。

```powershell
python -B -m ailu --project <project> --runner '<JSON argv>' script-status project://Scripts/Mover.alasset
python -B -m ailu --project <project> --runner '<JSON argv>' script-validate project://Scripts/Mover.alasset --source Mover.lua
python -B -m ailu --project <project> --runner '<JSON argv>' --allow-write script-update project://Scripts/Mover.alasset --source Mover.lua --expected-hash <reviewed-hash> --expected-guid <reviewed-guid>
```

CLI 校验失败退出 1，保留定位诊断；`script-status` 只是查询，返回 failed 不代表查询本身失败。stdout 仅 JSON，日志到 stderr。

[最小生命周期/typed Widget/事件示例](examples/lua_iteration/mover.lua) 使用实际注册的 `on_create/on_reload/on_update/on_destroy`、`Widget`、`ui`、`gameplay.emit_event`。
如项目已有 InputAction，可在初始化中先 `input:has_action("Jump")` 再 `input:on_performed("Jump", callback)`；订阅归属当前脚本 epoch，reload/stop 会退订。
函数/枚举完整声明由正常 HeadTool 生成到 `.ailu/lua/`；不要手改 generated，使用 Lua 5.4 的 `.luarc.json`。声明描述 API，不保证运行时资源已存在。

真实验收入口为 `tests/run_lua_iteration.ps1`，必须后台隐藏启动、无前台激活/键鼠抢占，使用 MCP 交互/step/capture及只读窗口审计。仍使用新的 M2 产物目录、私有二进制和既有 Desktop 独占锁；所有结果以 progress 分层记录为准。
