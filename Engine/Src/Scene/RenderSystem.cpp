#include "Scene/RenderSystem.h"
#include "Render/Material.h"
#include "Render/CommandBuffer.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Render/Texture.h"
#include "Render/RenderGraph/RenderGraph.h"
#include <cmath>
#include <limits>
#include <stdexcept>
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#endif
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ResourceMgr.h"
#include "Scene/Component.h"
#include "pch.h"
#include <Render/Gizmo.h>
#include <Render/GraphicsContext.h>
#include <Render/RenderPipeline.h>
#include "Framework/Common/Application.h"
#include "Render/Features/RenderFeature.h"
#include "DirectXPackedVector.h"

namespace Ailu
{
    namespace ECS
    {
        using namespace Ailu::Render;
        #pragma region LightingSystem
        // 每次烘焙（含多遍烘焙的每一遍）都取一个单调递增的 revision：
        // StaticDiffuseProbeSystem::Revision() 依赖它，否则重烘后 Renderer 侧的 GI 采样缓存不会失效。
        static u64 NextProbeBakeRevision(u64 minimum = 0u)
        {
            static std::atomic<u64> s_probe_bake_revision{0u};
            u64 previous = s_probe_bake_revision.load(std::memory_order_relaxed);
            for (;;)
            {
                const u64 base = std::max(previous, minimum);
                if (base == std::numeric_limits<u64>::max())
                    throw std::overflow_error("Static diffuse probe bake revision exhausted");
                if (s_probe_bake_revision.compare_exchange_weak(previous, base + 1u, std::memory_order_relaxed))
                    return base + 1u;
            }
        }

        SystemTypeId LightingSystem::StaticSystemTypeId()
        {
            return Ailu::ECS::GetSystemTypeId<LightingSystem>();
        }

        Ailu::ECS::LightingSystem::LightingSystem() : _static_probe_projector(MakeRef<Render::SphericalHarmonicsProjector>())
        {
            _light_probe_debug_mat = MakeRef<Material>(
                    ResourceMgr::Get().Get<Shader>("Shaders/hlsl/cubemap_debug.alasset"), "lightprobe_debug");
            //TODO: 似乎存在额外的对齐原因导致读写大小不匹配，后续在看看
            //auto [probe_data, data_size] = FileManager::ReadFile(ResourceMgr::GetResSysPath("ScreenGrab/light_probe.data"));
            //LightProbeHeadInfo head;
            //memcpy(&head, probe_data, sizeof(LightProbeHeadInfo));
            //u16 w = head._prefilter_size;
            //_test_prefilter_map = CubeMap::Create(w, true, ETextureFormat::kR11G11B10);
            //_test_radiance_map = CubeMap::Create(head._radiance_size, false, ETextureFormat::kR11G11B10);
            //u64 offset = sizeof(LightProbeHeadInfo);
            //for (u16 face = 1; face <= 6; face++)
            //{
            //    for (u16 i = 0; i < _test_prefilter_map->MipmapLevel(); i++)
            //    {
            //        auto [cur_w, cur_h] = Texture::CalculateMipSize(_test_prefilter_map->Width(), _test_prefilter_map->Width(), i);
            //        _test_prefilter_map->SetPixelData((ECubemapFace) face, probe_data + offset, i);
            //        offset += cur_w * cur_h * GetPixelByteSize(_test_prefilter_map->PixelFormat());
            //    }
            //}
            //for (u16 face = 1; face <= 6; face++)
            //{
            //    _test_radiance_map->SetPixelData((ECubemapFace) face, probe_data + offset, 0);
            //    offset += head._radiance_size * head._radiance_size * GetPixelByteSize(_test_radiance_map->PixelFormat());
            //}
            //_test_prefilter_map->Name("_test_prefilter_map");
            //_test_prefilter_map->Apply();
            //_test_radiance_map->Name("_test_radiance_map");
            //_test_radiance_map->Apply();
            //delete[] probe_data;
        }

        void LightingSystem::OnPushEntity(Entity e)
        {

        }

