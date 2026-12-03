# M1 — Coordinated migrations

## Scope / Implementation
1. 将 ResourceMgr 外部纹理入口接到 TextureImporter，验证格式、mip、cube/HDR/sRGB 与错误路径后删除旧 parser 家族。
2. 内置资产/模板依赖枚举迁移，Shader kNever 与工具注释拼写同步，必要时提供离线资产迁移入口。
3. 核实 runtime resource / persistent asset ownership。发布回调、稳定 Asset 指针和共享别名需要独立设计，公开注册迁移转 M2；M1 不留半迁移接口。
4. 将 Player benchmark fixture 改为 manifest_v1，随后删除 loose_compat 与失效旧 comparator。
5. 查明 Mesh 默认材质黑色原因并修复；专项捕获生产 WireFramePass。不得把未查明的现象定性为既有缺陷。

## Validation / Acceptance Criteria
- 针对性静态检查和脚本单测通过；资产迁移可重复运行且无二次修改。
- 一次集中 build-debug；失败只补编受影响目标，记录关键问题。
- 外部纹理烟测覆盖真实解码数据；SDK 注册冲突/释放/handle 生命周期随 M2 验收。
- manifest_v1 Player fixture 实际启动并验证；保留准确的失败/未运行状态。
- 预览双主题与线框真实图像验证；恢复临时状态、只关闭本任务进程。
- 审阅 diff、更新 progress 后才能进入后续 milestone。

## Current acceptance
2026-12-02 恢复后的实现、Debug、CPU、离屏渲染、双主题原生预览和最终 paired Player 运行验收通过，
详细证据见 [M1 恢复验收](m1-resume-validation.md)。后续通过独立 Git 对象缓存完成最终 diff 审阅和格式检查，M1 已通过，进入 M2。
