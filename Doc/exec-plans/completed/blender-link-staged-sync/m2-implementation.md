# M2 实现与 Debug 编译

## 实现细节

1. AssetEditor 增加不调用 handler Save 的 deferred create，提交已知依赖/资产 residency，保留 source/import settings；仅 audited Mesh/Material/Texture 使用。
2. LiveLinkSession 将资源注册与待保存队列分开，所有 Sync/增量默认仅内存 publication；保存队列记录精确 GUID/snapshot/revision/source hash，拒绝覆盖并发更改。
3. Begin 创建 CPU staging Scene，Apply 不触及活动 Scene；End 统一 reconcile 组件、GUID、hierarchy、consumer demand，然后一次 mutation commit。
4. 新增 Save Assets 原生按钮及 `blender_link.save_assets`；状态显示 pending/busy/error，已有 Sync/Analyze 状态仍正确。
5. 恢复、断连、卸载与场景切换释放暂存资源，保留已提交 Scene 引用。最终提交异常可能留下部分修改，需要重新 Full Sync。

## Tests / Acceptance Criteria

- [x] 静态实现内存注册与显式保存，保留 GUID 和 import recipe。
- [x] 静态实现私有 Scene 暂存和 End 批量提交。
- [x] 静态实现源身份匹配、层级与组件合并、增量路径。
- [x] 静态实现 Save Assets、依赖顺序、分 Tick 保存及失败重试。
- [x] 核对原生 UI 控件与两套主题共用布局和禁用状态。
- [x] 80 条头文件编译依赖边界静态规则通过。
- [x] `cmake --build --preset build-debug` 编译链接通过，额外编译三个直接相关 smoke targets，不运行。
- [x] 更新 architecture 和任务进度。运行验证由用户负责。

## Validation

前轮构建发现薄头类型声明和 CPP 直接依赖缺失，以及新增 lambda 参数 const 不匹配；修正后最终 Debug 构建 exit 0。
最终日志：`F:/AiluEngine/TestArtifacts/BS15/build-debug-04.log`。未调整 PCH、preset、编译器配置，未恢复公共头的重型传递依赖。
运行 smoke、原生 Editor/Blender、The Shed 计时和图像验证均未执行。
