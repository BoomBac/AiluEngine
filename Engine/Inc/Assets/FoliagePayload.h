#pragma once

#include "Framework/Common/Path.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Types.h"
#include "Scene/Components/FoliageComponents.h"
#include <span>

namespace Ailu
{
    inline constexpr u32 kFoliagePayloadMagic = 0x47464C41u; // "ALFG" little-endian
    inline constexpr u16 kFoliagePayloadVersion = 2u;
    inline constexpr u16 kFoliagePayloadLegacyVersion = 1u;
    inline constexpr u32 kFoliageInlineInstanceLimit = 2048u;

    // Versioned little-endian binary sidecar (.ailufoliage). Fields are written explicitly; no C++ object layout dump.
    AILU_API bool SerializeFoliagePayload(const ECS::FoliageComponent &component, Vector<u8> &out_bytes, u64 *out_hash = nullptr,
                                          String *error = nullptr);
    AILU_API bool DeserializeFoliagePayload(std::span<const u8> bytes, ECS::FoliageComponent &component, String *error = nullptr);
    // Loads only chunk/instance data for document-side hydration without touching AssetRef binding state.
    AILU_API bool ReadFoliagePayloadRuntimeData(std::span<const u8> bytes, u32 expected_layer_count,
                                                Vector<ECS::FoliageChunkDesc> &chunks, Vector<Render::FoliageInstanceData> &instances,
                                                f32 &chunk_size, String *error = nullptr);
    AILU_API u64 FoliagePayloadHash(std::span<const u8> bytes);
    AILU_API bool WriteFoliagePayloadFile(const Path &path, const ECS::FoliageComponent &component, u64 *out_hash = nullptr,
                                          String *error = nullptr);
    AILU_API bool ReadFoliagePayloadFile(const Path &path, ECS::FoliageComponent &component, String *error = nullptr);
}
