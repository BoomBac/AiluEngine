#include "Scene/CloudStructureAtlas.h"
#include "Scene/CloudStructureCurves.h"
#include "Framework/Common/Log.h"
#include "Render/Shader.h"
#include "Render/RenderingData.h"
#include "pch.h"

#include "Render/Environment.h"
#include "Weather/WeatherRuntimeSnapshot.h"
#include "Render/Camera.h"
#include "Render/ShaderInterop.h"
#include "Render/M4AtmosphereSettings.h"
#include "Render/Features/CommonPasses.h"
#include "Scene/Scene.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/LightUnits.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/CloudCoveragePaint.h"
#include "Render/CloudCoveragePreview.h"
#include <mutex>
#include <cstdlib>
#include "Assets/VolumeTextureImport.h"
#include "Assets/AssetEditor.h"
#include "Framework/Interface/ImportSettings.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/LocalVolumetricCloudComponent.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/FrameResource.h"
#include <atomic>
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/RenderGraph/RenderGraph.h"

namespace Ailu::Render
{
    namespace
    {
        struct CoveragePreviewSlot
        {
            std::mutex _mutex;
            Weak<SceneManagement::SceneLifetimeReference> _scene;
            ObjectId _scene_id = 0u;
            Guid _entity = Guid::EmptyGuid();
            CloudCoveragePreview _value;
        };

        CoveragePreviewSlot &CoveragePreviewState()
        {
            static CoveragePreviewSlot slot;
            return slot;
        }

        bool SameColor(const Color &lhs, const Color &rhs)
        {
            return lhs.r == rhs.r && lhs.g == rhs.g && lhs.b == rhs.b && lhs.a == rhs.a;
        }

        // 主光转过约 5 度以内不重烘环境 cubemap。绕场景旋转主光时若每帧重烘，
        // 会逐帧重建 512 的 cubemap + radiance + prefilter + SH 投影，形成 GPU 尖峰。
        constexpr f32 kMainlightRebakeCosThreshold = 0.996f;

        bool IsMainlightRebakeRequired(const Vector3f &current, const Vector3f &baked)
        {
            const f32 current_length_sq = SqrMagnitude(current);
            const f32 baked_length_sq = SqrMagnitude(baked);
            // 只有"当前有主光但从未按该方向烘过"才强制重烘。当前没有主光（零向量）由调用方
            // 处理：无方向光的场景不应每帧重烘环境。
            if (baked_length_sq < kFloatEpsilon)
                return true;
            if (current_length_sq < kFloatEpsilon)
                return false;
            const f32 cos_angle = DotProduct(current, baked) / sqrt(current_length_sq * baked_length_sq);
            return cos_angle < kMainlightRebakeCosThreshold;
        }
    }

    CloudCoveragePreview ReadCloudCoveragePreview(const SceneManagement::Scene &scene, const Guid &entity)
    {
        auto &slot = CoveragePreviewState();
        const std::lock_guard lock(slot._mutex);
        return slot._scene_id == scene.ID() && !slot._scene.expired() && slot._entity == entity ? slot._value : nullptr;
    }

    bool ReplaceCloudCoveragePreview(const SceneManagement::Scene &scene, const Guid &entity,
                                     const CloudCoveragePreview &expected, CloudCoveragePreview value)
    {
        const auto lifetime = scene.LifetimeReference().lock();
        if (!lifetime || entity.IsEmpty())
            return false;
        auto &slot = CoveragePreviewState();
        const std::lock_guard lock(slot._mutex);
        const auto current_owner = slot._scene.lock();
        if (current_owner && slot._value && (current_owner != lifetime || slot._entity != entity))
            return false;
        if ((current_owner ? slot._value : nullptr) != expected)
            return false;
        slot._scene = value ? lifetime : nullptr;
        slot._scene_id = value ? scene.ID() : 0u;
        slot._entity = value ? entity : Guid::EmptyGuid();
        slot._value = std::move(value);
        return true;
    }


    // The LUT lookup coordinates depend only on the medium and planetary radii.
    // A sun/camera move, a new anchor, or enabling the visible analytic ground
    // must not rebuild the incident-radiance field. Quality and shader revision
    // are part of the key so an old-layout solution cannot masquerade as new.
    // Implementation-private state of the authored weather medium. It shares the
    // existing per-environment PImpl lifetime; render snapshots remain unchanged.
    struct CloudShapeFlowRuntime
    {
        using FlowGrid=ECS::CloudCoveragePaint::FlowGrid;
        using DisplacementGrid=ECS::CloudCoveragePaint::DisplacementGrid;
        FlowGrid velocity{};
        DisplacementGrid displacement{};
        String payload;
        u8 speed=ECS::CloudCoveragePaint::kDefaultFlowSpeed;
        bool has_flow=false, dirty=false;
        Ref<Texture2D> requested_base, ready, pending;
        ObjectId scene=0u;
        Guid entity=Guid::EmptyGuid();
        Vector4f domain=Vector4f::kZero;
        u64 frame=0u, last_frame=~0ull, ticks=0u;
        float accumulator=0.f;

        static Ref<Texture2D> BuildAtlas(const Ref<Texture2D> &base,const DisplacementGrid &d,u8 speed)
        {
            namespace Paint=ECS::CloudCoveragePaint;
            constexpr u16 size=128;
            if(!base||base->Width()!=size||base->Height()!=size)return {};
            const auto input=base->TryGetCpuMipData(0);
            if(input.size()!=size_t(size)*size*4)return {};
            Vector<u8> bytes(size_t(size)*size*8);
            for(u16 y=0;y<size;++y)for(u16 x=0;x<size;++x)
            {
                const size_t src=(size_t(y)*size+x)*4, dst=(size_t(y)*size*2+x)*4;
                std::copy_n(input.data()+src,4,bytes.data()+dst);
                const auto packed=Paint::PackDisplacement(Paint::SampleDisplacement(d,(x+.5f)/size,(y+.5f)/size));
                std::copy(packed.begin(),packed.end(),bytes.data()+dst+size*4);
            }
            // Left tile R/BA are coverage/type. G is private feature metadata:
            // first pixel erosion code, second pixel flow speed (zero=paused).
            bytes[5]=speed;
            auto atlas=Texture2D::Create(size*2,size,ETextureFormat::kRGBA8UNorm);
            atlas->Name("Environment Cloud Coverage + Flow");
            atlas->SetPixelData(bytes.data(),0);atlas->Apply();
            return atlas;
        }

        Ref<Texture2D> Resolve(const Ref<Texture2D> &base,const String &encoded,ObjectId sid,const Guid &eid,Vector4f bounds)
        {
            namespace Paint=ECS::CloudCoveragePaint;
            if(scene!=sid||entity!=eid||domain.x!=bounds.x||domain.y!=bounds.y||domain.z!=bounds.z||domain.w!=bounds.w)
            {
                scene=sid;entity=eid;domain=bounds;
                displacement={};accumulator=0.f;ticks=0;
                requested_base.reset();ready.reset();pending.reset();dirty=true;
                last_frame=~0ull;
            }
            if(payload!=encoded)
            {
                payload=encoded;
                const auto doc=Paint::DecodeDocument(encoded);
                const bool enabled=Paint::HasFlow(doc._flow);
                if(!enabled){displacement={};accumulator=0.f;}
                if(velocity!=doc._flow||speed!=doc._flow_speed||has_flow!=enabled)
                {
                    velocity=doc._flow;speed=doc._flow_speed;has_flow=enabled;
                    dirty=true;pending.reset();
                }
            }
            if(!has_flow||!base||bounds.z<=0.f)
            {
                requested_base.reset();ready.reset();pending.reset();last_frame=frame;return base;
            }
            if(requested_base!=base)
            {
                requested_base=base;pending.reset();dirty=true;
            }
            if(pending&&pending->IsReady())ready=std::exchange(pending,{});
            if(last_frame!=frame)
            {
                last_frame=frame;
                if(speed)
                {
                    const float dt=std::clamp(TimeMgr::s_delta_time,0.f,.25f);
                    if(std::isfinite(dt))accumulator=std::min(accumulator+dt,4.f*Paint::kFlowTickSeconds);
                }
                else accumulator=0.f;
            }
            if(!pending)
            {
                bool advanced=false;
                while(speed&&accumulator>=Paint::kFlowTickSeconds)
                {
                    displacement=Paint::AdvanceDisplacement(velocity,displacement,1.f/bounds.z,
                        speed*.25f,Paint::kFlowTickSeconds);
                    accumulator-=Paint::kFlowTickSeconds;advanced=true;++ticks;
                }
                if(dirty||advanced)
                {
                    pending=BuildAtlas(base,displacement,speed);
                    if(pending)dirty=false;
                    if(std::getenv("AILU_CLOUD_FLOW_TRACE")&&advanced&&ticks%10==0)
                        LOG_INFO("Cloud local flow tick {} frame {}",ticks,frame);
                }
            }
            // Immutable atlas snapshots: never publish an upload still in flight.
            return ready?ready:base;
        }
    };

