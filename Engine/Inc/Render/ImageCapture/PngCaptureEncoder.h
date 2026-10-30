#pragma once

#include "Render/ImageCapture/ImageCaptureEncoder.h"

namespace Ailu::Render
{
// 把抓帧结果写成 8bit PNG，便于直接看图和做像素统计。
// 默认使用 Reinhard 色调映射；已完成合成的 LDR UI 可关闭映射，直接将线性颜色编码为 sRGB。
class PngCaptureEncoder final : public ImageCaptureEncoder
{
public:
    explicit PngCaptureEncoder(bool tone_map_hdr = true) : _tone_map_hdr(tone_map_hdr) {}
    bool Encode(const ImageCaptureCpuImage &image, const WString &file_path, String &error) override;
private:
    bool _tone_map_hdr = true;
};
} // namespace Ailu::Render
