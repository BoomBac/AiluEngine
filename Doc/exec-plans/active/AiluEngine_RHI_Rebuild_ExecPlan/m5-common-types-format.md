# M5 — Common Types, Pixel Format & Capability Contract

> 状态：PASSED（D045 / D036）| 前置门禁：M4 PASSED | 实现f79a8a95 + ab0e45ab | 2026-11-01实测见progress.md；M6未启动

## Purpose

正式启动 API 现代化：将格式和 GPU 关键枚举变成无 DX12 依赖的公共 RHI 类型体系，定义清楚 FormatInfo、格式族、可变 View 格式与设备能力的边界。

## Scope

- 建 `Engine/Inc/RHI/Types/` 及稳定的 Format/Flags/CoreTypes 头。
- 迁移现有 `EALGFormat`、`ETextureFormat`、`ERenderTargetFormat` 到统一格式映射语义；保留 legacy Adapter。
- 定义 `FormatInfo`、Aspect、Block Compression、`FormatCapabilities`、Format Usage 查询接口。
- 将 DXGI Format 映射（Resource/View 分开）移到 DX12 Backend。

## Non-goals

本阶段不重写 Texture/Buffer 创建、不重写 Shader 编译和材质资产、不删除已有 `EALGFormat` 序列化读取；不一次改遍所有 `#include "Texture.h"` 的上层调用。

## Architecture Constraints

- `EPixelFormat` 不取 DXGI 枚举数值。
- `GetFormatInfo` 不混入硬件 capability；Device Query 与基础 FormatInfo 分离。
- DX12 Depth Resource 可用 typeless，Public View 必须 Typed+Aspect；不能简单把 Enum static_cast 成 DXGI。
- 所有业务特殊格式/压缩格式先做 inventory，再明确 Active/Legacy/Unsupported。
- 映射前比较旧序列化值与资产兼容，不修改旧存盘格式。

## Baseline

`AlgFormat.h` 当前 `#include "dxgiformat.h"` 且有 `ConvertToDXGIFormat`；`Texture.h` 同时定义高层 Format 枚举与 Legacy Desc；Backend 有 DXGI 使用者。详见 `contracts/type-inventory.md` 与 `contracts/format-contract.md`。

## Target Outcome

公共格式类型稳定；FormatInfo 元数据和 DX12 mapping 完整；错误 View 格式/未支持格式可诊断；纯 C++ include 不依赖 Windows SDK；旧资源创建路径通过 Adapter 工作。

## Relevant Files

- `Engine/Inc/Render/{AlgFormat.h,Texture.h,RenderConstants.h,PipelineState.h}`。
- `Engine/Inc/RHI/DX12/{D3DResource.h,D3DTexture.h,D3DGraphicsPipelineState.h}`及对应 `.cpp`。
- `Engine/Inc/Render/generated/`（只验证自动生成）。
- `contracts/{type-inventory.md,format-contract.md,validation-matrix.md,migration-map.md}`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M5**；M4 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T5.1 全量盘点（先审计再写代码）
1. `rg` 枚举全部 EALGFormat/ETextureFormat/ERenderTargetFormat 使用者及定义，导出 `format_inventory.csv`：枚举名、使用文件、用途、DX12 原生映射、是否存盘、是否实际创建成功。
2. 比对已有 `ConvertToDXGIFormat` switch 与枚举；Unknown/default 不得静默替代有效格式。测试先标出缺失格式与兼容问题。
3. 按 Color/Depth/Stencil/Compressed/Typeless/Video/Legacy 分类，定义第一批活跃 RHI `EPixelFormat`；旧格式不丢但允许 Legacy Adapter。

### T5.2 设计并冻结独立 Format 契约
1. 建 `Types/Format.h` 和 `FormatInfo.cpp`；固定格式的 block size、block extent、aspects、component kind、sRGB pair、format family。
2. 建 `ETextureUsage/EBufferUsage` 等 Flags 的公共声明和 bitwise 运算（具体 Desc 后阶段实现）；标明 `Render::ETextureUsage` 是材质术语不可混。
3. 在公共 Header 编译检查中引入“禁止 D3D12/DXGI 依赖”规则。

### T5.3 DX12 格式转换
1. 将 Native DXGI map 集中 `RHI/DX12/D3DFormat.cpp/.h`；Resource Format、Typed SRV/RTV/DSV/UAV 明确分通道。
2. 为 Depth24/32 与 stencil view 使用适配表，避免 Public Typeless 滥用；SRGB View 如需 reinterpretation 明确创建 flag。记录每种 format 对应 Create/View 能力。
3. 添加 `QueryFormatCapabilities` 后端 Adapter 和能力缓存；否定 case 返回稳定 Result/错误码。