    struct EnvironmentSystem::AtmosphereLutState
    {
        CloudShapeFlowRuntime _cloud_flow;
        enum class Quality : u8 { kLegacy, kFast, kHigh };
        struct Key
        {
            AtmosphereMediumSettings _medium;
            Quality _quality = Quality::kLegacy;
            u64 _shader_revision = 0;
            bool operator==(const Key &) const = default;
        };
        struct Entry
        {
            Key _key;
            ECS::EnvironmentCloudSettings _author;
            Ref<RenderTexture> _trans, _ms;
        };
        struct SceneState
        {
            Ref<Entry> _published;
            Key _requested{};
            bool _has_request = false;
            u64 _changed_at = 0, _last_seen = 0;
        };
        struct Job
        {
            Ref<Entry> _result;
            Ref<ComputeShader> _shader;
            std::array<Ref<RenderTexture>,2> _scratch;
            ObjectId _owner = 0;
            std::atomic<u32> _recorded{0};
            u64 _last_frame = ~0ull;
            u32 OrderCount() const
            {
                return _result->_key._quality == Quality::kHigh ? 8u :
                    (_result->_key._quality == Quality::kFast ? 6u : 0u);
            }
            // The high preset's first dispatches were about 19-24 ms on the
            // validation GTX1050. 4-row stripes bound one high stage to ~1/8
            // of an order, without changing the numerical result.
            u32 RowsPerChunk() const { return _result->_key._quality==Quality::kHigh ? 4u : 32u; }
            u32 ChunksPerOrder() const { return 32u/RowsPerChunk(); }
            u32 TotalSteps() const { return OrderCount() ? OrderCount()*ChunksPerOrder()+2u : 2u; }
        };
        Ref<Entry> _fallback;
        Vector<Ref<Entry>> _cache;
        HashMap<ObjectId, SceneState> _scenes;
        Ref<Job> _job;
        u64 _last_work_frame = ~0ull;

        static Quality RequestedQuality(const ECS::EnvironmentCloudSettings &settings)
        {
            // Keep the existing serialized Cloud Quality control. Explicit process
            // overrides remain useful for regression tests and compatibility.
            if (const char *mode=std::getenv("AILU_ATMOSPHERE_MS_TRIAL"))
            {
                const std::string_view value(mode);
                if (value=="legacy") return Quality::kLegacy;
                if (value=="l2") return Quality::kHigh;
                if (value=="l2fast") return Quality::kFast;
            }
            return settings._cloud_high_quality ? Quality::kHigh : Quality::kFast;
        }
        static Key MakeKey(const ECS::EnvironmentCloudSettings &settings, Quality quality, u64 revision)
        {
            auto medium=ResolveAtmosphereMedium(settings,true);
            medium._planet.x=medium._planet.y=medium._planet.z=0.f;
            medium._planet_extra.z=0.f;
            return {medium,quality,revision};
        }
        static bool Ready(const Ref<ComputeShader> &shader, const char *name)
        {
            if (!shader) return false;
            const auto k=shader->FindKernel(name);
            return shader->IsKernelValid(k) &&
                shader->GetKernelVariantState(k,shader->ActiveVariant(k))==EShaderVariantState::kReady;
        }
        static bool Ready(const Ref<ComputeShader> &shader, Quality quality)
        {
            if (!Ready(shader,"TransmittanceGen") || !Ready(shader,"SkyLightGen")) return false;
            if (quality==Quality::kLegacy) return Ready(shader,"MultiScattGen");
            if (!Ready(shader,"MSFinalize")) return false;
            return quality==Quality::kHigh ?
              Ready(shader,"MSOrderFirst") && Ready(shader,"MSOrderNext") :
              Ready(shader,"MSFastFirst") && Ready(shader,"MSFastDirectional") &&
              Ready(shader,"MSFastToScalar") && Ready(shader,"MSFastScalar");
        }
        Ref<Entry> Find(const Key &key)
        {
            auto it=std::find_if(_cache.begin(),_cache.end(),[&](const auto &entry){return entry->_key==key;});
            if (it==_cache.end()) return {};
            auto hit=*it;
            _cache.erase(it);
            _cache.push_back(hit);
            return hit;
        }
        void Remember(const Ref<Entry> &entry)
        {
            std::erase_if(_cache,[&](const auto &e){return e->_key==entry->_key;});
            _cache.push_back(entry);
            if (_cache.size()>4u) _cache.erase(_cache.begin());
        }
        void Start(const Key &key, const ECS::EnvironmentCloudSettings &settings,
                   const Ref<ComputeShader> &shader, ObjectId owner)
        {
            auto job=MakeRef<Job>();
            job->_result=MakeRef<Entry>();
            job->_result->_key=key;
            job->_result->_author=settings;
            // Two logical 256x64 tiles: existing RGB transport and colorimetric incident sunlight.
            job->_result->_trans=RenderTexture::Create(512u,64u,"_AtmospherePendingTLUT",
                ERenderTargetFormat::kRGBAHalf,false,false,true);
            job->_result->_ms=RenderTexture::Create(job->OrderCount()?416u:64u,32u,"_AtmospherePendingMSLUT",
                ERenderTargetFormat::kRGBAHalf,false,false,true);
            if (job->OrderCount())
                for (u32 i=0;i<2;++i)
                    job->_scratch[i]=RenderTexture::Create(832u,32u,"_AtmosphereMSPing"+std::to_string(i),
                        ERenderTargetFormat::kRGBAFloat,false,false,true);
            job->_shader=shader;
            job->_owner=owner;
            _job=std::move(job);
            LOG_INFO("Atmosphere LUT staged build: {} orders, scene {}",_job->OrderCount(),owner);
        }
        void AdvancePublication(u64 frame)
        {
            // A dispatch is marked only by the executing graph callback. Publication
            // waits for the next producing frame, after earlier queue submissions.
            // FrameResource retains the recorded resources through their fence.
            if (_job && _job->_last_frame!=~0ull && _job->_last_frame<frame &&
                _job->_recorded.load(std::memory_order_acquire)==_job->TotalSteps())
            {
                Remember(_job->_result);
                LOG_INFO("Atmosphere LUT staged build ready: {} orders",_job->OrderCount());
                _job.reset();
            }
            std::erase_if(_scenes,[&](const auto &entry){return frame>entry.second._last_seen && frame-entry.second._last_seen>120u;});
        }
        Ref<Entry> Resolve(const ECS::EnvironmentCloudSettings &settings, ObjectId scene, u64 frame,
                           const Ref<ComputeShader> &shader, u64 revision)
        {
            AdvancePublication(frame);
            auto &s=_scenes[scene];
            s._last_seen=frame;
            auto quality=RequestedQuality(settings);
            // If the selected solver cannot compile on this backend, preserve
            // physically correct authored parameters via the legacy closure.
            // Retry the preferred mode when its kernels become ready.
            if (!Ready(shader,quality) && Ready(shader,Quality::kLegacy))
                quality=Quality::kLegacy;
            const auto desired=MakeKey(settings,quality,revision);
            if (!s._published)
            {
                s._published=_fallback;
                // New scene with the same physical medium: use any complete
                // cached solution while a different quality preset is built.
                for (auto it=_cache.rbegin();it!=_cache.rend();++it)
                    if ((*it)->_key._medium==desired._medium && (*it)->_key._shader_revision==desired._shader_revision)
                    { s._published=*it; break; }
            }
            if (!s._has_request || !(s._requested==desired))
            {
                s._requested=desired;
                s._changed_at=frame;
                s._has_request=true;
                // Rapid edits from this owner supersede the unpublished calculation.
                // Requests from another scene do not starve an in-flight job.
                if (_job && _job->_owner==scene && !(_job->_result->_key==desired))
                    _job.reset();
            }
            if (auto hit=Find(desired))
                s._published=hit;
            else if (!(s._published->_key==desired) && !_job &&
                     frame>=s._changed_at && frame-s._changed_at>=2u &&
                     Ready(shader,desired._quality))
                Start(desired,settings,shader,scene);
            return s._published;
        }

