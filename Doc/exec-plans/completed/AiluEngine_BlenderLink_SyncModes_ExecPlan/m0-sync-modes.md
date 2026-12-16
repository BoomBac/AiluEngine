# M0 — Preview 与 Full 的完整同步合同

## Purpose / Scope / Non-goals

交付README定义的模式选择，保留完整模式原路径。只做此功能必要更改，不扩材质shader/Engine资产ABI。

## Contract / Implementation

- Hello/ACK独立协商sync_modes_v1；ControlRequest sync携带`mode:"preview"|"full"`，省略full；analyze不携带mode。未知值/类型/错误feature拒绝。
- Automation `blender_link.sync({mode})`；status暴露sync_modes_supported、sync_mode及状态(active/last_successful/none)。请求与Begin.sync_mode需匹配；当前成功以实际Engine End为准。
- 原生ComboBox+既有Sync按钮，默认Full Transfer；Quick Preview说明“不进行材质烘焙/近似效果，World保留”。忙碌不可修改；旧addon preview禁用。模式选择只控制下次Sync，显示实际活动/上次成功模式。
- Blender独立显式操作也可选模式；连接/scene变化不自动同步。只有已显式成功导出后启增量，增量沿用连接模式。失败撤销同步授权，不意外回到full自动烘焙。
- Preview requires_bake/object_needs_bake为false，不准备bake atlas；材质绑定与mesh使用同一策略身份，允许直接源图/常量近似、透明/volume helper保持必要隐藏语义。无支持的surface也发送明确fallback，不能漏material导致checker。
- Preview不做材质Cycles、alpha合成/不必要scalar channel全图处理；World按用户修正保留现有render bake和lighting/background，不清为禁用。Full不改原2048、通道生成、正常场景求值和持久化合同。
- full→preview→full时失效相关bake/mesh/material/image/world缓存，不能用陈旧烘焙/atlas/路径。Analyze始终展示Full路线且不受当前policy残留影响。

## Validation / Acceptance Criteria

- [x] mode/feature/旧peer拒绝/缺省full/busy/断线/匹配Begin/失败场景的model smoke。
- [x] Preview全量与材质/mesh增量零材质bake/atlas及非必要通道生产；World增量正常烘焙并单独计时；数据实际发送/Apply，不通过不传mesh来伪造。
- [x] Preview→Full和Full→Preview身份、缓存、绑定正确；Full正常Bake仍执行默认分辨率。
- [x] Analyze不受Preview残留影响；既有Control/Persistence/MeshCache必要回归通过。
- [x] Debug build通过；真实原生模式选择/Sync、Light-Dark布局与截图、Engine End/实际实体/材质检查；owned进程/配置恢复。
- [x] 更新架构、用户安装说明/打包、性能工程笔记与progress，记录实测/未测范围，检查diff。

## Relevant Files / Known Follow-ups / Outcomes / Resume Protocol

见README/progress。未通过不进入其它阶段；不运行The Shed完整烘焙。性能对比必须明确Preview是用户允许的近似路径。
