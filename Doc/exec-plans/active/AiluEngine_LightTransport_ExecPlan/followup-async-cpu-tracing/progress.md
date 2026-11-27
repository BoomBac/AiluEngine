# Progress

## Current Milestone

M1 实现与自动验证完成。原计划 M7 独立验收状态不变；本补充未提交。

## Progress

- 已完成：独立 Jobs adapter、bounded sample chunks、显式并行 path/receiver API。
- 已完成：Feature accepted/pending/request ID、主线程发布、取消/失效及弱 owner 通知。
- 已完成：Inspector/RPC 全局实时进度与终态通知。
- 已完成：串并行/采样/RNG/进度、强制 pending 生命周期及隔离 Editor 验证。

## Decision Log

- 用户要求 Jobs 加速 CPU 追踪、Surfel 提交不等待、完成后通知，并补充实时进度条。
- 不使用会被主线程 Wait 帮助执行的整次 bake job；只排有界 leaf 与续排。
- 复用 EditorProgressService，不创建 Feature 到 Editor 的依赖。
- 保留串行 oracle；实际并行结果按确定的 point/chunk 顺序归约。

## Surprises & Discoveries

- JobSystem 的等待线程可执行队列任务，后台 coordinator 内嵌同步等待会让主线程重新阻塞。
- 全局进度服务 handle 可跨线程更新；实际 UI 和完成通知由 Editor 主线程现有逻辑显示。
- 高 spp 暴露 CPU path direct/indirect 原 float 长累计的舍入漂移；改为 double 汇总，既有容差不放宽，GPU 逐样本算法不改。

## Validation

源码 diff 检查通过。首轮修复 span 转换与日志宏分支错误后，完整 Debug 构建已通过。
真实 Feature 场景（14点）及生命周期/完成取消通知次数通过；旧 Surfel 26项、Path 302项、Irradiance 55项与8组收敛、EditorProgressSmoke 通过。
首次 Jobs 对照发现 path direct/indirect 统计串行用 float 长累计导致分块舍入超原容差；改 CPU 归约为 double 后，最终完整 Debug exit0（`build-debug-final-06.log`）。
`jobs-final-02/cpu-jobs.json`：24 checks / 0 failures；radiance/partition 和最后 RNG/scatter 对照通过；非零异步 Surfel 对照串行 oracle 通过。
最终复验 Path 302项、PathState 16项及真实 Feature 场景通过（`regression-final-results.json`）。
Debug 固定65,536 samples、4 workers、3次中位数：串行1449.3025 ms，并行431.9158 ms，3.3555×；仅诊断，不代表 Release/整帧性能。
Editor 首轮缺项目 AssetDatabase，第二轮因旧脚本只在 submit 存在的 geometry_stable 字段误用于 status 失败；原失败证据保留。
第三轮 `editor-run-03/evidence/validation.json` Pass：32点×16,384 spp=524,288 samples；fill RPC 211 ms 返回 accepted；
4次进度增长记录，首个65,024、最后524,288；运行中 RPC 响应和渲染帧推进均有观察。
三模式、数值导出、重复确定性、失败保留旧结果、Reset、runtime上传就绪/计数及主题RPC往返通过。
隔离 Editor 已退出；8项仓库临时配置/日志均恢复且 hash 核对通过。
原生进度条像素/真实点击/双主题视觉验收未执行；本次证明线程安全计数、真实主循环推进及业务完成，不冒称视觉验收。

## Blockers / Next Step

无 blocker 或后台运行待接管。恢复原计划 M7 独立验收时读取本补充及 `validation-final.json`，不得复用早期无源码变化的 M7 声明。

## Outcomes

已交付 Jobs CPU 追踪、异步 Surfel 请求/完成通知及全局实时进度。采样无同步等待；owner-thread snapshot/BVH 准备及 ready 后既有 render 资源发布同步仍保留。
Advanced CPU glass/MNEE 仍按用户要求排除。证据根：`F:/AiluEngine/TestArtifacts/LightTransport_AsyncCpu_20261127_01/`。
