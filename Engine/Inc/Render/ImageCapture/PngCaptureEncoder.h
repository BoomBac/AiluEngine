#pragma once

#include "Render/ImageCapture/ImageCaptureEncoder.h"

namespace Ailu::Render
{
// 把抓帧结果写成 8bit PNG，便于直接看图和做像素统计。
// HDR float 可使用 Reinhard；线性 UNORM 只编码为 sRGB，已编码的 sRGB 8bit 颜色直接保留。
class AILU_API PngCaptureEncoder final : public ImageCaptureEncoder
{
public:
    explicit PngCaptureEncoder(bool tone_map_hdr = true) : _tone_map_hdr(tone_map_hdr) {}
    bool Encode(const ImageCaptureCpuImage &image, const WString &file_path, String &error) override;
private:
    bool _tone_map_hdr = true;
};
} // namespace Ailu::Render
