#pragma once

#include "Framework/Math/ALMath.hpp"
#include "Scene/SceneLifetimeReference.h"
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace Ailu::Render
{
    struct SurfelSurfaceInput
    {
        u64 _entity = 0u;
        u32 _submesh = 0u;
        u32 _primitive_index = 0u;
        u32 _surface_kind = 0u;
        u64 _geometry_revision = 0u;
        Matrix4x4f _local_to_world{};
    };

    struct SurfelOwnerData
    {
        Matrix4x4f _local_to_world{};
        Matrix4x4f _world_to_local{};
        u32 _generation = 0u;
        u32 _transform_revision = 0u;
        u32 _valid = 0u;
        f32 _radius_scale = 0.0f;
        u32 _entity_index = 0u;
        u32 _entity_generation = 0u;
        u32 _submesh = 0u;
        u32 _padding = 0u;
    };
    static_assert(sizeof(SurfelOwnerData) == 160u);

    // Feature-owned CPU map. Slots are addresses; generations are identity. Scene tokens never retain a Scene.
    class AILU_API SurfelSurfaceOwners
    {
    public:
        bool Update(const std::weak_ptr<SceneManagement::SceneLifetimeReference> &scene, std::span<const SurfelSurfaceInput> inputs,
                    u32 primitive_count);
        const std::vector<SurfelOwnerData> &Owners() const { return _owners; }
        const std::vector<Vector2UInt> &PrimitiveOwners() const { return _primitive_owners; }

    private:
        struct Entry
        {
            u32 _slot = 0u;
            u64 _geometry_revision = 0u;
            bool _seen = false;
        };
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
        std::map<std::pair<u64, u64>, Entry> _entries;
        std::vector<SurfelOwnerData> _owners{1}; // Slot zero is invalid, including a cleared identity attachment.
        std::vector<Vector2UInt> _primitive_owners;
        std::vector<u32> _free_slots;
    };
}
