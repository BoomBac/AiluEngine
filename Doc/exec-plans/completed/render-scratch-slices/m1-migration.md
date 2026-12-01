# M1: scoped migration and correctness

## Implementation
1. 保存三份原源码及构建身份；构建固定优化诊断配置，采集 Graph / Scene Preparation 的 A。
2. Graph Compile 的三张表及嵌套 vector/set 使用同一函数级 Scratch resource。
3. gi_data_indices 使用 task-owned scope；prepared_materials 使用函数级 TLS Scratch。
4. Chunk 数组和输出数组使用专用 task arena；每个 Chunk 的 primitive 上界在调用线程计算并 reserve，完成全部预分配后再提交任务。
5. WaitHandle 数组保留所有提交结果；scope guard 在异常路径 join 已提交任务；正常路径 join、Get、按原 Chunk 顺序合并，之后才回收。
6. 保持持久成员容器和场景/材质语义。

## Validation and Acceptance Criteria
实际 Graph fixture 的 edge/pass/resource/usage oracle 通过；空图、重复依赖、失败/环路不留下 Scratch live allocation。
Chunk 延迟完成、Worker 异常/提交异常时先 join 后回收；合并顺序/primitive indices 与原结果相同，预留容量内不发生 Worker arena 分配。
相关 Debug 测试和 build-debug 通过，diff 只涉及所选切片与必要验证/文档。通过后才进入 M2。

## Acceptance
2026-11-30 本机验收通过：A/B 的 Engine/Editor/Player Debug 构建、各 52177 项 smoke 检查和实际 Debug prepare.1k 正常退出 PASS。
保留既有 Resource Lifetime 改动，只叠加 Scratch 差异。证据与本机 A 的三组完整 cohort 见 progress.md / results.md。
