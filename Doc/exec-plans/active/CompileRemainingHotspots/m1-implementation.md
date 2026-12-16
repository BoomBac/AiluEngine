# M1 — 源码边界实施

## Scope

反射/归档与注册表、分配器；资产文档与 Scene/ECS；UI/Render；Lua generator/绑定；DX12 context 依赖。
各子系统先读相关 architecture 并追踪真实使用和生命周期，再进行独立编辑，跨模块 include 修复需协调。

## Implementation

优先非模板实现迁移、前向声明与精准值契约。不能用新聚合头把已经切断的实现依赖重新引入。
不为不完整类型强行改变 ownership，不改变容器算法与序列化/绑定含义。

## Acceptance Criteria

- 每个子系统报告实际改动、未实施项及原因。
- 核对移动实现的函数体、字段次序/类型、类型名与 metadata；补足真实使用端依赖。
- generated 未手工修改；不编译、不 configure、不 codegen。
- 静态检查通过，剩余验证限制明确后才能进入 M2。

## Outcomes

已实施部分满足上述静态交付条件，转入 M2；AssetDocument / Scene streaming 迁移被自动审批拒绝，原定义和必要依赖保留。
这是明确的未完成项，不以静态通过掩盖。详细机制与证据见本次性能笔记。