        RenderTexture *LightingSystem::GetStaticProbePreviewCubemap(Entity entity, u32 probe_index) const
        {
            if (entity != _static_probe_preview_group || probe_index >= _static_probe_preview_cubemaps.size())
                return nullptr;
            return _static_probe_preview_cubemaps[probe_index].get();
        }

        void LightingSystem::UpdateLightWorldState(Register &r)
        {
            for (auto &e : _entities)
            {
                if (!r.IsEntityEnabled(e) || !r.IsComponentEnabled<LightComponent>(e))
                    continue;
                const auto *transform_component = r.GetComponent<TransformComponent>(e);
                auto *light_component = r.GetComponent<LightComponent>(e);
                if (transform_component == nullptr || light_component == nullptr)
                    continue;

                const Transform transform(transform_component->GetRenderPosition(),
                                          transform_component->GetRenderRotation(),
                                          transform_component->GetRenderScale());
                light_component->_light._light_pos = transform._position;
                Vector3f light_forward = LightComponent::kDefaultDirectionalLightDir;
                light_forward.xyz = transform._rotation * light_forward.xyz;
                light_component->_light._light_dir.xyz = Normalize(Vector3f{light_forward.xyz});

                if (light_component->_type != ELightType::kArea)
                    continue;
                memset(light_component->_light._area_points, 0, sizeof(light_component->_light._area_points));
                const f32 half_width = light_component->_light._area_width * 0.5f;
                const f32 half_height = light_component->_light._area_height * 0.5f;
                light_component->_light._area_points[0].x = -half_width;
                light_component->_light._area_points[0].z = half_height;
                light_component->_light._area_points[1].x = half_width;
                light_component->_light._area_points[1].z = half_height;
                light_component->_light._area_points[2].x = half_width;
                light_component->_light._area_points[2].z = -half_height;
                light_component->_light._area_points[3].x = -half_width;
                light_component->_light._area_points[3].z = -half_height;
                const auto &world_matrix = transform_component->GetRenderWorldMatrix();
                for (auto &point : light_component->_light._area_points)
                    TransformCoord(point, world_matrix);
            }
        }

