# M1 — Implementation and static integration

## Implementation
- Root：Utils/Shader 比较语义、JSON读取、资产 importer 版本、共享 hash/资产读写、ResourceMgr helper、Framework 死代码与 CMake。
- RHI：P0-3 与 Render/RHI 的 P1-1/P1-2；保持 descriptor、root signature 和 GPU lifetime。
- Editor UI：P1-4、UI 范围死代码与 ResourceBrowser cache owner。
- Automation：P0-2/P1-5、JSON与参数helper、Debug harness 边界、测试客户端迁移。
- 任何审计结论都以当前引用和实现复核；保留理由加入 progress。

## Acceptance Criteria
所有改动完成逐项复核；无未解决的共享文件冲突；静态引用/源清单检查通过；git diff --check 通过。
此阶段不以编译作为门槛，构建与行为验收统一放在 M2，避免重复中间编译。

## Validation
已通过核心独立静态复核、死头引用与 CMake 清单核对、RHI 边界检查和 git diff --check。编译与行为结果转 M2。
