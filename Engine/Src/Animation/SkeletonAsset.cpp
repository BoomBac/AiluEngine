#include "Framework/Core/FnvHash.h"
#include "Animation/SkeletonAsset.h"

#include "pch.h"

namespace Ailu
{
    void SkeletonAsset::Rebuild()
    {
        _skeleton.Rebuild();

        constexpr u64 kOffsetBasis = 1469598103934665603ull;

        u64 hash = kOffsetBasis;
        for (const Joint &joint : _skeleton)
        {
            for (const char character : joint._name)
            {
                hash = Hash::Fnv1a64Byte(hash, static_cast<u8>(character));
            }
            hash ^= joint._parent;
            hash *= Hash::kFnv1a64Prime;
        }
        _layout_hash = hash;
    }
}