        void LightingSystem::Update(Register &r, f32 delta_time)
        {
            PROFILE_BLOCK_CPU("LightingSystem::Update")
            UpdateLightWorldState(r);
            u32 index = 0;
            if (g_pGfxContext->GetFrameCount() > 5)
            {
                for (auto &comp: r.View<CLightProbe>())
                {
                    const u32 probe_index = index++;
                    const Entity entity = r.GetEntity<CLightProbe>(probe_index);
                    if (!r.IsEntityEnabled(entity) || !r.IsComponentEnabled<CLightProbe>(entity))
                        continue;
                    if (comp._is_dirty || comp._is_update_every_tick)
                    {
                        const auto *transform = r.GetComponent<CLightProbe, TransformComponent>(probe_index);
                        if (transform == nullptr)
                            continue;
                        Camera cam;
                        cam.Position(transform->GetRenderPosition());
                        cam.Near(1.0f);
                        cam.Far(comp._size);
                        cam._layer_mask = 0;
                        cam._layer_mask |= static_cast<u32>(ERenderLayer::kDefault);
                        cam.TargetTexture(comp._cubemap.get());
                        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        if (scene == nullptr || transform == nullptr || comp._cubemap == nullptr || comp._pass == nullptr)
                            continue;
                        const auto cubemap = comp._cubemap;
                        const auto filter = comp._pass;
                        const ObjectId scene_identity = scene->ID();
                        const u64 scene_revision = scene->EditRevision();
                        const u64 local_version = transform->_local_version, world_version = transform->_world_version;
                        const f32 probe_size = comp._size;
                        const Vector3f probe_position = transform->GetRenderPosition();
                        const auto is_current = [scene_identity, scene_revision, entity, cubemap, filter,
                                                 local_version, world_version, probe_size, probe_position]()
                        {
                            auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
                            if (active_scene == nullptr || active_scene->ID() != scene_identity || active_scene->EditRevision() != scene_revision)
                                return false;
                            auto &active_register = active_scene->GetRegister();
                            const auto *probe = active_register.GetComponent<CLightProbe>(entity);
                            const auto *current_transform = active_register.GetComponent<TransformComponent>(entity);
                            return active_register.IsEntityEnabled(entity) && active_register.IsComponentEnabled<CLightProbe>(entity) &&
                                   probe != nullptr && probe->_cubemap == cubemap && probe->_pass == filter && probe->_size == probe_size &&
                                   current_transform != nullptr && !current_transform->_world_dirty &&
                                   current_transform->_local_version == local_version && current_transform->_world_version == world_version &&
                                   current_transform->_render_position == probe_position;
                        };
                        const RenderRequest request = MakeReflectionProbeRenderRequest(std::min(comp._size, QuailtySetting::s_probe_shadow_distance));
                        RenderPipeline::Get().SubmitCapture(*scene, cam, request,
                            [filter, is_current](RDG::RenderGraph &graph, RDG::RGHandle, RenderPassContext &data)
                            {
                                if (!is_current())
                                    return;
                                filter->OnRecordRenderGraph(graph, data);
                            }, is_current, [is_current, entity](bool recorded)
                            {
                                if (recorded && is_current())
                                {
                                    auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
                                    active_scene->GetRegister().GetComponent<CLightProbe>(entity)->_is_dirty = false;
                                }
                            });
                        /*
                        RenderTexture *out_tex = comp._pass->_prefilter_cubemap.get();
                        //RenderTexture *out_tex = comp._cubemap.get();
                        u64 light_probe_data_size = sizeof(LightProbeHeadInfo) + out_tex->TotalByteSize() + comp._pass->_radiance_map->TotalByteSize();
                        u8 *probe_data = new u8[light_probe_data_size];
                        LightProbeHeadInfo header{out_tex->Width(), comp._pass->_radiance_map->Width(), out_tex->PixelFormat()};
                        memcpy(probe_data, &header, sizeof(LightProbeHeadInfo));
                        u64 offset = sizeof(LightProbeHeadInfo);
                        for (u16 j = 1; j <= 6; j++)
                        {
                            auto face = (ECubemapFace) j;
                            for (u16 i = 0; i < out_tex->MipmapLevel() + 1; i++)
                            {
                                const f32 *data = (f32 *) out_tex->ReadBack(i, 0, face);
                                auto [w, h] = out_tex->CurMipmapSize(i);
                                u64 cur_mip_size = w * h * GetPixelByteSize(out_tex->PixelFormat());
                                memcpy(probe_data + offset, data, cur_mip_size);
                                delete[] data;
                                offset += cur_mip_size;
                            }
                        }
                        for (u16 j = 1; j <= 6; j++)
                        {
                            auto face = (ECubemapFace) j;
                            const void *data = comp._pass->_radiance_map->ReadBack(0, 0, face);
                            u64 cur_mip_size = comp._pass->_radiance_map->Width() * comp._pass->_radiance_map->Height() * GetPixelByteSize(comp._pass->_radiance_map->PixelFormat());
                            memcpy(probe_data + offset, data, cur_mip_size);
                            delete[] data;
                            offset += cur_mip_size;
                        }
                        FileManager::CreateFile(ResourceMgr::GetResSysPath("ScreenGrab/light_probe.data"));
                        FileManager::WriteFile(ResourceMgr::GetResSysPath("ScreenGrab/light_probe.data"), false, (u8 *) probe_data,light_probe_data_size);
                        delete[] probe_data;
                        */
                    }
                    if (comp._src_type == 0)
                    {
                        _light_probe_debug_mat->DisableKeyword("DEBUG_REFLECT");
                        _light_probe_debug_mat->SetTexture("_SrcCubeMap", comp._cubemap.get());
                    }
                    else if (comp._src_type == 1)
                    {
                        _light_probe_debug_mat->DisableKeyword("DEBUG_REFLECT");
                        _light_probe_debug_mat->SetTexture("_SrcCubeMap", comp._pass->_radiance_map.get());
                    }
                    else if (comp._src_type == 2)
                    {
                        _light_probe_debug_mat->EnableKeyword("DEBUG_REFLECT");
                        _light_probe_debug_mat->SetTexture("_SrcCubeMap", comp._pass->_prefilter_cubemap.get());
                    }
                    //else if (comp._src_type == 3)
                    //{
                    //    _light_probe_debug_mat->EnableKeyword("DEBUG_REFLECT");
                    //    _light_probe_debug_mat->SetTexture("_SrcCubeMap", _test_prefilter_map.get());
                    //}
                    //else if (comp._src_type == 4)
                    //{
                    //    _light_probe_debug_mat->DisableKeyword("DEBUG_REFLECT");
                    //    _light_probe_debug_mat->SetTexture("_SrcCubeMap", _test_radiance_map.get());
                    //}
                    else {}
                    _light_probe_debug_mat->SetFloat("_mipmap", comp._mipmap);
                    comp._debug_material = _light_probe_debug_mat.get();
                }
            }
            UpdateStaticDiffuseProbeBake(r);
            ProcessVXGI(r);
        }

