#include "Render/Features/SurfelLightingChanges.h"
#include <cassert>
#include <iostream>

using namespace Ailu;
using namespace Ailu::Render;

int main()
{
    SurfelLightingChanges changes;
    SurfelLightingSurface a{}, b{};
    a._entity = 1u; a._geometry = 1u; a._material = 1u; a._transform = BuildIdentityMatrix();
    a._bounds = AABB(Vector3f(-1.0f), Vector3f(1.0f));
    b = a; b._entity = 2u; b._bounds = AABB(Vector3f(100.0f), Vector3f(102.0f));
    Vector<SurfelLightingSurface> surfaces{a, b};
    UnifiedLightData light{};
    light._type = AL_UNIFIED_LIGHT_TYPE_POINT; light._range = 5.0f;
    Vector<UnifiedLightData> lights{light};
    assert(changes.Update(surfaces, lights, 1u, 10.0f)._reasons == 0u);
    std::swap(surfaces[0], surfaces[1]);
    assert(changes.Update(surfaces, lights, 1u, 10.0f)._reasons == 0u);
    ++surfaces[1]._material;
    auto domain = changes.Update(surfaces, lights, 1u, 10.0f);
    assert(domain._reasons == kSurfelChangeMaterial && !domain._global && domain._bounds.size() == 2u);
    assert(domain._bounds[0]._max.x == 11.0f && domain._bounds[0]._min.x == -11.0f);
    lights[0]._position.x = 20.0f;
    domain = changes.Update(surfaces, lights, 1u, 10.0f);
    assert(domain._reasons == kSurfelChangeLocalLight && !domain._global && domain._bounds.size() == 2u);
    assert(domain._bounds[0]._min.x == -15.0f && domain._bounds[1]._max.x == 35.0f);
    surfaces[1]._transform[0][3] = 0.01f;
    domain = changes.Update(surfaces, lights, 1u, 10.0f);
    assert(domain._global && domain._reasons == kSurfelChangeGeometry);
    surfaces.pop_back();
    assert(changes.Update(surfaces, lights, 1u, 10.0f)._global);
    lights[0]._type = AL_UNIFIED_LIGHT_TYPE_DIRECTIONAL;
    assert(changes.Update(surfaces, lights, 1u, 10.0f)._global);
    assert(changes.Update(surfaces, lights, 2u, 10.0f)._reasons == kSurfelChangeEnvironment);
    changes.Reset();
    assert(changes.Update(surfaces, lights, 2u, 10.0f)._reasons == 0u);
    SurfelLightingDomain many;
    for (u32 i = 0u; i < 17u; ++i) many.Add(a._bounds, 10.0f);
    assert(many._global && (many._reasons & kSurfelChangeOverflow) != 0u && many._bounds.empty());
    std::cout << "PASS: reorder, material locality, old/new light reach, remote visibility fallback, deletion, environment, reset, overflow\n";
}