### T5.4 兼容迁移与冻结
1. 旧 `EALGFormat` 类型和 serialized mapping 保留桥接函数，先改最小“创建边界”的参数转换。
2. 运行既有 RG/Texture/PSO 典型用例，并核对格式由旧系统流向新映射时无更改。
3. 冻结格式表、枚举名称、序列化迁移策略，记录不支持的枚举清单。

## Tests / Validation

| ID | 用例/动作 | 断言 |
|---|---|---|
| FMT-01 | 对全部活跃枚举执行双向显式映射 | 每一项恰好成功或返回 Unsupported，不静默 Unknown |
| FMT-02 | BC1/BC3/BC5/BC6H/BC7 各种 1/3/4/5/7 像素宽的 mip size | 按 block 而非 `w*h*bpp`，尾块正确 |
| FMT-03 | 线性与 SRGB 互换 Pair | 仅明确兼容族且允许的 CreateFlag 可产生 View |
| FMT-04 | D16/D24S8/D32/D32S8 depth-stencil | SRV/DSV 对应 native format/type 正确 |
| FMT-05 | 非法格式/能力不支持 | 返回错误并记录诊断，无资源创建 |
| FMT-06 | 旧纹理/渲染目标资产加载 | 资源格式值一致，能读取旧数据 |
| FMT-07 | 实机 DX12 Format Feature Query | 按设备实际 caps 判定，不用静态表替代 |
| FMT-08 | 公共头跨平台无 DXGI/D3D12 include | Windows + 纯 C++ Header 编译均通过 |
| FMT-09 | 典型颜色空间、HDR 和深度场景 | CRC/RMSE 在 M0 基线阈值内 |

## Acceptance Criteria

- [x] Format inventory 完整（包括旧资产/RenderGraph/Editor/PSO 的使用）。
- [x] 9 组 FMT 测试通过（20条硬件不支持的3D维度为明确负向证据）。
- [x] 公共头 DXGI 隔离确认；核心 Render/Texture 路径能编译；旧资源加载回归通过。
- [x] 提交稳定 Format 表、Mapping 表、FormatCaps、测试与日志；全部正确性门禁通过。

## Progress

执行者在 `progress.md` 记录 T5.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

将 `EALGFormat` 的数值变化视作存储格式迁移，而不是 rename；若用户决定沿用旧枚举名，也必须物理分离 DXGI 转换与格式 metadata。

## Surprises & Discoveries

可能发现 `DXGI_FORMAT` 某些枚举仅用于读取或仅用于某种 View。严格区分有效的 Asset 格式和用于创建的 Native Resource 格式。

## Known Follow-ups

ASTC/ETC / 多平面视频格式可明示 Unsupported、后续 backend 实现；M6 接入独立 sampler。
原冻结性能、冷启动与旧 sRGB/CPU 颜色编辑语义的具体边界见progress.md Known Follow-ups，不把本阶段GPU格式支持写成通用CPU像素编辑支持。

## Outcomes

M5 PASSED：69 typed格式与元数据、typed/resource/view映射、实际设备caps及legacy薄adapter已交付；旧162枚举序数/资产ABI不变。
完整Debug及Player编译、1660项纯类型检查、native Debug/GBV各640检查、100个旧v3 artifact、普通RG8/旧资产59个mip读回、
8项GBV回归、16轮M0黄金图与12个真实RenderThread DXR/Compute连续native帧通过，9文件恢复、无残留测试进程。
性能仍12项FAIL，按D036延期；不改变冻结阈值。证据根F:/AiluEngine/TestArtifacts/RHI_Rebuild/M5/2026-11-01/，详见progress.md。
拒绝路径另经ab0e45ab恢复基类记账；旧DLL RED、新DLL GREEN的五项增量、RG/Resize GBV和追加3D黄金图通过。
原16轮性能/黄金图与12帧DXR保留其98D7二进制标识；最终52853D DLL只修正记账顺序，不重标原始测量。
回退边界为本阶段实现f79a8a95、修正ab0e45ab及验收文档提交，原基线b412ed0b；保留原始证据及其他工作。M6未启动。

## Resume Protocol

本次停在M5 PASSED，不重复已通过矩阵、不进入M6。下一次实施指令再按README→progress→M6及其指定contracts恢复；整个计划仍在active。
