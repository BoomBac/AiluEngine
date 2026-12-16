#include "Framework/Math/BVHBuilder.h"
#include "Render/LightTransport/CpuTraceScene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr double kDegenerateRelativeAreaSquared = 1e-24;
        constexpr double kParallelRelativeTolerance = 1e-8;
        constexpr double kBarycentricTolerance = 1e-7;

        bool IsFinite(const float2 &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y);
        }

        bool IsFinite(const float3 &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        std::array<double, 3> CrossDouble(const std::array<double, 3> &left, const std::array<double, 3> &right);
        double DotDouble(const std::array<double, 3> &left, const std::array<double, 3> &right);
        double LengthSquaredDouble(const std::array<double, 3> &value);

        double DotDouble(const float3 &left, const float3 &right)
        {
            return DotDouble(std::array<double, 3>{left.x, left.y, left.z},
                             std::array<double, 3>{right.x, right.y, right.z});
        }

        std::array<double, 3> CrossDouble(const float3 &left, const float3 &right)
        {
            return CrossDouble(std::array<double, 3>{left.x, left.y, left.z},
                               std::array<double, 3>{right.x, right.y, right.z});
        }

        double LengthSquaredDouble(const float3 &value)
        {
            return LengthSquaredDouble(std::array<double, 3>{value.x, value.y, value.z});
        }

        std::array<double, 3> SubtractDouble(const float3 &left, const float3 &right)
        {
            return {double(left.x) - right.x, double(left.y) - right.y, double(left.z) - right.z};
        }

        std::array<double, 3> CrossDouble(const std::array<double, 3> &left, const std::array<double, 3> &right)
        {
            return {left[1] * right[2] - left[2] * right[1], left[2] * right[0] - left[0] * right[2],
                    left[0] * right[1] - left[1] * right[0]};
        }

        double DotDouble(const std::array<double, 3> &left, const std::array<double, 3> &right)
        {
            return left[0] * right[0] + left[1] * right[1] + left[2] * right[2];
        }

        double LengthSquaredDouble(const std::array<double, 3> &value)
        {
            return DotDouble(value, value);
        }

        bool IsFinite(const CpuTraceLight &light)
        {
            return IsFinite(light._position) && IsFinite(light._direction) && IsFinite(light._radiance) &&
                   IsFinite(light._shape_u) && IsFinite(light._shape_v) && std::isfinite(light._range) &&
                   light._range >= 0.0f && std::isfinite(light._radius_or_sun_angle) &&
                   light._radius_or_sun_angle >= 0.0f && std::isfinite(light._spot_angle_scale) &&
                   std::isfinite(light._spot_angle_offset) && std::isfinite(light._selection_pmf) && light._selection_pmf >= 0.0f;
        }

        bool IntersectBounds(const AABB &bounds, const CpuTraceRay &ray, float max_t)
        {
            double t_near = ray._t_min;
            double t_far = std::min(double(ray._t_max), double(max_t));
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                const double origin = ray._origin[axis];
                const double direction = ray._direction[axis];
                const double minimum = bounds._min[axis];
                const double maximum = bounds._max[axis];
                if (direction == 0.0)
                {
                    if (origin < minimum || origin > maximum)
                        return false;
                    continue;
                }
                const double inverse_direction = 1.0 / direction;
                const double first = (minimum - origin) * inverse_direction;
                const double second = (maximum - origin) * inverse_direction;
                t_near = std::max(t_near, std::min(first, second));
                t_far = std::min(t_far, std::max(first, second));
                if (t_far < t_near)
                    return false;
            }
            return t_far >= ray._t_min && t_near <= t_far;
        }

        struct TriangleIntersection
        {
            float _t;
            float2 _barycentrics;
        };

        bool IntersectTriangle(const CpuTraceTriangle &triangle, const CpuTraceRay &ray, float max_t,
                               TriangleIntersection &intersection)
        {
            const float3 &position_a = triangle._positions[0];
            const float3 &position_b = triangle._positions[1];
            const float3 &position_c = triangle._positions[2];
            const auto edge_ab = SubtractDouble(position_b, position_a);
            const auto edge_ac = SubtractDouble(position_c, position_a);
            const std::array<double, 3> direction{ray._direction.x, ray._direction.y, ray._direction.z};
            const auto p = CrossDouble(direction, edge_ac);
            const double determinant = DotDouble(edge_ab, p);
            const double triangle_normal_length = std::sqrt(LengthSquaredDouble(CrossDouble(edge_ab, edge_ac)));
            if (!std::isfinite(determinant) || !std::isfinite(triangle_normal_length) || triangle_normal_length == 0.0 ||
                std::abs(determinant) <= kParallelRelativeTolerance * triangle_normal_length)
                return false;

            const double inverse_determinant = 1.0 / determinant;
            const auto offset = SubtractDouble(ray._origin, position_a);
            double barycentric_u = DotDouble(offset, p) * inverse_determinant;
            const auto q = CrossDouble(offset, edge_ab);
            double barycentric_v = DotDouble(direction, q) * inverse_determinant;
            const double barycentric_w = 1.0 - barycentric_u - barycentric_v;
            if (barycentric_u < -kBarycentricTolerance || barycentric_v < -kBarycentricTolerance ||
                barycentric_w < -kBarycentricTolerance)
                return false;

            const double t = DotDouble(edge_ac, q) * inverse_determinant;
            const double upper_bound = std::min(double(ray._t_max), double(max_t));
            if (!std::isfinite(t) || t < ray._t_min || t >= upper_bound)
                return false;

            barycentric_u = std::clamp(barycentric_u, 0.0, 1.0);
            barycentric_v = std::clamp(barycentric_v, 0.0, 1.0);
            const double barycentric_sum = barycentric_u + barycentric_v;
            if (barycentric_sum > 1.0)
            {
                barycentric_u /= barycentric_sum;
                barycentric_v /= barycentric_sum;
            }
            intersection._t = static_cast<float>(t);
            intersection._barycentrics = float2(static_cast<float>(barycentric_u), static_cast<float>(barycentric_v));
            return std::isfinite(intersection._t);
        }

        bool IsRayValid(const CpuTraceRay &ray)
        {
            if (!IsFinite(ray._origin) || !IsFinite(ray._direction) || !std::isfinite(ray._t_min) ||
                std::isnan(ray._t_max) || ray._t_min < 0.0f || ray._t_max <= ray._t_min || ray._mask == 0u)
                return false;
            const double direction_length_squared = LengthSquaredDouble(ray._direction);
            return std::isfinite(direction_length_squared) && std::abs(direction_length_squared - 1.0) <= 1e-3;
        }
    }

    bool CpuTraceScene::Build(const CpuTraceSceneInput &input, String &error)
    {
        auto fail = [&error](const char *message)
        {
            error = message;
            return false;
        };
        if (input._triangles.size() > static_cast<size_t>(std::numeric_limits<i32>::max()))
            return fail("Triangle count exceeds BVH index range");

        CpuTraceScene candidate;
        candidate._snapshot_revision = input._snapshot_revision;
        candidate._materials.assign(input._materials.begin(), input._materials.end());
        candidate._lights.assign(input._lights.begin(), input._lights.end());
        candidate._triangles.assign(input._triangles.begin(), input._triangles.end());
        candidate._textures.assign(input._textures.begin(), input._textures.end());
        candidate._profile = input._profile;
        if (input._profile != CpuTraceSceneProfile::kUntexturedOpaque && input._profile != CpuTraceSceneProfile::kTexturedOpaque &&
            input._profile != CpuTraceSceneProfile::kStandardSurface)
            return fail("CPU trace profile is invalid");
        for (const auto &texture : candidate._textures)
            if (!ValidateCpuTexture(texture))
                return fail("CPU texture snapshot contains an invalid mip chain or non-finite texels");

        for (const auto &material : candidate._materials)
        {
            if (!IsFinite(material._albedo) || !IsFinite(material._emission) || !std::isfinite(material._roughness) ||
                !std::isfinite(material._metallic) || material._roughness < 0.0f || material._roughness > 1.0f ||
                material._metallic < 0.0f || material._metallic > 1.0f)
                return fail("Material contains invalid numeric values");
            if (input._profile == CpuTraceSceneProfile::kStandardSurface &&
                (!std::isfinite(material._opacity) || material._opacity < 0.0f || material._opacity > 1.0f ||
                 !std::isfinite(material._ior) || !std::isfinite(material._transmission) || material._transmission < 0.0f ||
                 material._transmission > 1.0f || !std::isfinite(material._anisotropy) || !IsFinite(material._sigma_a) ||
                 material._sigma_a.x < 0.0f || material._sigma_a.y < 0.0f || material._sigma_a.z < 0.0f))
                return fail("Standard surface material contains invalid opacity, IOR, transmission, anisotropy or absorption values");
            if (input._profile != CpuTraceSceneProfile::kStandardSurface &&
                (!material._is_opaque || material._has_transmission || material._transmission != 0.0f || material._alpha_blend))
                return fail("CPU trace profile only accepts opaque materials without transmission");
            if (input._profile == CpuTraceSceneProfile::kStandardSurface && !material._is_opaque && !material._alpha_blend)
                return fail("Standard surface profile only supports opaque or alpha-blended materials");
            bool has_textures = false;
            for (const auto *binding : {&material._albedo_texture, &material._roughness_texture, &material._metallic_texture, &material._emission_texture})
            {
                const auto &transform = binding->_uv_transform;
                if (!std::isfinite(transform.x) || !std::isfinite(transform.y) || !std::isfinite(transform.z) || !std::isfinite(transform.w))
                    return fail("CPU material texture binding contains a nonfinite UV transform");
                if (binding->_texture_index == kNoCpuTraceTexture)
                    continue;
                has_textures = true;
                if (binding->_texture_index >= candidate._textures.size() || !ValidateCpuTextureSampler(binding->_sampler))
                    return fail("CPU material texture binding references a missing snapshot or invalid sampler");
                if (candidate._textures[binding->_texture_index]._is_srgb &&
                    (binding->_sampler._address_u == CpuTextureAddress::kBorder || binding->_sampler._address_v == CpuTextureAddress::kBorder))
                {
                    const auto &border = binding->_sampler._border_color;
                    for (float component : {border.x, border.y, border.z, border.w})
                        if (component != 0.0f && component != 1.0f)
                            return fail("CPU sRGB border profile requires exact 0/1 components; arbitrary hardware border precision is not supported");
                }
            }
            if ((material._has_textures && !has_textures) ||
                ((material._has_textures || has_textures) && input._profile == CpuTraceSceneProfile::kUntexturedOpaque))
                return fail("CPU trace profile rejects material textures without an explicit supported texture snapshot");
        }
        for (const auto &light : candidate._lights)
        {
            if (!IsFinite(light))
                return fail("Light snapshot contains invalid values");
            if (static_cast<uint>(light._type) > static_cast<uint>(CpuTraceLightType::kTriangle))
                return fail("Light snapshot contains an unsupported light type");
        }

        Vector<AABB> bounds;
        bounds.reserve(candidate._triangles.size());
        for (size_t triangle_index = 0u; triangle_index < candidate._triangles.size(); ++triangle_index)
        {
            const auto &triangle = candidate._triangles[triangle_index];
            if (uint(triangle._emitter_membership) > uint(CpuTraceEmitterMembership::kExcluded))
                return fail("CPU triangle has invalid emitter membership");
            if (triangle._mask == 0u)
                return fail("Triangle mask must contain at least one bit");
            if (triangle._material_index != kNoCpuTraceMaterial && triangle._material_index >= candidate._materials.size())
                return fail("Triangle material index is outside the owned material snapshot");

            const float3 edge_ab = triangle._positions[1] - triangle._positions[0];
            const float3 edge_ac = triangle._positions[2] - triangle._positions[0];
            if (!IsFinite(triangle._positions[0]) || !IsFinite(triangle._positions[1]) || !IsFinite(triangle._positions[2]) ||
                !IsFinite(triangle._uvs[0]) || !IsFinite(triangle._uvs[1]) || !IsFinite(triangle._uvs[2]) ||
                !IsFinite(triangle._normals[0]) || !IsFinite(triangle._normals[1]) || !IsFinite(triangle._normals[2]) ||
                LengthSquaredDouble(triangle._normals[0]) <= 1e-20 || LengthSquaredDouble(triangle._normals[1]) <= 1e-20 ||
                LengthSquaredDouble(triangle._normals[2]) <= 1e-20)
                return fail("Triangle contains non-finite data or a missing vertex normal");

            const double ab_squared = LengthSquaredDouble(edge_ab);
            const double ac_squared = LengthSquaredDouble(edge_ac);
            const auto cross = CrossDouble(edge_ab, edge_ac);
            const double normal_squared = cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2];
            if (!std::isfinite(normal_squared) || normal_squared <= kDegenerateRelativeAreaSquared * ab_squared * ac_squared)
                return fail("Triangle is degenerate or has unusable bounds");

            AABB triangle_bounds;
            triangle_bounds._min = triangle_bounds._max = triangle._positions[0];
            AABB::Encapsulate(triangle_bounds, triangle._positions[1]);
            AABB::Encapsulate(triangle_bounds, triangle._positions[2]);
            if (!IsFinite(triangle_bounds._min) || !IsFinite(triangle_bounds._max) ||
                !std::isfinite(triangle_bounds.Area()) || triangle_bounds.Area() <= 0.0f)
                return fail("Triangle bounds are not representable by the CPU BVH");
            bounds.push_back(triangle_bounds);
        }

        if (!bounds.empty())
        {
            BVHBuilder builder(bounds);
            auto result = builder.Build();
            if (result._nodes.empty() || result._reordered_indices.size() != candidate._triangles.size())
                return fail("BVH builder returned an invalid non-empty tree");
            candidate._bvh_nodes = std::move(result._nodes);
            candidate._reordered_indices = std::move(result._reordered_indices);
            Vector<std::pair<u32, u32>> depth_stack;
            depth_stack.emplace_back(0u, 1u);
            while (!depth_stack.empty())
            {
                const auto [node_index, depth] = depth_stack.back();
                depth_stack.pop_back();
                if (node_index >= candidate._bvh_nodes.size())
                    return fail("BVH builder returned an invalid node index");
                candidate._maximum_bvh_depth = std::max(candidate._maximum_bvh_depth, depth);
                const auto &node = candidate._bvh_nodes[node_index];
                if (node.IsLeaf())
                    continue;
                if (depth == std::numeric_limits<u32>::max())
                    return fail("BVH depth exceeds query range");
                const i32 right_child = -node._count_or_flag;
                if (node._child_index_or_first < 0 || right_child <= 0)
                    return fail("BVH builder returned an invalid internal node");
                depth_stack.emplace_back(static_cast<u32>(right_child), depth + 1u);
                depth_stack.emplace_back(static_cast<u32>(node._child_index_or_first), depth + 1u);
            }
        }
        candidate._built = true;
        error.clear();
        *this = std::move(candidate);
        return true;
    }

    bool CpuTraceScene::Trace(const CpuTraceRay &ray, CpuTraceHit *closest_hit) const
    {
        if (!_built || _bvh_nodes.empty() || !IsRayValid(ray))
            return false;

        std::array<u32, 64u> inline_stack{};
        size_t inline_stack_size = 0u;
        Vector<u32> overflow_stack;
        auto push_node = [&inline_stack, &inline_stack_size, &overflow_stack](u32 node_index)
        {
            if (!overflow_stack.empty() || inline_stack_size == inline_stack.size())
                overflow_stack.push_back(node_index);
            else
                inline_stack[inline_stack_size++] = node_index;
        };
        auto pop_node = [&inline_stack, &inline_stack_size, &overflow_stack]()
        {
            if (!overflow_stack.empty())
            {
                const u32 node_index = overflow_stack.back();
                overflow_stack.pop_back();
                return node_index;
            }
            return inline_stack[--inline_stack_size];
        };
        push_node(0u);
        float closest_t = ray._t_max;
        u32 closest_source_index = std::numeric_limits<u32>::max();
        bool found_hit = false;
        while (inline_stack_size != 0u || !overflow_stack.empty())
        {
            const u32 node_index = pop_node();
            if (node_index >= _bvh_nodes.size())
                return false;
            const auto &node = _bvh_nodes[node_index];
            if (!IntersectBounds(node._aabb, ray, closest_t))
                continue;

            if (node.IsLeaf())
            {
                if (node._child_index_or_first < 0)
                    return false;
                const size_t first = static_cast<size_t>(node._child_index_or_first);
                const size_t count = static_cast<size_t>(node._count_or_flag);
                if (first > _reordered_indices.size() || count > _reordered_indices.size() - first)
                    return false;
                for (size_t leaf_index = first; leaf_index < first + count; ++leaf_index)
                {
                    const u32 source_index = _reordered_indices[leaf_index];
                    if (source_index >= _triangles.size())
                        return false;
                    const auto &triangle = _triangles[source_index];
                    if ((triangle._mask & ray._mask) == 0u)
                        continue;
                    TriangleIntersection intersection{};
                    const float current_upper_bound = found_hit ? std::nextafter(closest_t, std::numeric_limits<float>::infinity())
                                                                : ray._t_max;
                    if (!IntersectTriangle(triangle, ray, closest_hit != nullptr ? current_upper_bound : ray._t_max,
                                           intersection))
                        continue;
                    if (closest_hit == nullptr)
                        return true;
                    if (!found_hit || intersection._t < closest_t ||
                        (intersection._t == closest_t && source_index < closest_source_index))
                    {
                        found_hit = true;
                        closest_t = intersection._t;
                        closest_source_index = source_index;
                        closest_hit->_t = intersection._t;
                        closest_hit->_barycentrics = intersection._barycentrics;
                        closest_hit->_primitive_index = triangle._primitive_index;
                        closest_hit->_submesh_index = triangle._submesh_index;
                        closest_hit->_triangle_index = triangle._triangle_index;
                        closest_hit->_material_index = triangle._material_index;
                        closest_hit->_source_triangle_index = source_index;
                        closest_hit->_snapshot_revision = _snapshot_revision;
                        const auto geometric_normal = CrossDouble(SubtractDouble(triangle._positions[1], triangle._positions[0]),
                                                                  SubtractDouble(triangle._positions[2], triangle._positions[0]));
                        const std::array<double, 3> direction{ray._direction.x, ray._direction.y, ray._direction.z};
                        closest_hit->_front_face = DotDouble(direction, geometric_normal) < 0.0;
                    }
                }
                continue;
            }

            const i32 right_child = -node._count_or_flag;
            if (node._child_index_or_first < 0 || right_child <= 0 ||
                static_cast<size_t>(node._child_index_or_first) >= _bvh_nodes.size() ||
                static_cast<size_t>(right_child) >= _bvh_nodes.size())
                return false;
            push_node(static_cast<u32>(right_child));
            push_node(static_cast<u32>(node._child_index_or_first));
        }

        return found_hit;
    }

    Material CpuTraceScene::EvaluateMaterial(uint material_index, float2 uv, float manual_mip_bias) const
    {
        const auto &source = _materials[material_index];
        const auto sample = [&](const CpuMaterialTextureBinding &binding)
        {
            return binding._texture_index == kNoCpuTraceTexture ? CpuTextureTexel(1.0f, 1.0f, 1.0f, 1.0f) :
                SampleCpuTexture(_textures[binding._texture_index], binding._sampler, ApplyMaterialUV(uv, binding._uv_transform), manual_mip_bias);
        };
        PathMaterialParameters parameters{};
        parameters._base_color = source._albedo;
        parameters._opacity = source._opacity;
        parameters._roughness = source._roughness;
        parameters._metallic = source._metallic;
        parameters._anisotropy = source._anisotropy;
        parameters._ior = source._ior;
        parameters._transmission = source._transmission;
        parameters._sigma_a = source._sigma_a;
        parameters._emission = source._emission;
        parameters._emission_strength = 1.0f;
        parameters._alpha_blend = source._alpha_blend;
        const auto albedo = sample(source._albedo_texture);
        const auto emission = sample(source._emission_texture);
        return EvaluatePathMaterialSamples(parameters, albedo.xyz, albedo.w, sample(source._roughness_texture).x,
                                           sample(source._metallic_texture).x, emission.xyz, source._emission_texture._texture_index != kNoCpuTraceTexture);
    }

    bool CpuTraceScene::TraceClosest(const CpuTraceRay &ray, CpuTraceHit &hit) const
    {
        hit = CpuTraceHit{};
        return Trace(ray, &hit);
    }

    bool CpuTraceScene::TraceAny(const CpuTraceRay &ray) const
    {
        return Trace(ray, nullptr);
    }

    bool CpuTraceScene::LoadSurface(const CpuTraceRay &ray, const CpuTraceHit &hit, CpuTraceSurface &surface) const
    {
        if (!_built || !IsRayValid(ray) || hit._snapshot_revision != _snapshot_revision || hit._source_triangle_index >= _triangles.size() ||
            !std::isfinite(hit._t) || hit._t < ray._t_min || hit._t >= ray._t_max ||
            !IsFinite(hit._barycentrics) || hit._barycentrics.x < 0.0f || hit._barycentrics.y < 0.0f ||
            hit._barycentrics.x + hit._barycentrics.y > 1.0f + static_cast<float>(kBarycentricTolerance))
            return false;

        const auto &triangle = _triangles[hit._source_triangle_index];
        if (hit._primitive_index != triangle._primitive_index || hit._submesh_index != triangle._submesh_index ||
            hit._triangle_index != triangle._triangle_index || hit._material_index != triangle._material_index)
            return false;
        const float barycentric_u = hit._barycentrics.x;
        const float barycentric_v = hit._barycentrics.y;
        const float barycentric_w = std::max(0.0f, 1.0f - barycentric_u - barycentric_v);
        const auto geometric_cross = CrossDouble(SubtractDouble(triangle._positions[1], triangle._positions[0]),
                                                 SubtractDouble(triangle._positions[2], triangle._positions[0]));
        const double geometric_length = std::sqrt(LengthSquaredDouble(geometric_cross));
        const float3 geometric_normal(static_cast<float>(geometric_cross[0] / geometric_length),
                                    static_cast<float>(geometric_cross[1] / geometric_length),
                                    static_cast<float>(geometric_cross[2] / geometric_length));
        const std::array<double, 3> direction{ray._direction.x, ray._direction.y, ray._direction.z};
        const bool expected_front_face = DotDouble(direction, geometric_cross) < 0.0;
        if (hit._front_face != expected_front_face)
            return false;
        float3 shading_normal = triangle._normals[0] * barycentric_w + triangle._normals[1] * barycentric_u +
                              triangle._normals[2] * barycentric_v;
        if (!IsFinite(shading_normal) || LengthSquaredDouble(shading_normal) <= 1e-20)
            return false;
        shading_normal = Math::Normalize(shading_normal);
        if (_profile != CpuTraceSceneProfile::kStandardSurface && DotDouble(shading_normal, geometric_normal) < 0.0)
            shading_normal = -shading_normal;
        if (!hit._front_face)
            shading_normal = -shading_normal;

        surface._world_position = ray._origin + ray._direction * hit._t;
        surface._geometric_normal = geometric_normal;
        surface._shading_normal = shading_normal;
        surface._uv = triangle._uvs[0] * barycentric_w + triangle._uvs[1] * barycentric_u + triangle._uvs[2] * barycentric_v;
        surface._primitive_index = triangle._primitive_index;
        surface._submesh_index = triangle._submesh_index;
        surface._triangle_index = triangle._triangle_index;
        surface._material_index = triangle._material_index;
        surface._front_face = hit._front_face;
        return IsFinite(surface._world_position) && IsFinite(surface._uv);
    }
}
