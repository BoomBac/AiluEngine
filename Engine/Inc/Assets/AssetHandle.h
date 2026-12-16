#pragma once

#include "Assets/AssetArtifact.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"

#include <limits>
#include <optional>

namespace Ailu
{
    class Object;
    class AssetRegistry;
    struct AssetRegistryLifetime;

    inline constexpr u32 kInvalidAssetSlotIndex = std::numeric_limits<u32>::max();

    enum class EAssetLoadState : u8 { kUnloaded, kQueued, kLoading, kReady, kReloading, kFailed };
    enum class EAssetUpdateReason : u8
    {
        kInitialLoad, kSourceChanged, kImportSettingChanged, kDependencyChanged, kManualReimport, kArtifactChanged, kEvicted,
    };

    // Owner-group runtime observations. Unmeasured values remain empty; eviction preserves these until identity removal.
    struct AssetLoadMetrics
    {
        std::optional<EAssetUpdateReason> _last_load_reason;
        std::optional<f64> _last_load_duration_ms;
        std::optional<u64> _artifact_hit_count;
        std::optional<u64> _artifact_miss_count;
    };

    struct AILU_API AssetRegistryReadState
    {
        Guid _guid = Guid::EmptyGuid();
        u64 _revision = 0u;
        u64 _requested_revision = 0u;
        u32 _slot_generation = 0u;
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
        bool _last_update_failed = false;
        String _last_error;
        AssetArtifactKey _artifact_key;
    };

    struct AILU_API AssetHandleBase
    {
        [[nodiscard]] bool IsValid() const;
        [[nodiscard]] Ref<const Object> Resolve() const;
        // Thread-safe acquisition does not grant permission to mutate a payload on arbitrary threads.
        [[nodiscard]] Ref<Object> ResolveMutableSnapshot() const;
        [[nodiscard]] AssetRegistryReadState ReadState() const;
        [[nodiscard]] u64 GetRevision() const;
        u32 _index = kInvalidAssetSlotIndex;
        u32 _slot_generation = 0u;
    protected:
        Weak<AssetRegistryLifetime> _lifetime;
        friend class AssetRegistry;
    };

    template<typename T>
    class AssetHandle final : public AssetHandleBase
    {
    public:
        AssetHandle() = default;
        explicit AssetHandle(const AssetHandleBase &handle) : AssetHandleBase(handle) {}
        [[nodiscard]] Ref<const T> Resolve() const { return std::dynamic_pointer_cast<const T>(AssetHandleBase::Resolve()); }
        [[nodiscard]] Ref<T> ResolveMutableSnapshot() const
        {
            return std::dynamic_pointer_cast<T>(AssetHandleBase::ResolveMutableSnapshot());
        }
    };

    template<typename T>
    struct SoftAssetRef
    {
        Guid _guid = Guid::EmptyGuid();
        [[nodiscard]] bool IsAssigned() const { return !_guid.IsEmpty(); }
    };
}
