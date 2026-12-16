# M4-P2：The Shed 分阶段就绪与剩余瓶颈

## Implementation / Scope

最新用户范围：跳过重新采集完整录制对照，继续无录制/轻量采样测试；先不管后台升级，专注预览就绪速度。
后续测试使用 `--preview-only`，测量结束条件为preview_ready，随后正常关闭自有进程；不为了本轮测试改变生产后台升级行为。
原图结束时间和post-refinement捕获不再是本轮验收门槛。完整录制旧基线作为有二进制漂移的参考，不能作严格单变量归因。

在 P1 定向门槛通过后，使用同一 The Shed 源、Debug Editor、隔离工程和既有 runner，分别记录触发至应用 End、
preview-ready 状态首次观测、原图升级结束及失败计数。优先采样，不凭理论收益继续改生产代码。
完整录制成本保留在 raw wall 内，不能从计时直接扣除。初次采样不并发 GPU capture，避免把捕获负载混入性能比较。

## Architecture Constraints / Non-goals

保持 Full Transfer、默认 bake 质量和源 blend 不变；不忽略缺图或提前 End。
状态 RPC 是 CPU owner 对 GPU-ready/Present 信号的观测上界，不自动等同最早显示帧。
88 次历史 EXR 缺图与新增失败分开比较，缺图不能记为性能收益。完整 M4、持久化全源与 shader parity 独立。

## Baseline / Relevant Files

用户确认旧 94.006s 来自另一台机器，不作为比较基线；本轮 `PS16-02/s/scene_0` 是当前机器的新基线。
源 `D:/Downloads/the_shed/the_shed.blend`。
`Test/BlenderLinkPerformance.py`、Plugin preview/status/diagnostics、P1 的独立像素脚本。
测试产物写短目录 `F:/AiluEngine/TestArtifacts/PS16-02/`，避免通用源复制临时路径超过 MAX_PATH。

## Validation / Acceptance Criteria

1. 原生 sender drained 和本次 Engine applied End，消息计数、run/PID、源 hash 关联通过；正常退出且共享配置恢复。
2. 报告 preview-ready 与 full-ready/已完成但有失败的区别，采样负载与轮询延迟明确记录；理论收益不写成实测。
3. 确认完整几何可操作与实际首帧图像证据后才判定 20s 目标；单次计时不声称稳定性能通过。
4. 根据诊断明确剩余瓶颈；若需要新优化，先更新本文件约束和独立验证条件。

## Known Follow-ups / Resume Protocol

先读 README/progress/本文件，核对正在运行的 owned PID 与证据目录，不重跑或覆盖已有证据。
最早显示帧的直接计时、通用长路径支持、全源视觉与离线重开继续单独跟踪。

## Baseline Results（当前机器，2026-12-16）

`PS16-02/s/scene_0`：i7-8700、12 logical processors、GTX 1050，Debug，Full recording + readiness RPC sampling，无 GPU capture。
运行使用的 EngineConfig、源码/插件 zip、二进制、source/recording hash 与 PID 见该目录 run/summary。

| 指标 | 本机单次基线 |
| --- | ---: |
| 触发至 sender report + Engine-applied End 确认 | 204.806s |
| 首次观测 preview_ready | 209.068s |
| 可处理纹理 refinement_settled | 457.193s |
| preview_texture_failures / refinement_failed | 84 / 0 |
| full_resolution_ready | false |
| Blender generation / export-and-drain | 123.932s / 123.935s |
| prepare peak running / reserved bytes | 4 / 1,099,560,336 B |

preview_ready 是 owner GPU-ready/Present 观测，不是最早显示帧；缺图未隐藏，不能称为完整源质量就绪。
CPU reservation 是估算额度，不是进程总内存或 GPU 占用。源复制/启动在触发前，触发后的录制、RPC 和准备成本保留在 raw wall。
录制 dependency hash 35.007s、copy 2.744s、geometry hash 13.027s 分别为已有包含/重叠阶段，不从总耗时直接扣除。
Engine End 前记录 Mesh Upsert 54.180s、derived data 28.414s、preview tick 21.837s、asset trim residency 33.206s，亦不可直接相加。
CPU worker 解码阶段尚未汇入主线程诊断。RPC 客户端重复写累计记录会干扰测量，需保留该条件并做独立轻量/无录制对照。

## Next Step / Acceptance

20s 门槛未通过，P2 保持 OPEN。下一步仍在 P2：先用同机、同源的 CPU decode/resize/mip 定向 probe 补足 worker 耗时；
再做 timing-only 对照明确录制成本，禁止把异机 94s 作为优化前值。
缩图 TRIANGLE 大比例过滤及保守估算造成大图独占是待测假设，不能在测量前描述为已确认根因；Mesh/producer 也需按本机区间处理。