        struct LightingSystem::StaticProbeBakeState
        {
            Ref<Render::StaticDiffuseProbeData> _data;
            ObjectId _scene_identity = kInvalidObjectId;
            Entity _group = kInvalidEntity;
            Guid _group_guid = Guid::EmptyGuid();
            Vector3f _world_position{};
            Vector3f _size{};
            Guid _previous_asset = Guid::EmptyGuid();
            Vector<u8> _received;
            u32 _readback_count = 0u;
            bool _cancelled = false;
        };

        void LightingSystem::CancelStaticProbeBake(Entity entity)
        {
            AL_ASSERT(Application::IsMainThread());
            if (entity == _static_probe_bake_group)
                CancelStaticDiffuseProbeBake();
        }

        void LightingSystem::CancelStaticDiffuseProbeBake()
        {
            if (_static_probe_bake_state != nullptr)
                _static_probe_bake_state->_cancelled = true;
            _static_probe_bake_state = nullptr;
            _static_probe_bake_data = nullptr;
            _static_probe_bake_cubemap = nullptr;
            _static_probe_bake_active = false;
            _static_probe_bake_next_pass = false;
            _static_probe_bake_group = kInvalidEntity;
        }

        LightingSystem *LightingSystem::ResolveStaticProbeBake(const Ref<StaticProbeBakeState> &state)
        {
            AL_ASSERT(Application::IsMainThread());
            if (state == nullptr || state->_cancelled)
                return nullptr;
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr || scene->ID() != state->_scene_identity)
            {
                state->_cancelled = true;
                return nullptr;
            }
            auto &registry = scene->GetRegister();
            auto *system = registry.GetSystem<LightingSystem>();
            const auto *group = registry.GetComponent<CLightProbeGroup>(state->_group);
            const auto *transform = registry.GetComponent<TransformComponent>(state->_group);
            const auto &count = state->_data->_grid._probe_count;
            if (system == nullptr || system->_static_probe_bake_state != state || !system->_static_probe_bake_active ||
                system->_static_probe_bake_data != state->_data || group == nullptr || transform == nullptr ||
                !registry.IsEntityEnabled(state->_group) || !registry.IsComponentEnabled<CLightProbeGroup>(state->_group) ||
                state->_group_guid.IsEmpty() || scene->GetEntityGuid(state->_group) != state->_group_guid ||
                group->_bake_requested || group->_baked_data != state->_previous_asset ||
                group->_probe_count.x != count.x || group->_probe_count.y != count.y || group->_probe_count.z != count.z ||
                group->_size != state->_size || transform->GetRenderPosition() != state->_world_position)
            {
                state->_cancelled = true;
                return nullptr;
            }
            return system;
        }

