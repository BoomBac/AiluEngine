#pragma once
#include "Assets/TextureArtifact.h"
#include "Framework/Interface/ImportSettings.h"
namespace Ailu
{
    class AILU_API TextureImporter final
    {
    public:
        bool Import(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact);
        // Decode external 2D sources without asset resizing/compression. Preserve DDS formats/authored mips;
        // generate missing mip chains on request. HDR/float data stays linear; cube/array/volume inputs reject.
        static bool DecodeExternal(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact);
        // CPU-only base-image preview; downsize before generating mips, never upscale or recompress DDS.
        // Uses the same color/data/normal interpretation as DecodeExternal; float formats remain linear.
        // max_dimension must be 1..16384 (the progressive receiver uses 512). Authored DDS mips are replaced.
        // Each caller owns its output; may run on decode workers, with no GPU/asset publication. Source decode scratch is not bounded by preview size.
        static bool DecodeExternalPreview(const WString &source_path, const TextureImportSetting &setting, u32 max_dimension, TextureArtifact &out_artifact);
        // Header-only admission estimate for CPU decode scratch + artifact copies (0 = full quality); unknown/oversized inputs reject.
        // Conservative scheduling weight, not a hard bound on codec internals/OS commit. Revalidate source identity before decoding.
        // Integer WIC previews account for RGBA8 workspace; nonintegral/other-format filtering and originals keep legacy headroom.
        // Measured 1K/2K/4K square scanline HALF ZIP/DWAA EXR -> 512 previews account for direct RGBA32F decode; other EXR paths keep legacy headroom.
        static bool EstimateExternalDecodeMemory(const WString &source_path, const TextureImportSetting &setting, u32 max_dimension, u64 &out_peak_bytes);
        // Decode raw RGBA8 pixels without color-space conversion, resizing, compression or GPU allocation.
        static bool DecodeRgba8(const WString &source_path, TextureArtifact &out_artifact);
    };
}
