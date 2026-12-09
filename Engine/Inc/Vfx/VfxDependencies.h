#pragma once

#include "Assets/AssetReferences.h"
#include "Vfx/VfxCodec.h"
#include <functional>

namespace Ailu
{
    class AssetDatabase;
    class AssetStorage;

    struct VfxChildGraphLimits
    {
        u32 _max_depth = 4u;
        u32 _max_nodes = 256u;
        u32 _max_edges = 1024u;
    };

    // Resolver is borrowed for this call only. It must return CPU descriptions without loading renderer/GPU resources or starting simulation.
    using VfxDescriptionResolver = std::function<bool(const Guid &, VfxEffectDesc &, String &)>;

    // Pure typed extraction. OptionalRuntime retains package closure without eagerly loading child or renderer resources.
    AILU_API Vector<AssetReference> CollectVfxAssetReferences(const VfxEffectDesc &description);
    AILU_API Vector<AssetDependency> CollectVfxAssetDependencies(const VfxEffectDesc &description);
    AILU_API bool ValidateVfxChildGraph(const Guid &root_guid, const VfxEffectDesc &candidate, const VfxDescriptionResolver &resolver,
                                      VfxCodecResult *result = nullptr, const VfxChildGraphLimits &limits = {});

    // Exact immutable document bytes; no Catalog, Registry, runtime Objects or GPU access. Output remains unchanged on failure.
    AILU_API bool DecodeVfxAssetDocument(StringView document_json, const Guid &expected_guid, VfxEffectDesc &description,
                                       VfxCodecResult *result = nullptr);
    // Owner-thread Catalog lookup and CPU-only file read. It never calls LoadSnapshot or resolves renderer dependencies.
    AILU_API bool ReadVfxAssetDescription(const AssetDatabase &database, const AssetStorage &storage, const Guid &guid,
                                        VfxEffectDesc &description, String &error);
}// namespace Ailu