        void LightingSystem::CompleteStaticProbeReadback(const Weak<StaticProbeBakeState> &weak_state, u32 probe_index,
                                                         const Render::SphericalHarmonicsL2 &coefficients, bool valid)
        {
            const auto state = weak_state.lock();
            auto *system = ResolveStaticProbeBake(state);
            if (system == nullptr)
                return;
            if (!valid || probe_index >= state->_received.size())
            {
                LOG_ERROR("Static diffuse probe readback failed for probe {}", probe_index);
                system->CancelStaticDiffuseProbeBake();
                return;
            }
            if (state->_received[probe_index] != 0u)
                return;
            auto &bake_data = state->_data;
            memcpy(bake_data->_probes[probe_index]._coefficients, coefficients._coefficients, sizeof(coefficients));
            state->_received[probe_index] = 1u;
            if (++state->_readback_count != bake_data->_probes.size())
                return;

            bake_data->_revision = NextProbeBakeRevision();
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            const String asset_path = std::format("project://StaticDiffuseProbeData_{}.alasset", scene->GetEntityGuid(state->_group).ToString());
            auto &resources = ResourceMgr::Get();
            const Asset *previous_asset = resources.GetAsset(asset_path);
            auto candidate = MakeScope<Asset>(previous_asset != nullptr ? previous_asset->GetGuid() : Guid::Generate(),
                                               StaticDiffuseProbeData::StaticType(), asset_path);
            candidate->_domain = EAssetDomain::kProject;
            candidate->_p_obj = bake_data;
            candidate->MarkDirty();
            // Persist a private candidate before replacing the published object. Failed saves preserve the previous bake and scene revision.
            if (!resources.SaveAsset(candidate.get()) ||
                (previous_asset == nullptr && !resources.SaveAssetDB(EAssetDomain::kProject, candidate.get())))
            {
                LOG_ERROR("Failed to save static diffuse probe bake to {}", asset_path);
                system->CancelStaticDiffuseProbeBake();
                return;
            }
            Asset *asset = previous_asset != nullptr ? resources.CreateAsset(asset_path, bake_data, true) : resources.RegisterAsset(std::move(candidate));
            if (asset == nullptr)
            {
                LOG_ERROR("Failed to publish saved static diffuse probe bake to {}", asset_path);
                system->CancelStaticDiffuseProbeBake();
                return;
            }
            resources.RegisterResource(asset_path, bake_data);
            if (previous_asset != nullptr)
            {
                auto &registry = resources.GetMutableAssetRegistry();
                registry.Publish(registry.GetOrCreateHandle<Object>(asset->GetGuid()), std::static_pointer_cast<const Object>(bake_data), asset->_artifact_key);
            }
            asset->MarkSaved(asset->GetRevision());
            scene->GetRegister().GetComponent<CLightProbeGroup>(state->_group)->_baked_data = asset->GetGuid();
            scene->MarkEdited();
            LOG_INFO("Baked {} static diffuse probes (pass {}/{}) to {}", bake_data->_probes.size(),
                     system->_static_probe_bake_pass + 1u, system->_static_probe_bake_pass_count, asset_path);
            system->_static_probe_bake_active = false;
            system->_static_probe_bake_data = nullptr;
            system->_static_probe_bake_cubemap = nullptr;
            system->_static_probe_bake_state = nullptr;
            system->_static_probe_bake_next_pass = system->_static_probe_bake_pass + 1u < system->_static_probe_bake_pass_count;
            if (system->_static_probe_bake_next_pass)
                LOG_INFO("Static diffuse probe bake pass {}/{} finished; the next pass bakes with this GI",
                         system->_static_probe_bake_pass + 1u, system->_static_probe_bake_pass_count);
        }

