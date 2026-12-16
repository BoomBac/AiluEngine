# M4 子阶段：渐进纹理预览

## Purpose / Scope

2026-12-15用户授权开始优化，目标20秒内完整几何可操作、512px预览纹理就绪并呈现首帧；原图后台补齐。
本目录属于仍OPEN的M4，阶段结果不替代完整质量、离线保存或完整源视觉验收。

## Non-goals

不实现通用逐mip residency/虚拟纹理；不做R8；不修改Full Transfer的质量、默认烘焙分辨率或源blend。
不以提前发End、关闭渲染、无界并发或静默丢失材质完成20秒目标。

## Architecture Constraints

复用AssetLoader拥有的TaskGroup及现有owner/fence；worker只处理不可变文件、设置、proof及CPU artifact。
CPU准备按并发和估算在途字节双重限制，完成而未消费的artifact继续占额度，未知/超限有明确失败。
512px先为独立真实小资源；完整图GPU就绪后经同GUID版本/依赖规则升级，旧快照沿原生命周期退休。
snapshot、mount、源内容和资产revision改变时拒绝过期结果。升级失败保留preview并报告；Save Assets不得误存preview为原图。

## Baseline / Target Outcome

用户于 2026-12-16 确认旧 94.006s 基线来自另一台机器，不再用于当前性能比较。本轮 `PS16-02/s/scene_0` 作为当前机器基线。
计时含录制依赖hash/复制，约1.655GB材质源文件夹在producer timer内；额外成本必须单独测量，不能从raw wall直接扣除。
目标分开记录preview-ready首帧与full-resolution-ready，20s为目标不是既成收益。

## Relevant Files

Engine Assets TextureImporter/AssetLoader/AssetSystem；Plugins/BlenderLiveLink的Session、Persistence、Plugin tick；既有performance runner和原生验证。

## Milestone Overview / Current Milestone

M4-P1（已通过受控 fixture 门槛）：CPU预览解码、有界external prepare、Live Link逐阶段绑定和保存门禁，定向CPU/原生小场景验收。
M4-P2（当前）：复测The Shed、真实首帧与原图升级、按实测剩余瓶颈推进20秒。仅加载本README、progress和当前milestone。

## Global Rules / Known Follow-ups

保留全部dirty/staged工作；集中build-debug一次，失败仅窄修重编；产物写 `F:/AiluEngine/TestArtifacts/` 下新的任务目录，当前为 `PS16-02/`。
EXR已知88次缺图不能当新优化收益；GPU首帧使用既有render-frame-validation流程。Full M4、R8、逐mip streaming仍独立。

## Resume Protocol

读本文件、progress、当前m1，核对agent ownership/源码状态及最后报告；先收尾当前门槛再进入下一阶段。
