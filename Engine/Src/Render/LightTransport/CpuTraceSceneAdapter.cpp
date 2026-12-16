#include "Framework/Core/FnvHash.h"
#include "Render/ShaderNameRegistry.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"

#include "Framework/Math/MatrixMath.h"
#include "Framework/Math/MathConstants.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Material.h"
#include "Render/LightTransport/CpuTextureSnapshotAdapter.h"
#include "Render/LightTransport/EmissiveTriangleSelection.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/LightUnits.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <iterator>
#include <unordered_map>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        struct MeshInstance
        {
            ECS::Entity _entity = ECS::kInvalidEntity;
            const ECS::StaticMeshComponent *_component = nullptr;
            Guid _guid = Guid::EmptyGuid();
        };

        struct LightInstance
        {
            ECS::Entity _entity = ECS::kInvalidEntity;
            const ECS::LightComponent *_component = nullptr;
            Guid _guid = Guid::EmptyGuid();
        };

        bool IsFinite(const Vector3f &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        u64 MixRevision(u64 hash, u64 value)
        {
            for (u32 byte = 0u; byte < 8u; ++byte)
            {
                hash = ::Ailu::Hash::Fnv1a64Byte(hash, static_cast<u8>(value >> (byte * 8u)));
            }
            return hash;
        }

        using EngineMaterial = ::Ailu::Render::Material;

        bool HasTexture(const EngineMaterial &material)
        {
            for (const ETextureUsage usage : {ETextureUsage::kAlbedo, ETextureUsage::kNormal, ETextureUsage::kEmission,
                                               ETextureUsage::kRoughness, ETextureUsage::kMetallic,
                                               ETextureUsage::kSpecular, ETextureUsage::kAnisotropy})
            {
                if (material.IsTextureUsed(usage))
                    return true;
                if (material.MainTex(usage) != nullptr)
                    return true;
                if (!material.TextureGuid(StandardMaterialProperty::GetInfoByUsage(usage)._tex_name).IsEmpty())
                    return true;
            }
            return false;
        }

        bool LoadMaterial(EngineMaterial &material, CpuTraceMaterial &snapshot, CpuTraceSceneProfile profile, String &error)
        {
            if (!material.IsStandardLit() || material.MaterialID() == EMaterialID::kChecker)
            {
                error = "CPU trace profile requires an ordinary Standard Lit material";
                return false;
            }
            if (profile != CpuTraceSceneProfile::kStandardSurface && material.SurfaceType() != ESurfaceType::kOpaque)
            {
                error = "CPU trace profile rejects transparent and alpha-test materials";
                return false;
            }
            if (profile == CpuTraceSceneProfile::kUntexturedOpaque &&
                (HasTexture(material) || !material.TextureGuid(StandardMaterialProperty::kAnisotropy._tex_name).IsEmpty()))
            {
                error = "CPU trace profile does not support material texture sampling";
                return false;
            }

            const auto *albedo_property = material.MainProperty(ETextureUsage::kAlbedo);
            const auto *emission_property = material.MainProperty(ETextureUsage::kEmission);
            const auto *roughness_property = material.MainProperty(ETextureUsage::kRoughness);
            const auto *metallic_property = material.MainProperty(ETextureUsage::kMetallic);
            if (albedo_property == nullptr || emission_property == nullptr || roughness_property == nullptr ||
                metallic_property == nullptr || albedo_property->_value_ptr == nullptr || emission_property->_value_ptr == nullptr ||
                roughness_property->_value_ptr == nullptr || metallic_property->_value_ptr == nullptr ||
                albedo_property->_type != EShaderPropertyType::kColor || emission_property->_type != EShaderPropertyType::kColor ||
                (roughness_property->_type != EShaderPropertyType::kRange && roughness_property->_type != EShaderPropertyType::kFloat) ||
                (metallic_property->_type != EShaderPropertyType::kRange && metallic_property->_type != EShaderPropertyType::kFloat))
            {
                error = "Standard Lit material lacks CPU-readable albedo, emission, roughness or metallic properties";
                return false;
            }

            const auto *transmission_property = material.GetShaderProperty("_Transmission");
            const float transmission = profile == CpuTraceSceneProfile::kStandardSurface ? material.GetFloat("_Transmission") : 0.0f;
            if (transmission_property != nullptr && transmission_property->_value_ptr != nullptr &&
                (transmission_property->_type == EShaderPropertyType::kRange ||
                 transmission_property->_type == EShaderPropertyType::kFloat))
            {
                const float property_transmission = transmission_property->GetValue<float>();
                if (!std::isfinite(property_transmission) ||
                    (profile != CpuTraceSceneProfile::kStandardSurface && property_transmission > 0.0f))
                {
                    error = "CPU trace profile does not support transmissive materials";
                    return false;
                }
            }

            const Vector3f albedo = albedo_property->GetValue<Vector4f>().xyz;
            const float opacity = profile == CpuTraceSceneProfile::kStandardSurface ? albedo_property->GetValue<Vector4f>().w : 1.0f;
            const Vector3f emission = emission_property->GetValue<Vector4f>().xyz;
            const float roughness = roughness_property->GetValue<float>();
            const float metallic = metallic_property->GetValue<float>();
            const float ior = profile == CpuTraceSceneProfile::kStandardSurface ? material.GetFloat("_IOR") : 1.5f;
            const Vector3f sigma_a = profile == CpuTraceSceneProfile::kStandardSurface ? material.GetPathTracerSigmaA() : Vector3f::kZero;
            if (!IsFinite(albedo) || !IsFinite(emission) ||
                !std::isfinite(roughness) || !std::isfinite(metallic) ||
                albedo.x < 0.0f || albedo.y < 0.0f || albedo.z < 0.0f || roughness < 0.0f || roughness > 1.0f ||
                metallic < 0.0f || metallic > 1.0f ||
                (profile == CpuTraceSceneProfile::kStandardSurface &&
                 (!IsFinite(sigma_a) || !std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f || !std::isfinite(ior) ||
                  !std::isfinite(transmission) || transmission < 0.0f || transmission > 1.0f ||
                  sigma_a.x < 0.0f || sigma_a.y < 0.0f || sigma_a.z < 0.0f)))
            {
                error = "Standard Lit material contains non-finite CPU properties";
                return false;
            }
            if (profile == CpuTraceSceneProfile::kUntexturedOpaque && Math::Magnitude(emission) > 0.0f)
            {
                error = "CPU trace profile does not yet snapshot emissive triangle lights";
                return false;
            }
            const auto *anisotropy_property = material.MainProperty(ETextureUsage::kAnisotropy);
            if (anisotropy_property != nullptr && anisotropy_property->_value_ptr != nullptr &&
                (anisotropy_property->_type == EShaderPropertyType::kRange ||
                 anisotropy_property->_type == EShaderPropertyType::kFloat))
            {
                const float anisotropy = anisotropy_property->GetValue<float>();
                if (!std::isfinite(anisotropy) || anisotropy != 0.0f)
                {
                    error = "CPU trace profile does not support anisotropic materials";
                    return false;
                }
            }

            snapshot._albedo = albedo;
            snapshot._emission = emission;
            snapshot._roughness = roughness;
            snapshot._metallic = metallic;
            snapshot._opacity = opacity;
            snapshot._ior = ior;
            snapshot._transmission = profile == CpuTraceSceneProfile::kStandardSurface ? transmission : 0.0f;
            snapshot._anisotropy = 0.0f;
            snapshot._sigma_a = sigma_a;
            snapshot._alpha_blend = profile == CpuTraceSceneProfile::kStandardSurface && material.SurfaceType() == ESurfaceType::kTransparent;
            snapshot._is_opaque = !snapshot._alpha_blend;
            snapshot._has_textures = false;
            snapshot._has_transmission = snapshot._transmission > 0.0f;
            return true;
        }

        Vector3f TransformPosition(const Matrix4x4f &matrix, const Vector3f &position)
        {
            return Math::TransformCoord(matrix, position);
        }

        Vector3f TransformShadingNormal(const Matrix4x4f &normal_matrix, const Vector3f &normal, float winding_sign)
        {
            const Vector3f transformed = Math::TransformNormal(normal_matrix, normal) * winding_sign;
            const float length_squared = Math::DotProduct(transformed, transformed);
            if (!IsFinite(transformed) || !std::isfinite(length_squared) || length_squared <= 1e-20f)
                return Vector3f::kZero;
            return transformed / std::sqrt(length_squared);
        }

        CpuTraceSceneSnapshot Fail(CpuTraceSceneSnapshot result, String message)
        {
            result._error = std::move(message);
            result._success = false;
            result._primitive_guids.clear();
            result._material_guids.clear();
            result._light_guids.clear();
            return result;
        }
    }

    CpuTraceSceneSnapshot BuildCpuTraceSceneSnapshot(const SceneManagement::Scene &scene, u32 max_triangles, CpuTraceSceneProfile profile)
    {
        using Clock = std::chrono::steady_clock;
        const auto start_time = Clock::now();
        CpuTraceSceneSnapshot result;
        if (max_triangles == 0u)
            return Fail(std::move(result), "CPU trace triangle budget must be positive");
        if (profile != CpuTraceSceneProfile::kUntexturedOpaque && profile != CpuTraceSceneProfile::kTexturedOpaque &&
            profile != CpuTraceSceneProfile::kStandardSurface)
            return Fail(std::move(result), "CPU trace snapshot profile is invalid");

        const auto &registry = scene.GetRegister();
        std::vector<MeshInstance> instances;
        std::vector<LightInstance> light_instances;
        u32 view_index = 0u;
        for (const auto &component : registry.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::StaticMeshComponent>(view_index++);
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::StaticMeshComponent>(entity))
                continue;
            if (!component._p_mesh)
                continue;
            const auto *rigid_body = registry.GetComponent<ECS::CRigidBody>(entity);
            if (rigid_body != nullptr && registry.IsComponentEnabled<ECS::CRigidBody>(entity) &&
                rigid_body->_motion != EPhysics3DMotion::kStatic)
            {
                ++result._stats._unsupported_instances;
                return Fail(std::move(result), "CPU trace profile rejects dynamic and kinematic rigid-body meshes");
            }
            const Guid *guid = scene.FindEntityGuid(entity);
            if (guid == nullptr || guid->IsEmpty())
                return Fail(std::move(result), "CPU trace snapshot requires persistent entity GUIDs");
            instances.push_back({entity, &component, *guid});
        }

        view_index = 0u;
        for (const auto &component : registry.View<ECS::CSkeletonMesh>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::CSkeletonMesh>(view_index++);
            if (scene.IsEntityEnabled(entity) && registry.IsComponentEnabled<ECS::CSkeletonMesh>(entity) && component._p_mesh)
            {
                ++result._stats._unsupported_instances;
                return Fail(std::move(result), "CPU trace profile rejects skinned mesh instances");
            }
        }

        std::sort(instances.begin(), instances.end(), [](const MeshInstance &left, const MeshInstance &right)
        {
            return left._guid != right._guid ? left._guid < right._guid : left._entity < right._entity;
        });
        if (instances.size() > std::numeric_limits<uint>::max())
            return Fail(std::move(result), "CPU trace primitive count exceeds the supported ID range");
        for (const auto &instance : instances)
            result._primitive_guids.push_back(instance._guid);

        Vector<CpuTraceTriangle> triangles;
        Vector<CpuTraceMaterial> materials;
        Vector<CpuTextureSnapshot> textures;
        std::unordered_map<const Texture2D *, uint> texture_indices;
        Vector<Guid> material_guids;
        std::unordered_map<const EngineMaterial *, uint> material_indices;
        u64 revision = MixRevision(::Ailu::Hash::kFnv1a64OffsetBasis, scene.StructureRevision());
        revision = MixRevision(revision, scene.EditRevision());
        revision = MixRevision(revision, uint(profile));

        for (uint primitive_index = 0u; primitive_index < instances.size(); ++primitive_index)
        {
            const auto &instance = instances[primitive_index];
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(instance._entity);
            if (transform == nullptr || transform->_world_dirty)
                return Fail(std::move(result), "CPU trace snapshot requires synchronized world transforms");
            const auto &world_matrix = transform->GetWorldMatrix();
            const float determinant = Math::MatrixDeterminat(world_matrix);
            if (!std::isfinite(determinant) || std::abs(determinant) <= 1e-12f)
                return Fail(std::move(result), "CPU trace snapshot rejects singular instance transforms");
            if (profile == CpuTraceSceneProfile::kStandardSurface && determinant < 0.0f)
                return Fail(std::move(result), "StandardSurface extraction does not yet support the GPU negative-determinant path-normal convention");
            const float winding_sign = determinant < 0.0f ? -1.0f : 1.0f;
            const Matrix4x4f normal_matrix = Math::MatrixInverseTanspose(world_matrix);
            const auto &mesh = *instance._component->_p_mesh;
            const auto vertices = mesh.GetVertices();
            const auto normals = mesh.GetNormals();
            const auto uvs = mesh.GetUVs();
            if (vertices.empty() || (mesh.GetVertexCount() != 0u && vertices.size() != mesh.GetVertexCount()))
                return Fail(std::move(result), "CPU trace mesh vertex data is unavailable or incomplete");
            if (!normals.empty() && normals.size() != vertices.size())
                return Fail(std::move(result), "CPU trace mesh has an incomplete vertex-normal stream");
            if (!uvs.empty() && uvs.size() != vertices.size())
                return Fail(std::move(result), "CPU trace mesh has an incomplete UV stream");
            if (mesh.SubmeshCount() != instance._component->_p_mats.size())
                return Fail(std::move(result), "CPU trace snapshot requires one material per mesh submesh");

            ++result._stats._instances;
            revision = MixRevision(revision, transform->GetWorldVersion());
            for (u16 submesh_index = 0u; submesh_index < mesh.SubmeshCount(); ++submesh_index)
            {
                ++result._stats._submeshes;
                const auto &material_ref = instance._component->_p_mats[submesh_index];
                if (!material_ref)
                    return Fail(std::move(result), "CPU trace snapshot rejects a missing submesh material");
                EngineMaterial *material = material_ref.get();
                auto material_it = material_indices.find(material);
                uint material_index = 0u;
                if (material_it == material_indices.end())
                {
                    if (materials.size() >= std::numeric_limits<uint>::max())
                        return Fail(std::move(result), "CPU trace material count exceeds the supported ID range");
                    CpuTraceMaterial cpu_material;
                    String material_error;
                    if (!LoadMaterial(*material, cpu_material, profile, material_error))
                        return Fail(std::move(result), material_error);
                    if (profile != CpuTraceSceneProfile::kUntexturedOpaque)
                    {
                        // These are exactly the slots consumed by CreatePathMaterial. GPU path tracing currently ignores normal/specular maps.
                        const ETextureUsage usages[] = {ETextureUsage::kAlbedo, ETextureUsage::kRoughness, ETextureUsage::kMetallic, ETextureUsage::kEmission};
                        CpuMaterialTextureBinding *bindings[] = {&cpu_material._albedo_texture, &cpu_material._roughness_texture,
                                                                &cpu_material._metallic_texture, &cpu_material._emission_texture};
                        for (size_t slot = 0u; slot < std::size(usages); ++slot)
                        {
                            const auto usage = usages[slot];
                            bindings[slot]->_uv_transform = material->GetTextureUVTransform(usage);
                            const auto &property = StandardMaterialProperty::GetInfoByUsage(usage);
                            const Texture *texture = material->MainTex(usage);
                            if (texture == nullptr)
                            {
                                if (!material->TextureGuid(property._tex_name).IsEmpty())
                                    return Fail(std::move(result), "CPU material texture dependency is unresolved");
                                continue;
                            }
                            const auto *texture_2d = dynamic_cast<const Texture2D *>(texture);
                            if (texture_2d == nullptr || texture->Dimension() != ETextureDimension::kTex2D || texture->IsRenderTex())
                                return Fail(std::move(result), "CPU material texture requires CPU-readable static Texture2D backing");
                            auto texture_it = texture_indices.find(texture_2d);
                            if (texture_it == texture_indices.end())
                            {
                                CpuTextureSnapshot texture_snapshot;
                                if (!BuildCpuTextureSnapshot(*texture_2d, texture_snapshot, material_error))
                                    return Fail(std::move(result), material_error);
                                const uint index = static_cast<uint>(textures.size());
                                textures.push_back(std::move(texture_snapshot));
                                texture_it = texture_indices.emplace(texture_2d, index).first;
                            }
                            bindings[slot]->_texture_index = texture_it->second;
                            const auto property_id = ShaderPropertyRegistry::Get().Intern(property._tex_name);
                            if (!BuildCpuTextureSampler(material->GetTextureSamplerDesc(property_id), bindings[slot]->_sampler, material_error))
                                return Fail(std::move(result), material_error);
                            cpu_material._has_textures = true;
                        }
                    }
                    material_index = static_cast<uint>(materials.size());
                    materials.push_back(cpu_material);
                    material_guids.push_back(instance._component->_material_guids.size() > submesh_index
                        ? instance._component->_material_guids[submesh_index] : Guid::EmptyGuid());
                    material_indices.emplace(material, material_index);
                    revision = MixRevision(revision, material->PropertyVersion());
                    revision = MixRevision(revision, material->AssetReferenceVersion());
                }
                else
                    material_index = material_it->second;

                const auto indices = mesh.GetIndices(submesh_index);
                if (indices.empty() || indices.size() % 3u != 0u)
                    return Fail(std::move(result), "CPU trace submesh index stream is empty or not triangle aligned");
                const size_t triangle_count = indices.size() / 3u;
                if (triangle_count > static_cast<size_t>(max_triangles) - triangles.size())
                    return Fail(std::move(result), "CPU trace triangle budget exceeded; no partial snapshot committed");
                for (uint local_triangle_index = 0u; local_triangle_index < triangle_count; ++local_triangle_index)
                {
                    const size_t first = static_cast<size_t>(local_triangle_index) * 3u;
                    const uint source_indices[3] = {indices[first], indices[first + 1u], indices[first + 2u]};
                    for (const uint index : source_indices)
                        if (index >= vertices.size())
                            return Fail(std::move(result), "CPU trace snapshot rejects an invalid mesh index");

                    CpuTraceTriangle triangle;
                    triangle._primitive_index = primitive_index;
                    triangle._submesh_index = submesh_index;
                    triangle._triangle_index = local_triangle_index;
                    triangle._material_index = material_index;
                    for (u32 corner = 0u; corner < 3u; ++corner)
                    {
                        triangle._positions[corner] = TransformPosition(world_matrix, vertices[source_indices[corner]]);
                        if (!IsFinite(triangle._positions[corner]))
                            return Fail(std::move(result), "CPU trace snapshot rejects non-finite world positions");
                        if (normals.empty())
                            triangle._normals[corner] = Vector3f::kZero;
                        else
                        {
                            triangle._normals[corner] = TransformShadingNormal(normal_matrix, normals[source_indices[corner]], winding_sign);
                            if (triangle._normals[corner] == Vector3f::kZero)
                                return Fail(std::move(result), "CPU trace snapshot rejects a zero or non-finite vertex normal");
                        }
                        triangle._uvs[corner] = uvs.empty() ? Vector2f::kZero : uvs[source_indices[corner]];
                        if (!std::isfinite(triangle._uvs[corner].x) || !std::isfinite(triangle._uvs[corner].y))
                            return Fail(std::move(result), "CPU trace snapshot rejects non-finite UV data");
                    }
                    const double ab_x = double(triangle._positions[1].x) - triangle._positions[0].x;
                    if (profile != CpuTraceSceneProfile::kUntexturedOpaque)
                    {
                        const auto emission = materials[material_index]._emission;
                        bool included = emission.x > 0.0f || emission.y > 0.0f || emission.z > 0.0f;
                        const auto *emission_texture = dynamic_cast<const Texture2D *>(material->MainTex(ETextureUsage::kEmission));
                        if (included && emission_texture != nullptr && !uvs.empty())
                        {
                            const auto transform = materials[material_index]._emission_texture._uv_transform;
                            included = HasEmissiveTriangleContribution(*emission_texture, emission, ApplyMaterialUV(triangle._uvs[0], transform),
                                ApplyMaterialUV(triangle._uvs[1], transform), ApplyMaterialUV(triangle._uvs[2], transform));
                        }
                        triangle._emitter_membership = included ? CpuTraceEmitterMembership::kIncluded : CpuTraceEmitterMembership::kExcluded;
                    }
                    const double ab_y = double(triangle._positions[1].y) - triangle._positions[0].y;
                    const double ab_z = double(triangle._positions[1].z) - triangle._positions[0].z;
                    const double ac_x = double(triangle._positions[2].x) - triangle._positions[0].x;
                    const double ac_y = double(triangle._positions[2].y) - triangle._positions[0].y;
                    const double ac_z = double(triangle._positions[2].z) - triangle._positions[0].z;
                    const double nx = ab_y * ac_z - ab_z * ac_y;
                    const double ny = ab_z * ac_x - ab_x * ac_z;
                    const double nz = ab_x * ac_y - ab_y * ac_x;
                    const double area_squared = nx * nx + ny * ny + nz * nz;
                    const double edge_scale = (ab_x * ab_x + ab_y * ab_y + ab_z * ab_z) *
                                              (ac_x * ac_x + ac_y * ac_y + ac_z * ac_z);
                    if (!std::isfinite(area_squared) || area_squared <= std::max(edge_scale * 1e-24, 1e-300))
                        return Fail(std::move(result), "CPU trace snapshot rejects degenerate triangles");
                    if (normals.empty())
                    {
                        const double inverse_length = 1.0 / std::sqrt(area_squared);
                        const Vector3f geometric_normal(static_cast<float>(nx * inverse_length),
                                                        static_cast<float>(ny * inverse_length),
                                                        static_cast<float>(nz * inverse_length));
                        for (auto &normal : triangle._normals)
                            normal = geometric_normal;
                    }
                    triangles.push_back(triangle);
                }
            }
        }

        view_index = 0u;
        for (const auto &component : registry.View<ECS::LightComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::LightComponent>(view_index++);
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::LightComponent>(entity))
                continue;
            const Guid *guid = scene.FindEntityGuid(entity);
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
            if (guid == nullptr || guid->IsEmpty() || transform == nullptr || transform->_world_dirty)
                return Fail(std::move(result), "CPU trace light snapshot requires a GUID and synchronized transform");
            light_instances.push_back({entity, &component, *guid});
        }
        std::sort(light_instances.begin(), light_instances.end(), [](const LightInstance &left, const LightInstance &right)
        {
            return left._guid < right._guid;
        });
        Vector<CpuTraceLight> lights;
        for (uint index = 0u; index < light_instances.size(); ++index)
        {
            const auto &instance = light_instances[index];
            const auto &component = *instance._component;
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(instance._entity);
            const auto &data = component._light;
            CpuTraceLight light{};
            light._id = index;
            ECS::LightComponent radiometric_component = component;
            light._position = transform->GetRenderPosition();
            Vector3f forward = ECS::LightComponent::kDefaultDirectionalLightDir;
            forward = transform->GetRenderRotation() * forward;
            light._direction = Math::Normalize(forward);
            light._range = data._range;
            light._radius_or_sun_angle = component._type == ECS::ELightType::kDirectional ? data._angular_radius : data._source_radius;
            light._is_double_sided = data._is_two_side;
            switch (component._type)
            {
                case ECS::ELightType::kDirectional: light._type = CpuTraceLightType::kDirectional; break;
                case ECS::ELightType::kPoint: light._type = CpuTraceLightType::kPoint; break;
                case ECS::ELightType::kSpot:
                {
                    light._type = CpuTraceLightType::kSpot;
                    const float inner_cos = std::cos(data._spot_inner_angle * 0.5f * Math::k2Radius);
                    const float outer_cos = std::cos(data._spot_outer_angle * 0.5f * Math::k2Radius);
                    light._spot_angle_scale = 1.0f / std::max(0.001f, inner_cos - outer_cos);
                    light._spot_angle_offset = -outer_cos * light._spot_angle_scale;
                    break;
                }
                case ECS::ELightType::kArea:
                {
                    if (data._area_shape != ECS::EAreaLightShape::kRectangle)
                        return Fail(std::move(result), "CPU trace profile supports rectangular area lights only");
                    light._type = CpuTraceLightType::kRectangle;
                    Vector3f points[4]{};
                    const auto &world = transform->GetRenderWorldMatrix();
                    const float half_width = data._area_width * 0.5f;
                    const float half_height = data._area_height * 0.5f;
                    points[0] = Vector3f(-half_width, 0.0f, half_height);
                    points[1] = Vector3f(half_width, 0.0f, half_height);
                    points[2] = Vector3f(half_width, 0.0f, -half_height);
                    points[3] = Vector3f(-half_width, 0.0f, -half_height);
                    for (auto &point : points)
                        point = Math::TransformCoord(world, point);
                    std::copy(std::begin(points), std::end(points), std::begin(radiometric_component._light._area_points));
                    light._shape_u = points[1] - points[0];
                    light._shape_v = points[3] - points[0];
                    light._position = points[0] + (light._shape_u + light._shape_v) * 0.5f;
                    break;
                }
                default:
                    return Fail(std::move(result), "CPU trace snapshot encountered an unsupported light type");
            }
            light._radiance = ECS::GetLightColor(radiometric_component) * ECS::GetLightRadiometricScale(radiometric_component);
            if (component._type == ECS::ELightType::kDirectional)
                light._direction = -light._direction; // Unified light direction points from the receiver toward the source.
            if (!IsFinite(light._position) || !IsFinite(light._direction) || !IsFinite(light._radiance) ||
                !IsFinite(light._shape_u) || !IsFinite(light._shape_v) || !std::isfinite(light._range) ||
                !std::isfinite(light._radius_or_sun_angle))
                return Fail(std::move(result), "CPU trace snapshot rejects non-finite light values");
            lights.push_back(light);
            result._light_guids.push_back(instance._guid);
            revision = MixRevision(revision, transform->GetWorldVersion());
            const auto append_float = [&revision](float value) { revision = MixRevision(revision, std::bit_cast<u32>(value)); };
            for (const float value : {light._position.x, light._position.y, light._position.z, light._direction.x,
                                      light._direction.y, light._direction.z, light._radiance.x, light._radiance.y,
                                      light._radiance.z, light._shape_u.x, light._shape_u.y, light._shape_u.z,
                                      light._shape_v.x, light._shape_v.y, light._shape_v.z, light._range,
                                      light._radius_or_sun_angle, light._spot_angle_scale, light._spot_angle_offset})
                append_float(value);
        }

        const float light_pmf = lights.empty() ? 0.0f : 1.0f / static_cast<float>(lights.size());
        for (auto &light : lights)
            light._selection_pmf = light_pmf;
        const auto append_float = [&revision](float value) { revision = MixRevision(revision, std::bit_cast<u32>(value)); };
        for (const auto &triangle : triangles)
        {
            revision = MixRevision(revision, triangle._primitive_index);
            revision = MixRevision(revision, triangle._submesh_index);
            revision = MixRevision(revision, triangle._triangle_index);
            revision = MixRevision(revision, triangle._material_index);
            revision = MixRevision(revision, uint(triangle._emitter_membership));
            for (u32 corner = 0u; corner < 3u; ++corner)
            {
                append_float(triangle._positions[corner].x);
                append_float(triangle._positions[corner].y);
                append_float(triangle._positions[corner].z);
                append_float(triangle._normals[corner].x);
                append_float(triangle._normals[corner].y);
                append_float(triangle._normals[corner].z);
                append_float(triangle._uvs[corner].x);
                append_float(triangle._uvs[corner].y);
            }
        }
        for (const auto &material : materials)
        {
            append_float(material._albedo.x);
            append_float(material._albedo.y);
            append_float(material._albedo.z);
            append_float(material._emission.x);
            append_float(material._emission.y);
            append_float(material._emission.z);
            append_float(material._roughness);
            append_float(material._metallic);
            append_float(material._opacity);
            append_float(material._ior);
            append_float(material._transmission);
            append_float(material._anisotropy);
            append_float(material._sigma_a.x);
            append_float(material._sigma_a.y);
            append_float(material._sigma_a.z);
            revision = MixRevision(revision, material._alpha_blend ? 1u : 0u);
            revision = MixRevision(revision, material._is_opaque ? 1u : 0u);
            revision = MixRevision(revision, material._has_transmission ? 1u : 0u);
            for (const auto *binding : {&material._albedo_texture, &material._roughness_texture, &material._metallic_texture, &material._emission_texture})
            {
                revision = MixRevision(revision, binding->_texture_index);
                for (float value : {binding->_uv_transform.x, binding->_uv_transform.y, binding->_uv_transform.z, binding->_uv_transform.w})
                    append_float(value);
                if (binding->_texture_index == kNoCpuTraceTexture)
                    continue;
                const auto &sampler = binding->_sampler;
                revision = MixRevision(revision, uint(sampler._filter));
                revision = MixRevision(revision, uint(sampler._address_u));
                revision = MixRevision(revision, uint(sampler._address_v));
                for (float value : {sampler._mip_bias, sampler._min_lod, sampler._max_lod, sampler._border_color.x,
                                    sampler._border_color.y, sampler._border_color.z, sampler._border_color.w})
                    append_float(value);
            }
        }
        u64 texture_bytes = textures.size() * sizeof(CpuTextureSnapshot);
        for (const auto &texture : textures)
        {
            revision = MixRevision(revision, texture._sampled_channels);
            revision = MixRevision(revision, texture._alpha_only);
            revision = MixRevision(revision, texture._is_srgb);
            texture_bytes += texture._mips.size() * sizeof(CpuTextureMip);
            for (const auto &mip : texture._mips)
            {
                revision = MixRevision(revision, mip._width);
                revision = MixRevision(revision, mip._height);
                texture_bytes += mip._texels.size() * sizeof(CpuTextureTexel);
                for (const auto &texel : mip._texels)
                    for (float value : {texel.x, texel.y, texel.z, texel.w})
                        append_float(value);
            }
        }
        String build_error;
        if (!result._scene.Build({triangles, materials, lights, revision, textures, profile}, build_error))
            return Fail(std::move(result), "CPU trace scene build failed: " + build_error);
        result._material_guids = std::move(material_guids);
        result._stats._triangles = triangles.size();
        result._stats._lights = lights.size();
        result._stats._bvh_nodes = result._scene.BvhNodes().size();
        result._stats._snapshot_bytes = triangles.size() * sizeof(CpuTraceTriangle) + materials.size() * sizeof(CpuTraceMaterial) +
                                        lights.size() * sizeof(CpuTraceLight) + result._scene.BvhNodes().size() * sizeof(BVHNode) +
                                        result._scene.ReorderedIndices().size() * sizeof(u32) + texture_bytes;
        result._stats._build_ms = std::chrono::duration<double, std::milli>(Clock::now() - start_time).count();
        result._success = true;
        return result;
    }
}