        void LightingSystem::UpdateStaticDiffuseProbeBake(Register &r)
        {
            AL_ASSERT(Application::IsMainThread());
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr || &scene->GetRegister() != &r)
            {
                CancelStaticDiffuseProbeBake();
                return;
            }
            if (_static_probe_bake_state != nullptr && ResolveStaticProbeBake(_static_probe_bake_state) == nullptr)
                CancelStaticDiffuseProbeBake();
            if (!_static_probe_bake_active)
            {
                // 多遍烘焙：上一遍结束后自动用同一组再跑一遍，上一遍烘出的 GI 会作为间接光参与本次 capture。
                // 单遍烘焙等于零弹射（capture 里只有直接光 + 天空 IBL），室内间接光会明显偏弱。
                bool continue_pass = _static_probe_bake_next_pass;
                _static_probe_bake_next_pass = false;
                if (const auto *requested_group = r.GetComponent<CLightProbeGroup>(_static_probe_bake_group);
                    requested_group != nullptr && requested_group->_bake_requested)
                    continue_pass = false;
                if (continue_pass && (_static_probe_bake_pass + 1u >= _static_probe_bake_pass_count ||
                                      _static_probe_bake_group == kInvalidEntity))
                    continue_pass = false;
                if (continue_pass)
                    ++_static_probe_bake_pass;

                u32 group_index = 0u;
                for (auto &group : r.View<CLightProbeGroup>())
                {
                    const Entity entity = r.GetEntity<CLightProbeGroup>(group_index++);
                    if (continue_pass)
                    {
                        if (entity != _static_probe_bake_group || !r.IsEntityEnabled(entity) || !r.IsComponentEnabled<CLightProbeGroup>(entity))
                            continue;
                    }
                    else if (!group._bake_requested || !r.IsEntityEnabled(entity) ||
                             !r.IsComponentEnabled<CLightProbeGroup>(entity))
                        continue;

                    if (!continue_pass)
                    {
                        group._bake_requested = false;
                        _static_probe_capture_requested = group._capture_bake_requested;
                        group._capture_bake_requested = false;
                        _static_probe_bake_pass = 0u;
                        _static_probe_bake_pass_count = std::max(1u, QuailtySetting::s_static_probe_bake_pass_count);
                    }

                    const auto *transform = r.GetComponent<TransformComponent>(entity);
                    if (transform == nullptr)
                        continue;

                    _static_probe_bake_group = entity;
                    _static_probe_bake_index = 0u;
                    u64 previous_revision = 0u;
                    if (!group._baked_data.IsEmpty())
                        if (const auto previous_data = ResourceMgr::Get().Load<Render::StaticDiffuseProbeData>(group._baked_data); previous_data != nullptr)
                            previous_revision = previous_data->_revision;
                    _static_probe_bake_data = MakeRef<Render::StaticDiffuseProbeData>("StaticDiffuseProbeData");
                    _static_probe_bake_data->_revision = NextProbeBakeRevision(previous_revision);
                    _static_probe_bake_data->_grid._probe_count = group._probe_count;
                    _static_probe_bake_data->_grid._origin = Vector3f(
                        group._probe_count.x > 1 ? -group._size.x * 0.5f : 0.0f,
                        group._probe_count.y > 1 ? -group._size.y * 0.5f : 0.0f,
                        group._probe_count.z > 1 ? -group._size.z * 0.5f : 0.0f);
                    _static_probe_bake_data->_grid._spacing = Vector3f(
                        group._probe_count.x > 1 ? group._size.x / static_cast<f32>(group._probe_count.x - 1) : 1.0f,
                        group._probe_count.y > 1 ? group._size.y / static_cast<f32>(group._probe_count.y - 1) : 1.0f,
                        group._probe_count.z > 1 ? group._size.z / static_cast<f32>(group._probe_count.z - 1) : 1.0f);
                    _static_probe_bake_data->_probes.resize(_static_probe_bake_data->_grid.ProbeCount());
                    _static_probe_bake_state = MakeRef<StaticProbeBakeState>();
                    _static_probe_bake_state->_data = _static_probe_bake_data;
                    _static_probe_bake_state->_scene_identity = scene->ID();
                    _static_probe_bake_state->_group = entity;
                    _static_probe_bake_state->_group_guid = scene->GetEntityGuid(entity);
                    _static_probe_bake_state->_world_position = transform->GetRenderPosition();
                    _static_probe_bake_state->_size = group._size;
                    _static_probe_bake_state->_previous_asset = group._baked_data;
                    _static_probe_bake_state->_received.resize(_static_probe_bake_data->_probes.size(), 0u);
                    _static_probe_preview_group = entity;
                    _static_probe_preview_cubemaps.clear();
                    _static_probe_preview_cubemaps.resize(_static_probe_bake_data->_probes.size());
                    _static_probe_bake_cubemap = nullptr;
                    _static_probe_bake_active = !_static_probe_bake_data->_probes.empty();
                    if (!_static_probe_bake_active)
                    {
                        LOG_ERROR("Failed to initialize static diffuse probe bake resources");
                        CancelStaticDiffuseProbeBake();
                        _static_probe_preview_cubemaps.clear();
                        _static_probe_preview_group = kInvalidEntity;
                    }
                    break;
                }
            }

