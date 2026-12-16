#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Vector.hpp"
#include "generated/SceneStreamingTypes.gen.h"

namespace Ailu
{
    using Math::Vector3f;

    class FArchive;

    enum class EEntityStreamingPolicy : u8
    {
        kAlwaysLoaded = 0u,
        kDistance = 1u,
        kManual = 2u,
        kInherit = 3u
    };

    ASTRUCT()
    struct AILU_API SceneStreamingBudget
    {
        GENERATED_BODY()

    public:
        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        inline static const String kDefaultPolicy = "_default_policy";
        inline static const String kMaxConcurrentGroups = "_max_concurrent_groups";
        inline static const String kMaxEntityCreations = "_max_entity_creations_per_frame";
        inline static const String kMaxEntityDestructions = "_max_entity_destructions_per_frame";
        inline static const String kIntegrationBudget = "_integration_budget_ms";
        inline static const String kScanInterval = "_scan_interval_seconds";
        inline static const String kDefaultLoadDistance = "_default_load_distance";
        inline static const String kDefaultUnloadDistance = "_default_unload_distance";
        APROPERTY()
        u8 _default_policy = static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded);
        APROPERTY()
        u32 _max_concurrent_groups = 8u;
        APROPERTY()
        u32 _max_entity_creations_per_frame = 32u;
        APROPERTY()
        u32 _max_entity_destructions_per_frame = 64u;
        APROPERTY()
        f32 _integration_budget_ms = 1.0f;
        APROPERTY()
        f32 _scan_interval_seconds = 0.2f;
        APROPERTY()
        f32 _default_load_distance = 100.0f;
        APROPERTY()
        f32 _default_unload_distance = 130.0f;
    };

    ASTRUCT()
    struct AILU_API EntityStreamingSettings
    {
        GENERATED_BODY()

    public:
        inline static const String kPolicy = "_policy";
        inline static const String kWorldBoundsMin = "_world_bounds_min";
        inline static const String kWorldBoundsMax = "_world_bounds_max";
        inline static const String kBoundsValid = "_bounds_valid";
        inline static const String kLoadDistance = "_load_distance";
        inline static const String kUnloadDistance = "_unload_distance";
        inline static const String kUseSceneDistances = "_use_scene_distances";

        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        APROPERTY()
        u8 _policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
        APROPERTY()
        Vector3f _world_bounds_min = Vector3f::kZero;
        APROPERTY()
        Vector3f _world_bounds_max = Vector3f::kZero;
        APROPERTY()
        bool _bounds_valid = false;
        APROPERTY()
        f32 _load_distance = 100.0f;
        APROPERTY()
        f32 _unload_distance = 130.0f;
        APROPERTY()
        bool _use_scene_distances = true;

        EEntityStreamingPolicy Policy() const { return static_cast<EEntityStreamingPolicy>(_policy); }
    };

    ASTRUCT()
    struct AILU_API SceneStreamingConfigurationGroup
    {
        GENERATED_BODY()

    public:
        inline static const String kGuid = "_guid";
        inline static const String kName = "_name";
        inline static const String kSettings = "_settings";
        inline static const String kRootGuids = "_root_guids";

        void Serialize(FArchive &ar);

        void Deserialize(FArchive &ar);

        APROPERTY()
        Guid _guid = Guid::EmptyGuid();
        APROPERTY()
        String _name;
        APROPERTY()
        EntityStreamingSettings _settings;
        APROPERTY()
        Vector<Guid> _root_guids;
    };

}// namespace Ailu
