#pragma once
#include "Assets/TextureArtifact.h"
#include "Framework/Interface/IParser.h"
namespace Ailu
{
    class AILU_API TextureImporter final
    {
    public:
        bool Import(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact);
        // Decode external 2D sources without asset resizing/compression. Preserve DDS formats/authored mips;
        // generate missing mip chains on request. HDR/float data stays linear; cube/array/volume inputs reject.
        static bool DecodeExternal(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact);
        // Decode raw RGBA8 pixels without color-space conversion, resizing, compression or GPU allocation.
        static bool DecodeRgba8(const WString &source_path, TextureArtifact &out_artifact);
    };
}