            if (!_static_probe_bake_active)
                return;

            auto *group = r.GetComponent<CLightProbeGroup>(_static_probe_bake_group);
            const auto *transform = r.GetComponent<TransformComponent>(_static_probe_bake_group);
            if (group == nullptr || transform == nullptr || _static_probe_bake_data == nullptr)
            {
                CancelStaticDiffuseProbeBake();
                return;
            }
            // All captures can be submitted before their asynchronous readbacks finish. Keep this pass alive until every result arrives.
            if (_static_probe_bake_index >= _static_probe_bake_data->_probes.size())
                return;

            const auto &grid = _static_probe_bake_data->_grid;
            const u32 probe_index = _static_probe_bake_index++;
            const i32 x = static_cast<i32>(probe_index % static_cast<u32>(grid._probe_count.x));
            const u32 yz = probe_index / static_cast<u32>(grid._probe_count.x);
            const i32 y = static_cast<i32>(yz % static_cast<u32>(grid._probe_count.y));
            const i32 z = static_cast<i32>(yz / static_cast<u32>(grid._probe_count.y));
            const Vector3f local_position = grid._origin + Vector3f(
                static_cast<f32>(x) * grid._spacing.x, static_cast<f32>(y) * grid._spacing.y,
                static_cast<f32>(z) * grid._spacing.z);
            Ref<Render::RenderTexture> &cubemap = _static_probe_preview_cubemaps[probe_index];
            cubemap = Render::RenderTexture::Create(64u, std::format("StaticDiffuseProbeBake_{}", probe_index),
                                                     Render::ERenderTargetFormat::kDefaultHDR, false, true, false);
            if (cubemap == nullptr)
            {
                LOG_ERROR("Failed to create static diffuse probe cubemap {}", probe_index);
                CancelStaticDiffuseProbeBake();
                _static_probe_preview_cubemaps.clear();
                _static_probe_preview_group = kInvalidEntity;
                return;
            }
            _static_probe_bake_cubemap = cubemap;
            Camera camera;
            camera.Position(transform->GetRenderPosition() + local_position);
            camera.Near(0.01f);
            camera.Far(std::max(group->_size.x, std::max(group->_size.y, group->_size.z)) * 2.0f);
            camera._layer_mask = static_cast<u32>(ERenderLayer::kDefault);
            camera.TargetTexture(cubemap.get());
            if (_static_probe_capture_requested)
            {
                g_pGfxContext->TakePixCapture();
#if AILU_ENABLE_FRAME_DEBUGGER
                Render::FrameDebugger::FrameCaptureOptions capture_options;
                capture_options._output_mode = Render::FrameDebugger::EFrameCaptureOutputMode::kMetadataOnly;
                Render::FrameDebugger::FrameCaptureService::RequestCapture(capture_options);
#endif
                LOG_INFO("Static diffuse probe PIX capture requested; the next probe frame contains all six cubemap faces.");
                _static_probe_capture_requested = false;
            }
            RenderRequest request = MakeStaticDiffuseProbeRenderRequest(QuailtySetting::s_probe_shadow_distance);
            if (_static_probe_bake_pass > 0u)
            {
                // 第 2 遍起：把上一遍烘出的 GI 一起算进 capture，补上单遍烘焙缺失的弹射光能
                request._feature_flags |= kRenderFeatureStaticDiffuseGi;
            }
            const Weak<StaticProbeBakeState> weak_state = _static_probe_bake_state;
            const auto projector = _static_probe_projector;
            const auto is_current = [weak_state]() { return ResolveStaticProbeBake(weak_state.lock()) != nullptr; };
            const u64 sequence = RenderPipeline::Get().SubmitCapture(*scene, camera, request,
                [projector, weak_state, probe_index](RDG::RenderGraph &graph, RDG::RGHandle cubemap_handle, RenderPassContext &)
                {
                    const auto state = weak_state.lock();
                    if (ResolveStaticProbeBake(state) == nullptr)
                        return;
                    // Probe projection never binds the global environment SH buffer.
                    const RDG::RGHandle sh_handle = projector->RecordRenderGraph(graph, cubemap_handle);
                    if (!sh_handle.IsValid())
                    {
                        state->_cancelled = true;
                        LOG_ERROR("Failed to record static diffuse probe SH projection");
                        return;
                    }
                    graph.AddPass("StaticDiffuseProbeReadback", RDG::PassDesc{RDG::EPassType::kCopy},
                        [sh_handle](RDG::RenderGraphBuilder &builder) { builder.Read(sh_handle, EResourceUsage::kCopySrc); },
                        [projector, weak_state, probe_index, sh_handle](RDG::RenderGraph &render_graph, CommandBuffer *cmd,
                                                                      const RenderPassContext &)
                        {
                            cmd->ReadbackBuffer(render_graph.Resolve<GPUBuffer>(sh_handle), false, sizeof(Render::SphericalHarmonicsL2),
                                [weak_state, probe_index](const u8 *bytes, u32 size)
                                {
                                    Render::SphericalHarmonicsL2 coefficients{};
                                    bool valid = bytes != nullptr && size >= sizeof(coefficients);
                                    if (valid)
                                    {
                                        memcpy(&coefficients, bytes, sizeof(coefficients));
                                        for (const auto &coefficient : coefficients._coefficients)
                                            valid = valid && std::isfinite(coefficient.x) && std::isfinite(coefficient.y) &&
                                                    std::isfinite(coefficient.z) && std::isfinite(coefficient.w);
                                    }
                                    // Fence-complete bytes are copied on the worker; Scene/asset publication belongs to the main thread.
                                    Application::Get()._dispatcher.Enqueue([weak_state, probe_index, coefficients, valid]()
                                    {
                                        CompleteStaticProbeReadback(weak_state, probe_index, coefficients, valid);
                                    });
                                });
                        });
                }, is_current, [weak_state](bool recorded)
                {
                    if (!recorded)
                        if (const auto state = weak_state.lock(); state != nullptr)
                            state->_cancelled = true;
                });
            if (sequence == 0u)
                CancelStaticDiffuseProbeBake();
        }

        void LightingSystem::ProcessVXGI(Register &r)
        {
            for (auto &vxgi: r.View<CVXGI>())
            {
                auto t = r.GetComponent<CVXGI, TransformComponent>(0);
                if (auto cam_comp = r.GetComponent<CVXGI, CCamera>(0); cam_comp != nullptr)
                {
                    auto &cam = cam_comp->_camera;
                    if (cam.Type() == ECameraType::kOrthographic)
                    {
                        LOG_WARNING("VXGI only support perspective camera!");
                    }
                    else
                    {
                        auto aabb = Camera::GetBoundingAABB(cam, 0.f, vxgi._distance);
                        auto box_size = aabb.Size();
                        f32 voxel_size = box_size.x > box_size.y ? box_size.x : box_size.y;
                        voxel_size = box_size.z > voxel_size ? box_size.z : voxel_size;
                        //cam._is_gen_voxel = true;
                        vxgi._center = aabb.Center();
                        vxgi._size = Vector3f(voxel_size);
                        vxgi._grid_size = vxgi._size / Vector3f((f32)vxgi._grid_num.x,(f32) vxgi._grid_num.y,(f32) vxgi._grid_num.z);
                        aabb._min = vxgi._center - vxgi._size * 0.5f;
                        aabb._max = vxgi._center + vxgi._size * 0.5f;
                        Gizmo::DrawAABB(aabb, Colors::kYellow);
                    }
                    if (vxgi._is_draw_grid)
                        DebugDrawer::DebugWireframe(vxgi, t->GetRenderWorldMatrix(), Colors::kGreen);
                    Camera::sCurrent->_is_gen_voxel = true;
                }
                break;
            }
        }
        #pragma endregion
    }// namespace ECS
    //namespace ECS
}// namespace Ailu