        void RecordStep(RDG::RenderGraph &graph, RenderPassContext &data)
        {
            auto job=_job;
            if (!job || _last_work_frame==data._frame._frame_index) return;
            const u32 stage=job->_recorded.load(std::memory_order_acquire);
            if (stage>=job->TotalSteps() || (job->_last_frame!=~0ull && job->_last_frame>=data._frame._frame_index)) return;
            // Import exactly the persistent two ping-pong textures; retain resources
            // for the frame even when a later edit cancels this job.
            if (auto *frame=data._frame._frame_resource)
            {
                frame->RetainAssetSnapshot(job->_result->_trans);
                frame->RetainAssetSnapshot(job->_result->_ms);
                for (const auto &scratch:job->_scratch) frame->RetainAssetSnapshot(scratch);
                frame->RetainAssetSnapshot(job->_shader);
            }
            const auto trans=graph.Import(job->_result->_trans.get());
            const u32 orders=job->OrderCount();
            const bool trans_stage=stage==0;
            const bool legacy=orders==0u;
            const bool finalize=!legacy && stage==orders*job->ChunksPerOrder()+1u;
            const u32 order=stage?(stage-1u)/job->ChunksPerOrder():0u;
            const u32 row=stage?((stage-1u)%job->ChunksPerOrder())*job->RowsPerChunk():0u;
            const u32 rows=job->RowsPerChunk();
            RDG::RGHandle input{},target{};
            const char *name=nullptr;
            String label;
            if (trans_stage)
            {
                target=trans;name="TransmittanceGen";label="EnvironmentTransmittanceLUT";
            }
            else if (legacy)
            {
                input=trans;target=graph.Import(job->_result->_ms.get());name="MultiScattGen";label="EnvironmentMultiScatterLUT";
            }
            else if (finalize)
            {
                input=graph.Import(job->_scratch[(orders-1u)%2u].get());
                target=graph.Import(job->_result->_ms.get());name="MSFinalize";label="EnvironmentMS_Finalize";
            }
            else
            {
                input=order?graph.Import(job->_scratch[(order-1u)%2u].get()):trans;
                target=graph.Import(job->_scratch[order%2u].get());
                name=job->_result->_key._quality==Quality::kFast ?
                    (order==0?"MSFastFirst":order==1?"MSFastDirectional":order==2?"MSFastToScalar":"MSFastScalar") :
                    (order==0?"MSOrderFirst":"MSOrderNext");
                label="EnvironmentMS_Order"+std::to_string(order+1u);
                if(rows<32u)label+="_Rows"+std::to_string(row);
            }
            if (!Ready(job->_shader,name)) return;
            auto out=std::make_shared<RDG::RGHandle>();
            graph.AddPass(label,RDG::PassDesc{RDG::EPassType::kCompute},
              [input,target,out](RDG::RenderGraphBuilder &b)
              {
                if (input.IsValid()) b.Read(input);
                *out=b.Write(target,EResourceUsage::kWriteUAV);
              },
              [job,out,input,stage,trans_stage,legacy,finalize,order,row,rows,name](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
              {
                if (!Ready(job->_shader,name)) return;
                const auto shader=job->_shader;
                const auto k=shader->FindKernel(name);
                const auto &medium=job->_result->_key._medium;
                shader->SetVector("_AtmosphereMie",medium._mie);
                shader->SetVector("_AtmosphereDensity",medium._density);
                shader->SetVector("_AtmosphereOzone",medium._ozone);
                shader->SetVector("_AtmosphereLutPlanet",medium._planet);
                shader->SetVector("_AtmosphereLutPlanetExtra",medium._planet_extra);
                if (trans_stage)
                {
                    shader->SetTexture(k,"_TransmittanceLUT",g.Resolve<Texture>(*out));
                    cmd->Dispatch(shader.get(),k,16u,4u,1u);
                }
                else if (legacy)
                {
                    shader->SetTexture(k,"_TexTransmittanceLUT",g.Resolve<Texture>(input));
                    shader->SetTexture(k,"_MultScatterLUT",g.Resolve<Texture>(*out));
                    cmd->Dispatch(shader.get(),k,2u,2u,1u);
                }
                else if (finalize)
                {
                    shader->SetTexture(k,"_MSPrevious",g.Resolve<Texture>(input));
                    shader->SetTexture(k,"_MultScatterLUT",g.Resolve<Texture>(*out));
                    cmd->Dispatch(shader.get(),k,26u,2u,1u);
                }
                else
                {
                    shader->SetTexture(k,order?"_MSPrevious":"_TexTransmittanceLUT",g.Resolve<Texture>(input));
                    shader->SetTexture(k,"_MSNext",g.Resolve<Texture>(*out));
                    if (rows<32u) shader->SetVector("_AtmosphereMSWork",Vector4f(float(row),0,0,0));
                    cmd->Dispatch(shader.get(),k,32u,rows,1u);
                }
                job->_recorded.store(stage+1u,std::memory_order_release);
              });
            job->_last_frame=data._frame._frame_index;
            _last_work_frame=data._frame._frame_index;
            if (std::getenv("AILU_ATMOSPHERE_MS_TRACE"))
                LOG_INFO("Atmosphere LUT stage {}/{} frame {} {}",stage+1u,job->TotalSteps(),_last_work_frame,label);
        }
    };

    EnvironmentSystem::~EnvironmentSystem() = default;


