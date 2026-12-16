# M3 用户运行验收交接（未执行）

## Scope

用户明确要求 Agent 仅确保编译链接通过，运行验证自行完成。以下均为后续入口，不是验收证据。

## 最小自动化入口

在仓库根执行，输出目录必须尚不存在，产物统一位于 F:。原生脚本要求没有正在使用的 Editor/Blender，并复用现有进程锁、独立工程、隐藏 Editor 和共享状态恢复。

```powershell
& 'F:/AiluEngine/artifacts/out/test/bin/x64/debug/AssetDeferredCreationSmoke.exe' 'F:/AiluEngine/TestArtifacts/DeferredAssetUser-01'
python Test/BlenderLinkValidation/staged_sync_native.py --editor 'F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe' --output 'F:/AiluEngine/TestArtifacts/StagedSyncUser-01' --timeout 240
```

CPU smoke 源码覆盖 deferred 无文档写入、稳定 GUID/依赖、过期 revision、丢弃保护、来源变化拒绝及显式保存。
原生脚本源码覆盖 End 前活动场景不变、End 后批量提交、断连保留、增量、Light/Camera/World/显示设置、无自动资产写入和显式保存。
脚本尚未运行，可能需要根据现场证据修正；短暂的保存 busy 状态若无法观测应保留 INCONCLUSIVE。

## Editor 手动验收

1. 同步 The Shed 的 Quick Preview/Full Transfer，观察接收期间保留旧场景，End 后出现完整新内容。
2. 在 BlenderLink 窗口使用 Save Assets；确认 Sync 不自动生成资源文档，保存进度可观察，保存后再保存 Scene。
3. 不保存资产就保存 Scene 应拒绝；Source 改动/丢失、保存中切场景或失败要报告错误，保留已经保存的前缀。
4. 验证已有 LinkRoot 的手工 TRS/隐藏状态、层级、材质、Light/Camera/World 和增量更新；中途断连不显示半成品。
5. 保存后重开工程/场景，检查 GUID 与资源依赖；分别核对 B1 Light/Dark 控件及原生输入。

## 性能与证据边界

需要修改后数据时复用原有 performance runner，另开 F: 目录；先区分 Sync 和显式 Save Assets 两个区间，再比较相同 Debug 配置、场景和采集开销。
旧 565.12s 诊断不是无采集吞吐基线；阶段 inclusive、反压等待、CPU 场景数据更新和 GPU 时间不可相加或混称。
本次未提供图像、GPU 完成、保存后重开或修改后加速比结论。
