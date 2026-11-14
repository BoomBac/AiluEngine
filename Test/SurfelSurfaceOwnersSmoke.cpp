#include "Render/Features/SurfelSurfaceOwners.h"
#include "Scene/Entity.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

using namespace Ailu;
using namespace Ailu::Render;

int main()
{
    auto scene_a = std::make_shared<SceneManagement::SceneLifetimeReference>();
    auto scene_b = std::make_shared<SceneManagement::SceneLifetimeReference>();
    SurfelSurfaceOwners owners;
    SurfelSurfaceInput a{};
    a._entity = (u64{3} << 32u) | 17u;
    a._geometry_revision = 90u;
    a._local_to_world = BuildIdentityMatrix();
    auto b = a;
    b._entity = (u64{5} << 32u) | 18u;
    b._primitive_index = 1u;
    auto submesh = a;
    submesh._submesh = 1u;
    submesh._primitive_index = 2u;
    auto skinned = a;
    skinned._surface_kind = 1u;
    skinned._primitive_index = 3u;
    std::vector<SurfelSurfaceInput> inputs{a, b, submesh, skinned};
    assert(owners.Update(scene_a, inputs, 4u));
    const auto initial = owners.PrimitiveOwners();
    for (u32 i = 0; i < 4u; ++i) for (u32 j = i + 1; j < 4u; ++j) assert(initial[i].x != initial[j].x);
    assert(!owners.Update(scene_a, inputs, 4u));
    std::swap(inputs[0]._primitive_index, inputs[1]._primitive_index);
    assert(owners.Update(scene_a, inputs, 4u));
    assert(owners.PrimitiveOwners()[1] == initial[0] && owners.PrimitiveOwners()[0] == initial[1]);
    inputs[0]._local_to_world[0][0] = 2.0f;
    inputs[0]._local_to_world[1][1] = 3.0f;
    inputs[0]._local_to_world[2][2] = 4.0f;
    assert(owners.Update(scene_a, inputs, 4u));
    const auto &scaled = owners.Owners()[initial[0].x];
    assert(scaled._generation == initial[0].y && scaled._transform_revision == 2u);
    assert(std::abs(scaled._world_to_local[0][0] - 0.5f) < 1e-6f);
    assert(std::abs(scaled._world_to_local[1][1] - 1.0f / 3.0f) < 1e-6f);
    assert(std::abs(scaled._radius_scale - std::sqrt(29.0f)) < 1e-6f);
    ++inputs[0]._geometry_revision;
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[1].y != initial[0].y);
    const auto old_skin = owners.PrimitiveOwners()[3];
    ++inputs[3]._geometry_revision;
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[3].x == old_skin.x && owners.PrimitiveOwners()[3].y != old_skin.y);
    inputs[0]._local_to_world[0][0] = -2.0f;
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[1].x == 0u && owners.Owners()[initial[0].x]._valid == 0u);
    inputs[0]._local_to_world[0][0] = 0.0f;
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[1].x == 0u);
    inputs[0]._local_to_world[0][0] = std::numeric_limits<float>::quiet_NaN();
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[1].x == 0u);
    inputs[0]._local_to_world = BuildIdentityMatrix();
    owners.Update(scene_a, inputs, 4u);
    assert(owners.PrimitiveOwners()[1].x != 0u);
    const auto before_scene = owners.PrimitiveOwners()[1];
    owners.Update(scene_b, inputs, 4u);
    const auto after_scene = owners.PrimitiveOwners()[1];
    assert(after_scene != before_scene);
    owners.Update(scene_a, {}, 0u);
    for (const auto &owner : owners.Owners()) assert(owner._valid == 0u);
    Vector2UInt previous{};
    ECS::Register registry;
    std::map<u32, ECS::Entity> last_handles;
    u32 reuse_count = 0u;
    u32 creation_count = 0u;
    while (reuse_count < 600u)
    {
        assert(++creation_count < 6000u);
        const auto entity = registry.Create();
        assert(registry.IsAlive(entity));
        const auto [handle_it, inserted] = last_handles.try_emplace(ECS::EntityIndex(entity), entity);
        if (!inserted)
        {
            assert(entity != handle_it->second && !registry.IsAlive(handle_it->second));
            ++reuse_count;
            handle_it->second = entity;
        }
        a._entity = entity;
        owners.Update(scene_a, std::span(&a, 1u), 1u);
        const auto identity = owners.PrimitiveOwners()[0];
        assert(identity.x != 0u && identity != previous);
        assert(owners.Owners()[identity.x]._entity_generation == ECS::EntityGeneration(entity));
        registry.Destroy(entity);
        assert(!registry.IsAlive(entity));
        owners.Update(scene_a, {}, 0u);
        assert(owners.Owners()[identity.x]._valid == 0u);
        previous = identity;
    }
    assert(owners.Owners().size() == 5u); // Bounded by peak simultaneous owners, not lifetime churn.
    owners.Update(scene_a, std::span(&a, 1u), 1u);
    std::weak_ptr<SceneManagement::SceneLifetimeReference> expired = scene_a;
    scene_a.reset();
    owners.Update(expired, std::span(&a, 1u), 1u);
    assert(owners.PrimitiveOwners()[0].x == 0u);
    for (const auto &owner : owners.Owners()) assert(owner._valid == 0u);
    std::cout << "PASS: " << reuse_count << " actual ECS reuse cycles (" << creation_count
              << " creates), reorder/instances/submeshes/component kinds, revisions, scale, invalid transforms, scene lifetime\n";
}
