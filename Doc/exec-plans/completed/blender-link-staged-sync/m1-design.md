# M1 设计验收

## 实现边界

Full Sync 使用 session-owned CPU Scene，沿用已验证的 Upsert/Hierarchy/Material 绑定逻辑，接收期间不加入 SceneMgr。
End 在活动场景仍匹配时复用 source 标记的实体和 persistent GUID，转移受 Blender 控制的组件/层级及资产需求，在一个 mutation scope 完成。
旧 source 对象仅在成功快照提交时 reconcile/prune；中断在进入提交前直接丢弃 staging。

资源准备仍可解码/创建 GPU Mesh/Texture，但不能写资产文件或执行序列化。内存注册提交 GUID、真实依赖和 residency，显式保存复用现有安全保存事务。
保存阶段不接收新的 Blender work，不自动保存场景，失败明确保留已保存前缀与剩余队列。

## Acceptance Criteria

- [x] 识别 active Scene、session、CPU staging 和 AssetRegistry 的 owner/lifetime。
- [x] 确认 Scene(name, false) 不创建场景 GPU 资源且可独立拥有 ECS。
- [x] 确认普通 Create 仍执行序列化，需单独 deferred path。
- [x] 确认显式保存入口、无新增协议需求、增量仍即时。
- [x] 记录原生故障/分配异常不能由 mutation(false) 自动回滚的限制。

M1 通过，仅静态设计证据。
