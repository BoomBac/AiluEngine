# M4-P1：有界渐进纹理准备

## Implementation

1. 保留DecodeExternal；新CPU预览入口在mip生成前等比缩图，最长边512，保留色彩/数据/HDR语义。
2. AssetLoader同Impl中增加external ticket：Request/Query/Cancel/Release，复制设置、源proof、mount epoch；TaskGroup只解码CPU artifact。
   按header估算源scratch和artifact的在途预算，完成而未release仍计入；shutdown/unmount取消并drain，无Plugin worker闭包。
3. Live Link Preview在全量接收时并行准备纹理，等待preview结果后发布Material并集中commit；完整源后台准备，GPU ready后按版本安全替换。
   snapshot/场景/mount改变使旧request失效。未知decoder失败遵循既有缺图行为且明确计数，不把原图失败当full-ready成功。
4. source保持原路径/内容proof；原图升级前禁止显式持久化，原图失败保留preview与可诊断状态。

## Validation / Acceptance Criteria

- CPU：512尺寸/长宽比、mip、sRGB/linear/HDR/DDS、未知格式/失败；取消/源变化/预算与过期结果不发布。
- 构建：只用cmake --build --preset build-debug，集中Editor/Plugin/相关smoke targets。
- 原生小fixture：全部几何、材质preview非占位与真实GPU ready；升级后绑定GUID不变、完整尺寸/像素恢复，取消/新snapshot不串图，保存门禁正确。
- 完成后记录source/zip/binary/evidence hash、进程与配置恢复，更新architecture及中文性能笔记；通过后进入P2 The Shed复测。

## Open Questions

首版同时加载preview与full的所有消费者绑定刷新和Save pending exact revision需重点审查；不使用原地修改已发布CPU snapshot规避版本发布。

## Outcomes（2026-12-16）

P1 受控 fixture 门槛通过。最终 `PS16-02/n3` 取消/替代与稳定 512 capture bracket PASS，`PS16-02/p` 原生升级/保存 PASS；
预览和原图各 3 个连续帧、各 12 个独立源颜色投影断言 PASS。Debug Plugin 窄修构建通过，CPU 39+57 项 smoke 已通过。
纹理发布后材质部分替换失败的门禁通过旧 snapshot 弱引用与实际消费者匹配，提交清理保留仍被引用的记录。
证明等级：CPU、原生结构/绑定、受控 albedo 像素、受控保存及取消。冻结预览捕获不证明正常路径最早首帧；该计时由 P2 继续。