## 当前小步：CPU Prepare Probe（已完成测试）

用户于 2026-12-16 要求实现完成后等待指令，之后明确授权“开始测试”；本步 smoke 与 probe 已完成，未扩展至完整 Editor/算法修改。

新增 `Test/TexturePrepareProbe.cpp`（显式 target `TexturePrepareProbe`，不加入默认测试聚合）。单个自有 CPU worker 激活线程局部 collector，
调用生产 `DecodeExternalPreview(512)` / `DecodeExternal`，每个 case 交替执行，最多 8 cases、每条路径最多 5 次。
Importer 新增 `texture.preview_resize`、`texture.filter_mips`、`texture.pack_artifact` 阶段，沿用已有 `texture.source_decode`，不修改算法。
源 proof 前后采用公共资产 SHA256/file-stamp helper、全新空 cache，并在外层保持只读 lease；单独记录 header estimate 和前后 hash。
这是一条受控 CPU probe，不测实际 AssetLoader 排队/owner 消费、GPU 上传或原生 Editor 临界路径，不把结果直接从 209s/457s 扣除。

输入为 UTF-8 JSON：`repeats` 和 `cases`；每个 case 包含 `name/path/sha256/srgb/width/height/expect_decode`。
启动参数为 `TexturePrepareProbe.exe <manifest.json> <fresh-F-artifact-directory>`；输出 `samples.json` 包含源 proof、尺寸、mip、
artifact 字节、估算预算、每次 wall 与阶段 inclusive us。文件缓存不清除，首次样本保留，不称冷缓存。

验证完成：原有预览/准备 smoke 分别39、56 checks PASS；8 cases x 2 paths x 3 repeats 共48 samples PASS，源 proof 独立复核不变。
案例包括真实4K颜色 sRGB/linear对照、真实4K法线、1K JPEG、4K非方形图、float DDS、RGBE HDR、已知失败 EXR。
数值见 progress 和性能笔记，证据 `PS16-03/analysis.json`。阶段为 inclusive wall，首轮保留、OS cache不受控，不能推导原生209s的精确组成。
下一步保持同机同二进制，按计划做 timing-only 单变量对照；本轮不修改过滤算法/预算，不自动启动下一轮整场景测试。
开始对照前核对实际 Editor/Engine/Plugin hash；若与 `s` 基线不同，应在同一部署二进制下补齐对照组，不把不同二进制的差异归因于录制开关。
上述补齐完整录制组要求已被用户明确豁免；本轮仅将 `nr` 与 `light` 的同二进制预览阶段进行对照。

## 当前小步：CPU Prepare Probe（实现后等待测试指令）

用户于 2026-12-16 要求本轮实现完成后等待指令再测试。不得自动运行 probe、smoke 或启动 Editor；新一轮测试须先收到用户指令。
本轮已在此要求前启动 Debug 编译，仅记录其完成状态，不执行构建出的程序。

新增 `Test/TexturePrepareProbe.cpp`（显式 target `TexturePrepareProbe`，不加入默认测试聚合）。单个自有 CPU worker 激活线程局部 collector，
调用生产 `DecodeExternalPreview(512)` / `DecodeExternal`，每个 case 交替执行，最多 8 cases、每条路径最多 5 次。
Importer 新增 `texture.preview_resize`、`texture.filter_mips`、`texture.pack_artifact` 阶段，沿用已有 `texture.source_decode`，不修改算法。
源 proof 前后采用公共资产 SHA256/file-stamp helper、全新空 cache，并在外层保持只读 lease；单独记录 header estimate 和前后 hash。
这是一条受控 CPU probe，不测实际 AssetLoader 排队/owner 消费、GPU 上传或原生 Editor 临界路径，不把结果直接从 209s/457s 扣除。

输入为 UTF-8 JSON：`repeats` 和 `cases`；每个 case 包含 `name/path/sha256/srgb/width/height/expect_decode`。
启动参数为 `TexturePrepareProbe.exe <manifest.json> <fresh-F-artifact-directory>`；输出 `samples.json` 包含源 proof、尺寸、mip、
artifact 字节、估算预算、每次 wall 与阶段 inclusive us。文件缓存不清除，首次样本保留，不称冷缓存。

测试批准后的最小验证：先运行原有预览/准备 smoke，再运行代表性 manifest，核验相同文件 sRGB/linear 对照与首轮/重复样本；
依据阶段数据决定下一步，当前不修改过滤算法/预算，不开始无录制整场景对照。