    EnvironmentSystem::EnvironmentSystem()
    {
        _fallback_cubemap = RenderTexture::Create(1u, "EnvironmentFallback", ERenderTargetFormat::kDefaultHDR, true, true, true);
        _procedural_material = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/skybox.alasset").ResolveMutableSnapshot().get(),
                                                  "ProceduralSkyIBL");
        _debug_material = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/cubemap_debug.alasset").ResolveMutableSnapshot().get(),
                                            "EnvironmentDebug");
        _runtime._debug_material = _debug_material.get();
        _lut_generator =
                AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/atmosphere_lut_gen.alasset");
        const auto lut_generator_snapshot = _lut_generator.Get();
        _transmittance_lut_kernel = lut_generator_snapshot->FindKernel("TransmittanceGen");
        _mult_scatter_lut_kernel = lut_generator_snapshot->FindKernel("MultiScattGen");
        _sky_lut_kernel = lut_generator_snapshot->FindKernel("SkyLightGen");
        // Keep the logical dispatch size; one thread writes matching texels to both tiles.
        _transmittance_lut = RenderTexture::Create(_transmittance_lut_size.x * 2, _transmittance_lut_size.y,
                                                   "_EnvironmentTransmittanceLUT", ERenderTargetFormat::kRGBAHalf, false, false, true);
        // Left half: total MS, right half: its physically separated ground contribution.
        // One logical 32x32 dispatch writes both tiles; no second asset or public layout.
        _mult_scatter_lut = RenderTexture::Create(_mult_scatter_lut_size.x * 2, _mult_scatter_lut_size.y,
                                                  "_EnvironmentMultScatterLUT", ERenderTargetFormat::kRGBAHalf, false, false, true);
        _sky_view_lut = RenderTexture::Create(_sky_lut_size.x, _sky_lut_size.y, "_EnvironmentSkyViewLUT",
                                              ERenderTargetFormat::kRGBAHalf, false, false, true);
        auto cmd = CommandBufferPool::Get("EnvironmentLutGen");
        // Fallback is real black radiance, not unspecified new texture contents; CPU snapshots consume these same faces.
        for (u16 face = 0u; face < 6u; ++face)
        {
            const auto view = _fallback_cubemap->CalculateViewIndex(Texture::ETextureViewType::kRTV, static_cast<ECubemapFace>(face + 1u), 0u, 0u);
            cmd->SetRenderTarget(_fallback_cubemap.get(), view);
            cmd->ClearRenderTarget(Colors::kBlack);
        }
        cmd->RequireState(_fallback_cubemap.get(), EResourceState::kCommon);
        const auto initial_medium=ResolveAtmosphereMedium(ECS::EnvironmentCloudSettings{},true);
        lut_generator_snapshot->SetVector("_AtmosphereMie",initial_medium._mie);
        lut_generator_snapshot->SetVector("_AtmosphereDensity",initial_medium._density);
        lut_generator_snapshot->SetVector("_AtmosphereOzone",initial_medium._ozone);
        lut_generator_snapshot->SetVector("_AtmosphereLutPlanet",initial_medium._planet);
        lut_generator_snapshot->SetVector("_AtmosphereLutPlanetExtra",initial_medium._planet_extra);
        lut_generator_snapshot->SetTexture(_transmittance_lut_kernel, "_TransmittanceLUT", _transmittance_lut.get());
        cmd->Dispatch(lut_generator_snapshot.get(), _transmittance_lut_kernel, _transmittance_lut_size.x / 16u,
                      _transmittance_lut_size.y / 16u, 1u);
        lut_generator_snapshot->SetTexture(_mult_scatter_lut_kernel, "_TexTransmittanceLUT", _transmittance_lut.get());
        lut_generator_snapshot->SetTexture(_mult_scatter_lut_kernel, "_MultScatterLUT", _mult_scatter_lut.get());
        cmd->Dispatch(lut_generator_snapshot.get(), _mult_scatter_lut_kernel, _mult_scatter_lut_size.x / 16u,
                      _mult_scatter_lut_size.y / 16u, 1u);
        cmd->RequireState(_transmittance_lut.get(), EResourceState::kCommon);
        cmd->RequireState(_mult_scatter_lut.get(), EResourceState::kCommon);
        g_pGfxContext->ExecuteCommandBufferSync(cmd);
        CommandBufferPool::Release(cmd);
        _atmosphere_luts=MakeScope<AtmosphereLutState>();
        auto initial=MakeRef<AtmosphereLutState::Entry>();
        initial->_author=ECS::EnvironmentCloudSettings{};
        initial->_key=AtmosphereLutState::MakeKey(initial->_author,AtmosphereLutState::Quality::kLegacy,
            _lut_generator.Handle().GetRevision());
        initial->_trans=_transmittance_lut;
        initial->_ms=_mult_scatter_lut;
        _atmosphere_luts->_fallback=initial;
        _atmosphere_luts->Remember(initial);
        _procedural_sky = ECS::ProceduralSkySettings{};
        SetFallbackRuntime();
    }

    Ref<Texture> EnvironmentSystem::ResolveTexture(const Guid &guid, u64 &revision)
    {
        revision = 0u;
        if (guid.IsEmpty())
            return nullptr;

        AssetSystem::Get().LoadSnapshot<Texture2D>(guid);
        if (Ref<Texture2D> texture = AssetSystem::Get().GetHandle<Texture2D>(guid).ResolveMutableSnapshot())
        {
            revision = AssetSystem::Get().GetHandle<Texture2D>(guid).GetRevision();
            return texture;
        }

        AssetSystem::Get().LoadSnapshot<CubeMap>(guid);
        if (Ref<CubeMap> texture = AssetSystem::Get().GetHandle<CubeMap>(guid).ResolveMutableSnapshot())
        {
            revision = AssetSystem::Get().GetHandle<CubeMap>(guid).GetRevision();
            return texture;
        }
        return nullptr;
    }

    void EnvironmentSystem::SetFallbackRuntime()
    {
        _runtime._source = nullptr;
        _runtime._sky_cubemap = _fallback_cubemap;
        _runtime._diffuse_irradiance = _fallback_cubemap;
        _runtime._specular_prefilter = _fallback_cubemap;
        _runtime._diffuse_sh = _diffuse_projector.Output();
        _runtime._transmittance_lut = _transmittance_lut;
        _runtime._mult_scatter_lut = _mult_scatter_lut;
        _runtime._sky_view_lut = _sky_view_lut;
        _runtime._source_revision = 0u;
    }

    void EnvironmentSystem::BindDiffuseSH()
    {
        Shader::SetGlobalBuffer("g_environment_sh", _diffuse_projector.Output().get());
        ComputeShader::SetGlobalBuffer("g_environment_sh", _diffuse_projector.Output().get());
    }

    bool EnvironmentSystem::HasProceduralSettingsChanged(const ECS::ProceduralSkySettings &settings) const
    {
        return !SameColor(settings._sky_color, _procedural_sky._sky_color) ||
               !SameColor(settings._ground_color, _procedural_sky._ground_color);
    }

    static bool SameVector(const Vector3f &lhs, const Vector3f &rhs)
    {
        return lhs.x == rhs.x && lhs.y == rhs.y && lhs.z == rhs.z;
    }

    bool CanUseCloudCoverageBase(const Texture2D *base)
    {
        return base != nullptr && base->PixelFormat() == EALGFormat::kALGFormatR8G8B8A8_UNORM &&
               !base->TryGetCpuMipData(0).empty();
    }

    static Ref<Texture2D> BakeCloudCoverageImpl(const Texture2D *base, const String &paint, ECS::CloudCoveragePaint::SourceRemap remap, bool include_type, bool apply_paint = true)
    {
        constexpr u16 size = 128;
        const auto document = ECS::CloudCoveragePaint::RasterizeDocument(ECS::CloudCoveragePaint::DecodeDocument(paint));
        const auto &grid = document._coverage;
        const bool has_base = CanUseCloudCoverageBase(base);
        const auto bytes = has_base ? base->TryGetCpuMipData(0) : std::span<const u8>{};
        Vector<u8> rgba(static_cast<size_t>(size) * size * 4);
        for (u16 y = 0; y < size; ++y)
        {
            for (u16 x = 0; x < size; ++x)
            {
                const f32 u = (x + .5f) / size, v = (y + .5f) / size;
                f32 source = 0.0f;
                if (has_base)
                {
                    // The asset content is an area field. Average each output cell, not a single categorical pixel.
                    const u32 width = base->Width(), height = base->Height();
                    if (width >= size && height >= size)
                    {
                        const u32 x0 = x * width / size, x1 = (x + 1) * width / size;
                        const u32 y0 = y * height / size, y1 = (y + 1) * height / size;
                        u32 sum = 0;
                        for (u32 sy = y0; sy < y1; ++sy)
                            for (u32 sx = x0; sx < x1; ++sx)
                                sum += bytes[(static_cast<size_t>(sy) * width + sx) * 4];
                        source = static_cast<f32>(sum) / (255.0f * (x1 - x0) * (y1 - y0));
                    }
                    else
                    {
                        Color color;
                        if (base->TryGetPixelBilinear(u, v, color))
                            source = color.r;
                    }
                    source = remap.Apply(source);
                }
                const u8 value = ECS::CloudCoveragePaint::Quantize(apply_paint ? ECS::CloudCoveragePaint::Resolve(grid, source, u, v) : source);
                const size_t index = (static_cast<size_t>(y) * size + x) * 4;
                rgba[index] = value;
                rgba[index + 1] = include_type ? document._erosion_code : value;
                const auto profile = apply_paint ? ECS::CloudCoveragePaint::ResolveAffine(document._types, u, v) : std::array<float,2>{0.f,1.f};
                rgba[index + 2] = include_type ? ECS::CloudCoveragePaint::Quantize(profile[0]) : value;
                rgba[index + 3] = include_type ? ECS::CloudCoveragePaint::Quantize(profile[1]) : 255u;
            }
        }
        auto texture = Texture2D::Create(size, size, ETextureFormat::kRGBA8UNorm);
        texture->Name("Environment Cloud Coverage");
        texture->SetPixelData(rgba.data(), 0u);
        texture->Apply();
        return texture;
    }

    // Keep the editor's grayscale coverage image independent of runtime BA type fields.
    Ref<Texture2D> BakeCloudCoverage(const Texture2D *base, const String &paint, ECS::CloudCoveragePaint::SourceRemap remap)
    {
        return BakeCloudCoverageImpl(base,paint,remap,false);
    }

    Ref<Texture2D> BakeCloudCoveragePaint(const String &paint)
    {
        constexpr u16 size = static_cast<u16>(ECS::CloudCoveragePaint::kSize);
        const auto document = ECS::CloudCoveragePaint::RasterizeDocument(ECS::CloudCoveragePaint::DecodeDocument(paint));
        const auto &grid = document._coverage;
        Vector<u8> rgba(static_cast<size_t>(size) * size * 4);
        for (u16 y = 0; y < size; ++y)
        {
            for (u16 x = 0; x < size; ++x)
            {
                const auto &pixel = grid[static_cast<size_t>(y) * size + x];
                const f32 weight = pixel._weight / 255.0f;
                const f32 target = pixel._target / 255.0f;
                const size_t index = (static_cast<size_t>(y) * size + x) * 4;
                // RG affine pair (retain, add) sampled bilinearly at fixed world XZ.
                rgba[index] = ECS::CloudCoveragePaint::Quantize(1.0f - weight);
                rgba[index + 1] = ECS::CloudCoveragePaint::Quantize(weight * target);
                const auto &profile = document._types[static_cast<size_t>(y) * size + x];
                const f32 profile_weight = profile._weight / 255.0f;
                rgba[index + 2] = ECS::CloudCoveragePaint::Quantize(profile_weight * (profile._target / 255.0f));
                rgba[index + 3] = ECS::CloudCoveragePaint::Quantize(1.0f - profile_weight);
            }
        }
        auto texture = Texture2D::Create(size, size, ETextureFormat::kRGBA8UNorm);
        texture->Name("Environment Cloud Coverage Paint");
        texture->SetPixelData(rgba.data(), 0u);
        texture->Apply();
        return texture;
    }

    void EnvironmentSystem::UpdateCloudStructure(const ECS::EnvironmentComponent &component)
    {
        using namespace ECS::CloudStructureAtlas;
        namespace Curves = ECS::CloudStructureCurves;
        constexpr u32 kMaxRegions = ECS::EnvironmentCloudSettings::kMaxRegions;
        static_assert(kMaxRegions == Curves::kRegionSlots && kSide == 64);
        const u32 count = std::min(component._clouds._region_count, kMaxRegions);
        const auto &payload = component._cloud_structure_curve_preview.empty()
            ? component._cloud_structure_curves : component._cloud_structure_curve_preview;
        const auto curves = Curves::RegionCurves(payload);
        bool changed = false;
        for (u32 i = 0; i < kMaxRegions; ++i)
        {
            const auto encoded = i < count ? curves[i] : std::string_view{};
            if (_structure_curve_keys[i] == encoded)
                continue;
            changed = true;
            _structure_curve_keys[i] = encoded;
            auto &bytes = _structure_curve_bytes[i];
            bytes.clear();
            Curves::Grid grid;
            if (Curves::Decode(encoded, grid))
            {
                bytes.resize(kVoxelBytes);
                Curves::Bake(grid, std::span<u8, kVoxelBytes>(bytes.data(), bytes.size()));
            }
        }

        // The existing imported 512x512 atlas remains a Region 1 fallback, not a global override.
        const auto guid = count > 0u && _structure_curve_bytes[0].empty() ? component._cloud_structure_atlas : Guid::EmptyGuid();
        if (guid != _structure_guid)
        {
            changed = true;
            _structure_guid = guid;
            _structure_revision = 0u;
            _structure_source.reset();
            _structure_atlas_bytes.clear();
            if (!guid.IsEmpty())
                AssetSystem::Get().LoadSnapshot<Texture2D>(guid);
        }
        if (!guid.IsEmpty())
        {
            const auto handle = AssetSystem::Get().GetHandle<Texture2D>(guid);
            const auto source = handle.ResolveMutableSnapshot();
            const auto revision = handle.GetRevision();
            if (source != _structure_source || revision != _structure_revision)
            {
                changed = true;
                _structure_source = source;
                _structure_revision = revision;
                _structure_atlas_bytes.clear();
                if (CanUseCloudCoverageBase(source.get()) && source->Width() == kAtlasSide && source->Height() == kAtlasSide)
                {
                    _structure_atlas_bytes.resize(kVoxelBytes);
                    if (!Decode(source->TryGetCpuMipData(0), _structure_atlas_bytes))
                        _structure_atlas_bytes.clear();
                }
                if (source && _structure_atlas_bytes.empty())
                    LOG_WARNING("Cloud Structure Atlas must be a readable linear 512x512 RGBA8 texture with finite R16F densities in [0,1].");
            }
        }

        if (changed)
        {
            const auto &first = _structure_curve_bytes[0].empty() ? _structure_atlas_bytes : _structure_curve_bytes[0];
            const auto region_bytes = [&](u32 i) -> const Vector<u8> & { return i == 0 ? first : _structure_curve_bytes[i]; };
            u32 mask = 0u, slabs = 1u;
            for (u32 i = 0; i < count; ++i)
                if (!region_bytes(i).empty())
                {
                    mask |= 1u << i;
                    slabs = i + 1u;
                }
            _structure_pending.reset();
            _structure_pending_mask = mask;
            _structure_pending_slices = slabs;
            if (mask != 0)
            {
                // Z-major slabs retain each original 64^3 grid without changing its sample count.
                Vector<u8> packed(kVoxelBytes * slabs, 0u);
                for (u32 i = 0; i < slabs; ++i)
                {
                    const auto &bytes = region_bytes(i);
                    std::copy(bytes.begin(), bytes.end(), packed.begin() + i * kVoxelBytes);
                }
                TextureDesc desc;
                desc._width = desc._height = static_cast<u16>(kSide);
                desc._depth = static_cast<u16>(kSide * slabs);
                desc._dimension = ETextureDimension::kTex3D;
                desc._mip_num = 1u;
                desc._format = EALGFormat::kALGFormatR16_FLOAT;
                desc._is_readable = false;
                auto volume = Texture3D::Create(desc);
                if (volume)
                {
                    volume->Name("Environment Cloud Structure");
                    volume->SetPixelData(packed.data(), 0u);
                    volume->Apply();
                    _structure_pending = std::move(volume);
                }
            }
            if (!_structure_pending)
            {
                _runtime._cloud_structure.reset();
                _runtime._cloud_structure_mask = 0u;
                _runtime._cloud_structure_slices = 1u;
            }
        }
        // Publish the texture and its addressing metadata together.
        if (_structure_pending && _structure_pending->IsReady())
        {
            _runtime._cloud_structure = std::exchange(_structure_pending, {});
            _runtime._cloud_structure_mask = _structure_pending_mask;
            _runtime._cloud_structure_slices = _structure_pending_slices;
        }
    }

    void EnvironmentSystem::UpdateAerosolWeather(const ECS::EnvironmentComponent &component)
    {
        _runtime._aerosol_weather_map.reset();
        _runtime._aerosol_weather_world = Vector4f::kZero;
        _runtime._aerosol_weather_revision = 0u;
        const auto &settings = component._clouds;
        const Guid guid = settings._aerosol_weather_enabled && settings._m4_airlight &&
            !_runtime._is_texture_source ? component._aerosol_weather_texture : Guid::EmptyGuid();
        if (guid != _aerosol_weather_guid)
        {
            _aerosol_weather_guid = guid;
            _aerosol_weather_source.reset();
            _aerosol_weather_revision = 0u;
            _aerosol_weather_nonzero = false;
            if (!guid.IsEmpty())
                AssetSystem::Get().LoadSnapshot<Texture2D>(guid);
        }
        if (guid.IsEmpty())
            return;
        const auto handle = AssetSystem::Get().GetHandle<Texture2D>(guid);
        const auto source = handle.ResolveMutableSnapshot();
        const auto revision = handle.GetRevision();
        if (!source || !source->IsReady())
            return;
        if (source != _aerosol_weather_source || revision != _aerosol_weather_revision)
        {
            _aerosol_weather_source = source;
            _aerosol_weather_revision = revision;
            _aerosol_weather_nonzero = false;
            const auto *import = dynamic_cast<const TextureImportSetting *>(AssetSystem::Get().Authoring().GetImportSetting(guid));
            const auto bytes = source->TryGetCpuMipData(0);
            constexpr u32 kSide = 256u;
            const bool valid = import && import->_content == ETextureContent::kData &&
                source->PixelFormat() == EALGFormat::kALGFormatR8G8B8A8_UNORM &&
                !source->sRGB() && source->Width() == kSide && source->Height() == kSide &&
                bytes.size() == kSide * kSide * 4u;
            if (!valid)
            {
                LOG_WARNING("Aerosol weather map requires readable 256x256 linear RGBA8 kData; ignoring invalid map.");
            }
            else
                for (size_t i = 0; i < bytes.size(); i += 4u)
                    if (bytes[i] != 0u) { _aerosol_weather_nonzero = true; break; }
        }
        if (!_aerosol_weather_nonzero || !std::isfinite(settings._aerosol_extinction_max) ||
            settings._aerosol_extinction_max <= 0.f ||
            !std::isfinite(settings._aerosol_world_min_x) || !std::isfinite(settings._aerosol_world_min_z) ||
            !std::isfinite(settings._aerosol_world_size_x) || !std::isfinite(settings._aerosol_world_size_z) ||
            settings._aerosol_world_size_x < 1.f || settings._aerosol_world_size_z < 1.f ||
            !std::isfinite(settings._aerosol_center_height_range) || settings._aerosol_center_height_range <= 0.f ||
            !std::isfinite(settings._aerosol_half_width_range) || settings._aerosol_half_width_range <= 0.f ||
            !std::isfinite(settings._aerosol_height_offset) || !std::isfinite(settings._aerosol_scattering_albedo))
            return;
        _runtime._aerosol_weather_map = source;
        _runtime._aerosol_weather_world = Vector4f(settings._aerosol_world_min_x, settings._aerosol_world_min_z,
            1.f / settings._aerosol_world_size_x, 1.f / settings._aerosol_world_size_z);
        _runtime._aerosol_weather_revision = revision;
    }

    void EnvironmentSystem::UpdateCloudCoverage(const ECS::EnvironmentComponent &component, const String &authored_paint)
    {
        const bool uses_texture = component._cloud_coverage_mode == 2u &&
                                  !component._cloud_coverage_texture.IsEmpty();
        if (component._clouds._region_count == 0u || (!uses_texture && authored_paint.empty()))
        {
            // No cloud consumer remains; release private flow snapshots and deformation state.
            _atmosphere_luts->_cloud_flow = CloudShapeFlowRuntime{};
            _runtime._cloud_coverage.reset();
            _runtime._cloud_coverage_paint.reset();
            return;
        }

        const auto guid = component._cloud_coverage_mode == 2u ? component._cloud_coverage_texture : Guid::EmptyGuid();
        if (guid != _coverage_source_guid)
        {
            _coverage_source_guid = guid;
            if (!guid.IsEmpty())
                AssetSystem::Get().LoadSnapshot<Texture2D>(guid);
        }
        Ref<Texture2D> base;
        u64 revision = 0;
        if (!guid.IsEmpty())
        {
            auto handle = AssetSystem::Get().GetHandle<Texture2D>(guid);
            base = handle.ResolveMutableSnapshot();
            revision = handle.GetRevision();
        }
        const f32 extent = std::isfinite(component._cloud_coverage_size)
                               ? std::clamp(component._cloud_coverage_size, 1000.0f, 200000.0f) : 33333.333f;
        const auto &origin = component._cloud_coverage_origin;
        _runtime._cloud_coverage_world = Vector4f(std::isfinite(origin.x) ? origin.x : 0.0f,
                                                 std::isfinite(origin.y) ? origin.y : 0.0f, 1.0f / extent, 1.0f / extent);

        namespace Paint = ECS::CloudCoveragePaint;
        // Bounded CP2/CP3 payload checks; full hex validation only on change.
        static const String empty_paint;
        const auto &paint = Paint::PossiblePaintPayloadSize(authored_paint.size()) ? authored_paint : empty_paint;
        const auto usable_source = CanUseCloudCoverageBase(base.get()) ? base : nullptr;
        const auto &settings = component._clouds;
        const auto remap = usable_source ? ECS::CloudCoveragePaint::NormalizeSourceRemap(
            settings._coverage_remap_mode, settings._coverage_remap_min, settings._coverage_remap_max) : ECS::CloudCoveragePaint::SourceRemap{};
        const bool advected = settings._cloud_coverage_wind_advection;
        const bool source_dirty = !_coverage_baked || usable_source != _coverage_source ||
            revision != _coverage_source_revision || remap != _coverage_remap || advected != _coverage_advected;
        const bool paint_dirty = paint != _coverage_paint;
        // Independent invalidation avoids rereading the NOAA source on each live stroke when advected.
        if (source_dirty || (!advected && paint_dirty) ||
            (advected && paint_dirty && (Paint::IsFlowPayload(paint)||Paint::IsFlowPayload(_coverage_paint))))
        {
            _coverage_baked = BakeCloudCoverageImpl(usable_source.get(), paint, remap, true, !advected);
        }
        if (advected && (!_coverage_paint_baked || paint_dirty || !_coverage_advected))
            _coverage_paint_baked = BakeCloudCoveragePaint(paint);
        if (!advected)
            _coverage_paint_baked.reset();
        _coverage_remap = remap;
        _coverage_source = usable_source;
        _coverage_source_revision = revision;
        _coverage_paint = paint;
        _coverage_advected = advected;
        // Apply() queues a GPU upload. Publishing pending textures drops both the ray march and the solar atlas
        // for one or more frames. Keep the last ready pair until the replacement is complete.
        if (_coverage_baked && _coverage_baked->IsReady() &&
            (!advected || (_coverage_paint_baked && _coverage_paint_baked->IsReady())))
        {
            _runtime._cloud_coverage = _atmosphere_luts->_cloud_flow.Resolve(_coverage_baked,paint,
                _coverage_scene,_coverage_entity,_runtime._cloud_coverage_world);
            _runtime._cloud_coverage_paint = advected ? _coverage_paint_baked : nullptr;
        }
        else if (advected != static_cast<bool>(_runtime._cloud_coverage_paint))
        {
            // The old pair is not compatible with the new sampling mode.
            _runtime._cloud_coverage.reset();
            _runtime._cloud_coverage_paint.reset();
        }
    }

    void EnvironmentSystem::UpdateLocalVolumetricCloud(const SceneManagement::Scene &scene)
    {
        _runtime._hero_cloud_density.reset();
        _runtime._hero_cloud_world_to_uvw = {};
        _runtime._hero_cloud_strength = 0.0f;

        const auto &registry = scene.GetRegister();
        const ECS::LocalVolumetricCloudComponent *active = nullptr;
        const ECS::TransformComponent *transform = nullptr;
        ECS::Entity selected = ECS::kInvalidEntity;
        // First version supports one instance: ascending entity id gives a stable winner.
        for (const auto entity : registry.EntityView<ECS::LocalVolumetricCloudComponent>())
        {
            if ((active && entity >= selected) || scene.IsEntityPendingDelete(entity) || !registry.IsEntityEnabled(entity) ||
                !registry.IsComponentEnabled<ECS::LocalVolumetricCloudComponent>(entity))
                continue;
            const auto *candidate = registry.GetComponent<ECS::LocalVolumetricCloudComponent>(entity);
            const auto *candidate_transform = registry.GetComponent<ECS::TransformComponent>(entity);
            if (!candidate || !candidate_transform || candidate->_density_texture.IsEmpty() ||
                !std::isfinite(candidate->_density_multiplier) || candidate->_density_multiplier <= 0.0f)
                continue;
            selected = entity;
            active = candidate;
            transform = candidate_transform;
        }

        const Guid guid = active ? active->_density_texture : Guid::EmptyGuid();
        auto &assets = AssetSystem::Get();
        // Acquire only when changing selection or when a previously missing dependency appears.
        if (_hero_requested_guid != guid ||
            (!guid.IsEmpty() && !_hero_density_ref.IsAssigned() && assets.GetHandle<Texture3D>(guid).IsValid()))
        {
            _hero_requested_guid = guid;
            _hero_density_ref = guid.IsEmpty() ? AssetRef<Texture3D>{} : assets.Acquire<Texture3D>(guid);
        }
        Vector3f wind_offset = Vector3f::kZero;
        if (active && active->_follow_global_wind)
        {
            const auto scene_id = scene.ID();
            const Guid entity_guid = scene.GetEntityGuid(selected);
            if (!_hero_wind.contains(scene_id))
                std::erase_if(_hero_wind, [](const auto &entry) { return entry.second._scene.expired(); });
            auto &entry = _hero_wind[scene_id];
            if (entry._entity != entity_guid || entry._scene.expired())
                entry = {scene.LifetimeReference(), entity_guid, {}};
            wind_offset = entry._follow.Resolve(scene.GetWindFieldSnapshot(), true);
        }
        else
        {
            _hero_wind.erase(scene.ID());
        }
        if (!active)
            return;
        auto density = _hero_density_ref.ResolveMutableSnapshot();
        const auto *metadata = density ? density->GetVolumeMetadata() : nullptr;
        if (!metadata || !density->IsReady() ||
            !BuildVolumeTexturePlacement(*metadata, transform->GetRenderWorldMatrix(), _runtime._hero_cloud_world_to_uvw))
            return;
        // The same inverse affine controls [0,1] bounds and sampling in every cloud pass.
        // In particular, the solar atlas uses the translated density, not the authored position.
        if (wind_offset != Vector3f::kZero)
        {
            for (auto &row : _runtime._hero_cloud_world_to_uvw)
                row.w -= row.x * wind_offset.x + row.z * wind_offset.z;
        }
        _runtime._hero_cloud_density = std::move(density);
        _runtime._hero_cloud_strength = std::min(active->_density_multiplier, 16.0f);
    }

    void EnvironmentSystem::Update(const SceneManagement::Scene &scene, u64 frame_index)
    {
        const ECS::EnvironmentComponent *active_component = nullptr;
        ECS::Entity active_entity = ECS::kInvalidEntity;
        u32 environment_count = 0u;
        for (ECS::Entity entity : scene.GetRegister().EntityView<ECS::EnvironmentComponent>())
        {
            if (!scene.GetRegister().IsComponentEnabled<ECS::EnvironmentComponent>(entity))
                continue;
            ++environment_count;
            if (active_component == nullptr || entity < active_entity)
            {
                active_component = scene.GetRegister().GetComponent<ECS::EnvironmentComponent>(entity);
                active_entity = entity;
            }
        }
        if (environment_count > 1u)
            LOG_WARNING("EnvironmentSystem: multiple active EnvironmentComponent instances; using entity {}", active_entity);

        ECS::EnvironmentComponent default_component;
        const ECS::EnvironmentComponent &component = active_component != nullptr ? *active_component : default_component;
        bool has_mainlight = false;
        Vector3f mainlight_direction = Vector3f::kZero;
        Vector3f mainlight_color = Vector3f::kZero;
        u32 directional_count = 0;
        for (const auto &light_component : scene.GetRegister().View<ECS::LightComponent>())
        {
            if (light_component._type != ECS::ELightType::kDirectional)
                continue;
            has_mainlight = true;
            mainlight_direction = light_component._light._light_dir.xyz;
            mainlight_color = ECS::GetLightColor(light_component) * ECS::GetLightRadiometricScale(light_component);
            if (++directional_count >= kMaxDirectionalLight) break;
        }
        u64 source_revision = 0u;
        Ref<Texture> source_ref = component._source == ECS::EEnvironmentSource::kTexture
                                      ? ResolveTexture(component._texture, source_revision)
                                      : nullptr;
        const bool source_changed = !_initialized || component._source != _source || component._texture != _texture_guid ||
                                    HasProceduralSettingsChanged(component._procedural_sky) || source_revision != _source_revision;
        const bool mainlight_changed = !_initialized || has_mainlight != _has_mainlight ||
                                       !SameVector(mainlight_direction, _mainlight_direction);
        if (source_changed)
            _resources_dirty = true;
        // cubemap 里烘了太阳，主光大幅转向后必须重建；但每帧重建代价过高，
        // 这里用角度阈值做迟滞，避免旋转主光时逐帧重烘整个环境。
        // 没有主光的场景（纯 GI / 纯自发光测试场景）cubemap 里不含太阳，
        // 不能走 IsMainlightRebakeRequired 的退化分支，否则会逐帧重建 512 cubemap
        // + radiance + prefilter + SH 投影；只有"原本有主光、现在没了"时才需要重烘一次
        // 把烘进去的太阳去掉。
        const bool mainlight_rebake_required = has_mainlight
            ? IsMainlightRebakeRequired(mainlight_direction, _baked_mainlight_direction)
            : _has_mainlight;
        const bool radiometry_changed = !SameVector(mainlight_color, _baked_mainlight_radiometric_color);
        const bool rebake_env = _source == ECS::EEnvironmentSource::kProceduralSky &&
                                (source_changed || (!_resources_dirty && (mainlight_rebake_required || radiometry_changed)));
        if (rebake_env)
        {
            _resources_dirty = true;
            _baked_mainlight_direction = mainlight_direction;
            _baked_mainlight_radiometric_color = mainlight_color;
        }
        if (source_changed || mainlight_changed)
            _sky_lut_dirty = true;
        if (source_changed)
        {
            _cube_map_pass.reset();
            _source_ref = std::move(source_ref);
            _source = component._source;
            _texture_guid = component._texture;
            _procedural_sky = component._procedural_sky;
            _source_revision = source_revision;
            if (_source == ECS::EEnvironmentSource::kTexture && _source_ref != nullptr)
                _cube_map_pass = MakeRef<CubeMapGenPass>(_source_ref.get());
            else if (_source == ECS::EEnvironmentSource::kProceduralSky && _procedural_material != nullptr)
                _cube_map_pass = MakeRef<CubeMapGenPass>(_procedural_material.get());
            else
                SetFallbackRuntime();
        }
        _mainlight_direction = mainlight_direction;
        _has_mainlight = has_mainlight;

        _has_environment = active_component != nullptr;
        _runtime._intensity = component._intensity;
        _runtime._rotation = _source == ECS::EEnvironmentSource::kTexture && _source_ref ? component._rotation : 0.0f;
        _runtime._render_sky = component._render_sky;
        _runtime._enable_ibl = component._enable_ibl;
        _runtime._is_texture_source = _source == ECS::EEnvironmentSource::kTexture && _source_ref != nullptr;
        _initialized = true;
        _runtime._source_revision = _source_revision;
        u64 background_revision = 0u;
        _runtime._background_latlong = ResolveTexture(component._background_texture, background_revision);
        _runtime._sky_color = component._procedural_sky._sky_color;
        _runtime._ground_color = component._procedural_sky._ground_color;
        const auto previous_medium = ResolveAtmosphereMedium(_runtime._clouds, !_runtime._is_texture_source);
        _runtime._clouds = component._clouds;
        const auto &weather = scene.GetWeatherSnapshot();
        // Texture/paint coverage fields retain their authored meaning; scalar region mode only.
        if (weather._cloud_weight > 0 && component._cloud_coverage_mode != 2u)
        {
            const auto count = std::min(_runtime._clouds._region_count, 4u);
            for (u32 index = 0; index < count; ++index)
            {
                auto &region = _runtime._clouds.Region(index);
                region._coverage = std::lerp(region._coverage, weather._cloud_coverage, weather._cloud_weight);
            }
        }
        if (!_runtime._is_texture_source)
        {
            auto active=_atmosphere_luts->Resolve(component._clouds,scene.ID(),frame_index,
                _lut_generator.Get(),_lut_generator.Handle().GetRevision());
            const auto requested=AtmosphereLutState::MakeKey(component._clouds,
                AtmosphereLutState::RequestedQuality(component._clouds),_lut_generator.Handle().GetRevision());
            if (!(active->_key==requested))
            {
                // The old published medium and its LUT pair stay coherent during all
                // staged builds. Anchor and display-only ground do not affect the LUT.
                CopyAtmosphereMediumFields(_runtime._clouds,active->_author);
                _runtime._clouds._planet_anchor_x_m=component._clouds._planet_anchor_x_m;
                _runtime._clouds._planet_anchor_y_m=component._clouds._planet_anchor_y_m;
                _runtime._clouds._planet_anchor_z_m=component._clouds._planet_anchor_z_m;
                _runtime._clouds._planet_ground_boundary=component._clouds._planet_ground_boundary;
            }
            const bool pair_changed=_transmittance_lut!=active->_trans || _mult_scatter_lut!=active->_ms;
            _transmittance_lut=active->_trans;
            _mult_scatter_lut=active->_ms;
            _runtime._transmittance_lut=_transmittance_lut;
            _runtime._mult_scatter_lut=_mult_scatter_lut;
            if (pair_changed || !(previous_medium==ResolveAtmosphereMedium(_runtime._clouds,true)))
                _sky_lut_dirty=_resources_dirty=true;
        }
        UpdateLocalVolumetricCloud(scene);
        const auto *coverage_id = active_component ? scene.FindEntityGuid(active_entity) : nullptr;
        const Guid coverage_entity = coverage_id ? *coverage_id : Guid::EmptyGuid();
        const auto coverage_scene = scene.ID();
        if (_coverage_entity != coverage_entity || _coverage_scene != coverage_scene)
        {
            _coverage_scene = coverage_scene;
            _coverage_entity = coverage_entity;
            _runtime._cloud_coverage.reset();
            _runtime._cloud_coverage_paint.reset();
        }
        const auto preview = coverage_id ? ReadCloudCoveragePreview(scene, coverage_entity) : nullptr;
        _atmosphere_luts->_cloud_flow.frame=frame_index;
        UpdateCloudCoverage(component, preview ? *preview : component._cloud_coverage_paint);
        UpdateCloudStructure(component);
        UpdateAerosolWeather(component);
        if (_runtime._is_texture_source)
        {
            _runtime._source = _source_ref.get();
            if (_cube_map_pass != nullptr)
            {
                _runtime._sky_cubemap = _cube_map_pass->IsSourceCubemap() ? _source_ref : _cube_map_pass->_src_cubemap;
                _runtime._diffuse_irradiance = _cube_map_pass->_radiance_map;
                _runtime._specular_prefilter = _cube_map_pass->_prefilter_cubemap;
            }
        }
        else if (_source == ECS::EEnvironmentSource::kProceduralSky && _cube_map_pass != nullptr)
        {
            _runtime._source = nullptr;
            _runtime._sky_cubemap = _cube_map_pass->_src_cubemap;
            _runtime._diffuse_irradiance = _cube_map_pass->_radiance_map;
            _runtime._specular_prefilter = _cube_map_pass->_prefilter_cubemap;
            _runtime._transmittance_lut = _transmittance_lut;
            _runtime._mult_scatter_lut = _mult_scatter_lut;
            _runtime._sky_view_lut = _sky_view_lut;
        }
        else
            SetFallbackRuntime();
    }

    void EnvironmentSystem::RecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        _atmosphere_luts->RecordStep(graph,rendering_data);
        // The immutable scene preparation owns the matching fields and LUTs. A
        // different scene or viewport cannot accidentally import another pair.
        const auto &environment=rendering_data._scene_data._environment ?
            *rendering_data._scene_data._environment : _runtime;
        const auto trans=environment._transmittance_lut ? environment._transmittance_lut : _transmittance_lut;
        const auto ms=environment._mult_scatter_lut ? environment._mult_scatter_lut : _mult_scatter_lut;
        if (auto *frame=rendering_data._frame._frame_resource)
        {
            frame->RetainAssetSnapshot(trans);
            frame->RetainAssetSnapshot(ms);
        }
        rendering_data._rg_handles._environment_sky = graph.Import(_runtime._sky_cubemap.get());
        rendering_data._rg_handles._environment_background = graph.Import(_runtime._background_latlong != nullptr
            ? _runtime._background_latlong.get() : Texture::s_p_default_black);
        rendering_data._rg_handles._environment_sh = graph.Import(_diffuse_projector.Output().get());
        rendering_data._rg_handles._environment_diffuse = graph.Import(_runtime._diffuse_irradiance.get());
        rendering_data._rg_handles._environment_specular = graph.Import(_runtime._specular_prefilter.get());
        rendering_data._rg_handles._environment_transmittance_lut = graph.Import(trans.get());
        rendering_data._rg_handles._environment_mult_scatter_lut = graph.Import(ms.get());
        rendering_data._rg_handles._sky_view_lut = graph.Import(_sky_view_lut.get());
        const auto medium = ResolveAtmosphereMedium(environment._clouds,!environment._is_texture_source);
        if (!environment._is_texture_source && _sky_lut_dirty && _lut_generator != nullptr)
        {
            graph.AddPass("EnvironmentSkyLUT", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(rendering_data._rg_handles._environment_transmittance_lut);
                builder.Read(rendering_data._rg_handles._environment_mult_scatter_lut);
                rendering_data._rg_handles._sky_view_lut = builder.Write(rendering_data._rg_handles._sky_view_lut,
                                                                          EResourceUsage::kWriteUAV);
            }, [this, medium](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                const auto lut_generator_snapshot = _lut_generator.Get();
                lut_generator_snapshot->SetVector("_AtmosphereMie", medium._mie);
                lut_generator_snapshot->SetVector("_AtmosphereDensity", medium._density);
                lut_generator_snapshot->SetVector("_AtmosphereOzone", medium._ozone);
                lut_generator_snapshot->SetVector("_AtmosphereLutPlanet", medium._planet);
                lut_generator_snapshot->SetVector("_AtmosphereLutPlanetExtra", medium._planet_extra);
                lut_generator_snapshot->SetVector("_AtmosphereSkyObserver", Vector4f(medium._planet.x,medium._planet.y+200.0f,medium._planet.z,0));
                auto *sky_lut = graph.Resolve<RenderTexture>(data._rg_handles._sky_view_lut);
                lut_generator_snapshot->SetTexture(_sky_lut_kernel, "_TexTransmittanceLUT",
                                           graph.Resolve<Texture>(data._rg_handles._environment_transmittance_lut));
                lut_generator_snapshot->SetTexture(_sky_lut_kernel, "_TexMultScatterLUT",
                                           graph.Resolve<Texture>(data._rg_handles._environment_mult_scatter_lut));
                lut_generator_snapshot->SetTexture(_sky_lut_kernel, "_SkyLightLUT", sky_lut);
                lut_generator_snapshot->SetVector("_MainLightPosition", data._scene_data._mainlight_world_position);
                cmd->Dispatch(lut_generator_snapshot.get(), _sky_lut_kernel, _sky_lut_size.x / 16u, _sky_lut_size.y / 16u, 1u);
            });
            _sky_lut_dirty = false;
        }
        // Generate the actual observer sky in a per-graph resource. The fixed reference above
        // remains independent of cameras and continues to drive cubemap/SH and cloud ambient.
        rendering_data._rg_handles._camera_sky_view_lut = rendering_data._rg_handles._sky_view_lut;
        if (!environment._is_texture_source && environment._render_sky && _lut_generator != nullptr &&
            rendering_data._view._camera != nullptr && !rendering_data._view._is_cubemap)
        {
            const auto camera_pos = rendering_data._view._camera->Position();
            TextureDesc desc(_sky_lut_size.x,_sky_lut_size.y,ERenderTargetFormat::kRGBAHalf);
            desc._is_random_access=true;
            desc._mip_num=1u;
            desc._load=ELoadStoreAction::kNotCare;
            rendering_data._rg_handles._camera_sky_view_lut = graph.CreateResource(desc,"EnvironmentCameraSkyLUT");
            graph.AddPass("EnvironmentCameraSkyLUT", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(rendering_data._rg_handles._environment_transmittance_lut);
                builder.Read(rendering_data._rg_handles._environment_mult_scatter_lut);
                rendering_data._rg_handles._camera_sky_view_lut = builder.Write(rendering_data._rg_handles._camera_sky_view_lut,EResourceUsage::kWriteUAV);
            }, [this,medium,camera_pos](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &data)
            {
                const auto shader=_lut_generator.Get();
                shader->SetVector("_AtmosphereMie",medium._mie);
                shader->SetVector("_AtmosphereDensity",medium._density);
                shader->SetVector("_AtmosphereOzone",medium._ozone);
                shader->SetVector("_AtmosphereLutPlanet",medium._planet);
                shader->SetVector("_AtmosphereLutPlanetExtra",medium._planet_extra);
                shader->SetVector("_AtmosphereSkyObserver",Vector4f(camera_pos.x,camera_pos.y,camera_pos.z,1));
                shader->SetVector("_MainLightPosition",data._scene_data._mainlight_world_position);
                shader->SetTexture(_sky_lut_kernel,"_TexTransmittanceLUT",g.Resolve<Texture>(data._rg_handles._environment_transmittance_lut));
                shader->SetTexture(_sky_lut_kernel,"_TexMultScatterLUT",g.Resolve<Texture>(data._rg_handles._environment_mult_scatter_lut));
                shader->SetTexture(_sky_lut_kernel,"_SkyLightLUT",g.Resolve<Texture>(data._rg_handles._camera_sky_view_lut));
                cmd->Dispatch(shader.get(),_sky_lut_kernel,_sky_lut_size.x/16u,_sky_lut_size.y/16u,1u);
            });
        }
        if (_resources_dirty && _cube_map_pass != nullptr)
        {
            _cube_map_pass->OnRecordRenderGraph(graph, rendering_data);
            _runtime._sky_cubemap = _cube_map_pass->IsSourceCubemap() ? _source_ref : _cube_map_pass->_src_cubemap;
            _runtime._diffuse_irradiance = _cube_map_pass->_radiance_map;
            _runtime._specular_prefilter = _cube_map_pass->_prefilter_cubemap;
            _runtime._diffuse_sh = _diffuse_projector.Output();
            // Lighting must consume the versions produced by the filter passes recorded above.
            rendering_data._rg_handles._environment_diffuse = graph.Import(_runtime._diffuse_irradiance.get());
            rendering_data._rg_handles._environment_specular = graph.Import(_runtime._specular_prefilter.get());
            rendering_data._rg_handles._environment_sh =
                _diffuse_projector.RecordRenderGraph(graph, rendering_data._rg_handles._environment_sky);
        }
        // 环境 SH 每帧重新绑定，不能被其它系统（探针烘焙）长期占用该全局槽位
        BindDiffuseSH();
        _resources_dirty = false;
        if (_runtime._is_texture_source || _lut_generator == nullptr)
            _sky_lut_dirty = false;
    }

}
