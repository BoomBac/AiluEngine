#pragma once

#include "Assets/VolumeTextureFile.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/Path.h"
#include <atomic>

#include "Framework/Math/Matrix.hpp"
namespace Ailu
{
    namespace Render { class Texture3D; }

    // Load/inspect the project-owned native payload. Runtime does not load OpenVDB.
    AILU_API bool ReadVolumeTextureMetadata(const Path &path, VolumeTextureFile::Metadata &metadata, String &error);
    AILU_API Ref<Render::Texture3D> CreateVolumeTexture(const VolumeTextureFile::Metadata &metadata,
                                                      const std::vector<u16> &pixels);
    // A center-pivot Blender Z-up volume mapped into the entity's Y-up coordinate system.
    // Returns the 3 inverse affine rows and, optionally, the eight exact world box corners.
    AILU_API bool BuildVolumeTexturePlacement(const VolumeTextureFile::Metadata &metadata,
        const Math::Matrix4x4f &local_to_world, std::array<Math::Vector4f, 3> &world_to_uvw,
        std::array<Math::Vector3f, 8> *corners = nullptr);
    // Launches the optional trusted tool stored beside the application executable (Windows Editor).
    AILU_API bool ConvertVdbVolumeTexture(const Path &input, const Path &output, String &error,
                                          const std::atomic_bool *cancelled = nullptr);
}
