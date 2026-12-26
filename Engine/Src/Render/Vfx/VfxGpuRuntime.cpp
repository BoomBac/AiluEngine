#include "Render/Vfx/VfxGpuRuntime.h"
#include "Render/Vfx/VfxGpuAbi.h"
#include "Render/Vfx/VfxGpuRenderData.h"
#include "Render/Vfx/VfxWorldCellProducer.h"
#include "Render/Vfx/SnowPrecipitationExposure.h"
#include "Weather/WeatherRuntimeSnapshot.h"
#include "Weather/SnowfallLattice.h"
#include "Framework/Common/TimeMgr.h"
#include "Vfx/VfxSystem.h"
#include "Scene/Scene.h"
#include "RHI/Device.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderBindingLayout.h"
#include "Render/Texture.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <tuple>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kCounterCount = 16u;
        constexpr u32 kSpawnLimit = 4096u;
        constexpr u32 kKernelWidth = 128u;
        static_assert(sizeof(DispatchArguments)==12u && alignof(DispatchArguments)==4u);
        constexpr u64 kTelemetryInterval = 60u;
        enum EKernel : u32 { kInit, kReset, kUpdate, kReserve, kSpawn, kCompact, kFinalize, kViewPrepare, kViewCull, kViewCullExtended,
                             kSortInit, kSortBitonic, kRendererArgs, kUpdateModules, kSpawnModules, kKernelCount };
        const char *kKernelNames[] = {"GpuInit", "GpuTickReset", "GpuUpdate", "GpuPrepareSpawn", "GpuSpawn", "GpuSpawnCompact",
                                      "GpuFinalize", "GpuViewPrepare", "GpuViewCull", "GpuViewCullExtended",
                                      "GpuSortInit", "GpuSortBitonic", "GpuRendererArgs", "GpuUpdateModules", "GpuSpawnModules"};
        struct BirthRange
        {
            u32 _first, _count;
            f32 _offset, _interval;
        };
        static_assert(sizeof(BirthRange) == 16);
        struct SortRecord { f32 _depth; u32 _serial_hi, _serial_lo, _slot; };
        static_assert(sizeof(SortRecord) == 16);
        using PoolKey = std::tuple<u64, u64, Guid>;
        struct ReadbackGate
        {
            std::atomic<bool> _inflight{false};
            u64 _last_frame = 0u; // frontend only
            bool _requested = false;
        };
        struct SizeCurveKey { f32 _time, _value; };
        struct GradientCurveKey { f32 _time, _padding[3], _color[4]; };
        static_assert(sizeof(SizeCurveKey) == 8u && sizeof(GradientCurveKey) == 32u);
        struct ViewPool
        {
            Ref<GPUBuffer> _visible, _args;
            Ref<GPUBuffer> _sorted;
            Vector<Ref<GPUBuffer>> _renderer_args;
            u64 _last_used_frame = 0u;
            Ref<ReadbackGate> _readback_gate = MakeRef<ReadbackGate>();
        };
        struct Pool
        {
            u32 _capacity = 0u;
            u64 _epoch = 0u;
            Ref<GPUBuffer> _state, _alive[2], _free, _counters, _flags;
            Ref<GPUBuffer> _dispatch_args;
            u32 _front = 0u;
            bool _fast_path = true;
            bool _submitted_valid = false;
            u64 _submitted_tick = 0u;
            bool _allocation_sampled = false;
            u64 _allocation_sample_frame = 0u, _allocation_sample_logical_bytes = 0u;
            u32 _curve_count = 0u, _gradient_count = 0u;
            f32 _constant_size = 1.0f, _max_size_curve = 1.0f;
            Vector4f _constant_color = Vector4f(1.0f);
            Ref<GPUBuffer> _curve, _gradient;
            Ref<ReadbackGate> _counter_gate = MakeRef<ReadbackGate>();
            VfxGpuEmitterPacket _packet;
            std::map<u64, ViewPool> _views;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
        };
        struct DispatchTick
        {
            VfxGpuTickPlan _plan;
            Ref<GPUBuffer> _ranges;
            u32 _kept = 0u;
        };
        struct ReadbackStorage
        {
            std::mutex _mutex;
            VfxGpuRuntime::Readback _value;
        };

        Ref<GPUBuffer> Buffer(u32 stride, u32 count, const String &name, bool storage = true, bool indirect = false)
        {
            BufferCreateDesc desc{};
            desc._resource._size = static_cast<u64>(stride) * count;
            desc._resource._usage = RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination;
            desc._resource._memory = RHI::EMemoryUsage::kGpuOnly;
            if (!indirect)
            {
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kShaderResource;
                auto srv = RHI::DefaultBufferViewDesc(desc._resource, RHI::EBufferViewType::kShaderResource, RHI::EBufferViewMode::kStructured);
                srv._stride = stride;
                desc._default_views._srv = srv;
            }
            if (storage)
            {
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kStorage;
                auto uav = RHI::DefaultBufferViewDesc(desc._resource, RHI::EBufferViewType::kStorage, RHI::EBufferViewMode::kStructured);
                uav._stride = stride;
                desc._default_views._uav = uav;
            }
            if (indirect)
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kIndirect;
            desc._upload_stride = stride;
            return GPUBuffer::CreateSync(desc, name);
        }

        bool ConstantCurve(const VfxCurve &curve)
        {
            return curve._keys.empty() || std::all_of(curve._keys.begin(),curve._keys.end(),[&](const auto &k)
                { return k._value == curve._keys.front()._value; });
        }
        bool ConstantGradient(const VfxGradient &gradient)
        {
            return gradient._keys.empty() || std::all_of(gradient._keys.begin(),gradient._keys.end(),[&](const auto &k)
                { return k._color == gradient._keys.front()._color; });
        }
        bool FastPath(const VfxGpuEmitterPlan &plan)
        {
            const auto &d = plan._description;
            return d._space == EVfxSimulationSpace::kWorld && !plan._has_parameters &&
                   ConstantCurve(d._update._size_over_lifetime) && ConstantGradient(d._update._color_over_lifetime) &&
                   std::all_of(d._renderers.begin(),d._renderers.end(),[](const auto &r)
                   {
                       return r._type == EVfxRendererType::kBillboard && r._sort == EVfxSortMode::kNone && !r._apply_medium_fog;
                   });
        }
        f32 MaxMeshRadius(const VfxGpuEmitterPacket &packet)
        {
            f32 radius=0.0f;
            const auto &renderers=packet._plan._description._renderers;
            for (u32 i=0;i<renderers.size();++i)
            {
                const auto &r=renderers[i];
                if (r._type!=EVfxRendererType::kMesh || i>=packet._mesh_snapshots.size())
                    continue;
                const auto &mesh=packet._mesh_snapshots[i];
                if (!mesh || r._mesh_submesh+1u>=mesh->BoundBox().size())
                    continue;
                const auto &b=mesh->GetBoundBox(static_cast<u16>(r._mesh_submesh+1u));
                const auto x=std::max(std::abs(b._min.x),std::abs(b._max.x))*r._mesh_scale.x;
                const auto y=std::max(std::abs(b._min.y),std::abs(b._max.y))*r._mesh_scale.y;
                const auto z=std::max(std::abs(b._min.z),std::abs(b._max.z))*r._mesh_scale.z;
                const f32 value=std::sqrt(x*x+y*y+z*z);
                if (std::isfinite(value))
                    radius=std::max(radius,value);
            }
            return radius;
        }
        bool MatchesVertexLayout(const VertexBuffer &vertices, const Shader &shader, u16 pass, ShaderVariantHash variant)
        {
            const auto &source=vertices.GetLayout().GetBufferDesc();
            const auto &required=shader.PipelineInputLayout(pass,variant).GetBufferDesc();
            return std::all_of(required.begin(),required.end(),[&](const auto &element)
            {
                return std::any_of(source.begin(),source.end(),[&](const auto &candidate)
                    {return candidate._semantic==element._semantic && candidate.Type==element.Type;});
            });
        }
        u64 PoolLogicalBytes(const Pool &pool)
        {
            u64 bytes=static_cast<u64>(pool._capacity)*(sizeof(GpuParticleState)+3u*sizeof(u32)) +
                kCounterCount*sizeof(u32)+std::min(kSpawnLimit,pool._capacity)*sizeof(u32);
            bytes += pool._views.size()*(pool._capacity*sizeof(u32)+20u);
            for (const auto &[id, view] : pool._views)
            {
                (void)id;
                if (view._sorted)
                    bytes += view._sorted->GetResourceDesc()._size;
                for (const auto &args : view._renderer_args)
                    if (args)
                        bytes += args->GetResourceDesc()._size;
            }
            if (pool._dispatch_args)
                bytes += pool._dispatch_args->GetResourceDesc()._size;
            if (pool._curve)
                bytes += pool._curve->GetResourceDesc()._size;
            if (pool._gradient)
                bytes += pool._gradient->GetResourceDesc()._size;
            return bytes;
        }
        // Opt-in only. Count live persistent allocations owned by this emitter, not shared
        // texture/material/quad resources, heap reservation, transient birth ranges, upload or readback staging.
        // A descriptor-size fallback is not a verified managed allocation and is excluded.
        void SamplePoolAllocations(Pool &pool, u64 frame)
        {
            if (!pool._packet._telemetry)
                return;
            const u64 logical = PoolLogicalBytes(pool);
            if (pool._allocation_sampled && pool._allocation_sample_logical_bytes == logical &&
                frame - pool._allocation_sample_frame < kTelemetryInterval)
                return;
            u32 buffer_count = 0u;
            bool complete = true;
            std::map<u64,std::pair<u64,bool>> allocations;
            std::set<u64> conflicts;
            const auto sample = [&](const Ref<GPUBuffer> &buffer, bool required)
            {
                if (!buffer)
                {
                    if (required)
                    {
                        ++buffer_count;
                        complete = false;
                    }
                    return;
                }
                ++buffer_count;
                const auto metadata = buffer->LockMetadata();
                const auto native = buffer->NativeResource();
                std::optional<u64> bytes;
                u64 backing = 0u;
                bool dedicated = false;
                GpuNativeAllocationInfo info;
                auto &graphics = GraphicsContext::Get();
                if (native)
                    graphics.QueryNativeResourceBackingInfo(native._res, bytes, backing, dedicated, &info);
                if (!bytes || !info._managed || info._allocation_id == 0u || info._allocation_size != *bytes ||
                    info._allocation_size == 0u || info._resource_object_id != buffer->ID())
                {
                    complete = false;
                    return;
                }
                const auto [it,inserted] = allocations.try_emplace(info._allocation_id,*bytes,info._placed);
                if (!inserted && it->second != std::pair<u64,bool>{*bytes,info._placed})
                {
                    conflicts.insert(info._allocation_id);
                    complete = false;
                }
            };
            sample(pool._state,true);
            sample(pool._alive[0],true);
            sample(pool._alive[1],true);
            sample(pool._free,true);
            sample(pool._counters,true);
            sample(pool._flags,true);
            sample(pool._dispatch_args,false);
            sample(pool._curve,false);
            sample(pool._gradient,false);
            for (const auto &[id,view]:pool._views)
            {
                (void)id;
                sample(view._visible,true);
                sample(view._args,true);
                sample(view._sorted,false);
                for (const auto &args : view._renderer_args)
                    sample(args,false);
            }
            for (const u64 id:conflicts)
                allocations.erase(id);
            u64 placed = 0u, committed = 0u;
            for (const auto &[id,allocation]:allocations)
            {
                (void)id;
                (allocation.second ? placed : committed) += allocation.first;
            }
            pool._allocation_sampled = true;
            pool._allocation_sample_frame = frame;
            pool._allocation_sample_logical_bytes = logical;
            pool._packet._telemetry->Update([&](VfxGpuTelemetry &v)
            {
                v._allocation_sampled = true;
                v._allocation_coverage_complete = complete;
                v._allocation_sample_frame = frame;
                v._allocation_sample_logical_bytes = logical;
                v._managed_placed_bytes = placed;
                v._managed_committed_bytes = committed;
                v._managed_allocation_count = static_cast<u32>(allocations.size());
                v._allocation_buffer_count = buffer_count;
            });
        }

        Vector4f DrawScale(const Pool &p)
        {
            const auto &plan = p._packet._plan;
            const bool local=plan._description._space==EVfxSimulationSpace::kLocal;
            const auto &scale=plan._lossy_scale;
            return Vector4f(local ? std::max(std::abs(scale.x),std::abs(scale.z)):1.0f,local?std::abs(scale.y):1.0f,
                plan._parameters._size*(p._curve_count ? 1.0f:p._constant_size),0.0f);
        }
        Vector4f DrawColor(const Pool &p)
        {
            const auto &params=p._packet._plan._parameters;
            Vector4f color=params._color;
            for (u32 i=0u;i<4u;++i)
            {
                if (!p._gradient_count)
                    color[i] *= p._constant_color[i];
                if (i<3u)
                    color[i] *= params._intensity;
            }
            return color;
        }
        bool Valid(const Pool &p)
        {
            return p._state && p._alive[0] && p._alive[1] && p._free && p._counters && p._flags;
        }

        void Bind(ComputeShader &shader, ComputeShaderKernelId kernel, const char *name, GPUBuffer *buffer)
        {
            const auto *layout = shader.GetBindingLayout(kernel, shader.ActiveVariant(kernel));
            if (buffer && layout && layout->Find(Shader::PropertyID(name)))
                shader.SetBuffer(kernel, name, buffer);
        }

        void DeclarePoolWrite(RDG::RenderGraphBuilder &builder, const Pool &pool)
        {
            for (GPUBuffer *buffer : {pool._state.get(), pool._alive[0].get(), pool._alive[1].get(), pool._free.get(), pool._counters.get(), pool._flags.get()})
                (void)builder.Write(builder.Import(buffer), EResourceUsage::kWriteUAV);
            if (pool._dispatch_args)
                (void)builder.Write(builder.Import(pool._dispatch_args.get()),EResourceUsage::kWriteUAV);
        }
    }

    struct VfxGpuRuntime::Impl
    {
        std::map<PoolKey, Ref<Pool>> _pools;
        struct SnowDomain
        {
            VfxWorldCellDrawable _drawable;
            SnowPrecipitationExposure _exposure;
            Vector3f _center{};
            f32 _radius=0.0f;
            bool _active=false;
        };
        struct SnowRuntime
        {
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
            VfxWorldCellClock _clock;
            Vector<Ref<SnowDomain>> _domains;
            f64 _step_remainder = 0.0;
            u64 _generated_frame = 0u;
            bool _active = false;
        };
        std::map<u64,SnowRuntime> _snow;
        VfxWorldCellProducer _snow_producer;
        AssetRef<Texture2D> _snow_texture;
        // Width 64m exposure domain, 12m view radius; stable hash cell grid of 3m.
        static constexpr f32 kSnowViewRadius = Snowfall::kViewRadiusMeters;
        static constexpr f32 kSnowExposureExtent = 64.0f;
        void PrepareSnowfall(const SceneManagement::Scene &scene,std::span<Camera *const> cameras)
        {
            const auto &weather=scene.GetWeatherSnapshot();
            const f32 density_layers=weather._active
                ? Snowfall::DensityLayers(weather._precipitation_rate,weather._snow_fraction,weather._snow_particle_density_multiplier)
                : 0.0f;
            auto found=_snow.find(scene.ID());
            if (density_layers<=1e-4f && found==_snow.end())
                return; // No allocations for old/no-snow scenes.
            auto &[key,snow]=*_snow.try_emplace(scene.ID()).first;
            (void)key;
            snow._scene=scene.LifetimeReference();
            if (snow._generated_frame==_frame)
                return;
            snow._active=false;
            snow._generated_frame=_frame;
            const auto &wind=scene.GetWindFieldSnapshot();
            // Existing scene-owned advection is authoritative; no duplicate horizontal
            // integration or per-camera clock. Fall phase is fixed-step scene-local.
            const f64 dt=std::isfinite(TimeMgr::s_delta_time)?std::clamp(static_cast<f64>(TimeMgr::s_delta_time),0.0,0.25):0.0;
            snow._step_remainder+=dt;
            const u64 ticks=static_cast<u64>(snow._step_remainder/VfxWorldCellClock::kFixedStep);
            snow._step_remainder-=static_cast<f64>(ticks)*VfxWorldCellClock::kFixedStep;
            if (!snow._clock.AdvanceTicks(ticks,{0.0,0.0,0.0}))
            {
                Reject("snow_clock_tick_overflow");
                return;
            }
            if (!snow._clock._integrated_fall_displacement_m)
                snow._clock._integrated_fall_displacement_m=0.0;
            if (!Snowfall::IntegrateFall(*snow._clock._integrated_fall_displacement_m,ticks,VfxWorldCellClock::kFixedStep,
                                        weather._snow_fall_speed_mps))
            {
                Reject("snow_fall_clock_invalid");
                return;
            }
            const auto adv=wind._cur_advection,vel=wind._direction*wind._speed;
            snow._clock._wind_translation={adv.x,adv.y,adv.z};
            snow._clock._wind_velocity={vel.x,vel.y,vel.z};
            const bool snow_tumbling=weather._snow_3d_tumbling;
            // Keep scene-only motion continuity even across preview mode toggles.
            // The old producer/draw uses none of these values when disabled.
            auto &motion=snow._clock._snow_motion;
            motion.Advance(dt,weather._snow_flutter_amplitude_m,wind._has_global_wind,
                wind._gust_strength,wind._turbulence,wind._cur_gust_phase,wind._gust_frequency);
            motion._fractional_tick=std::clamp(snow._step_remainder/VfxWorldCellClock::kFixedStep,0.0,1.0);
            if (density_layers<=1e-4f || cameras.empty())
                return;
            // Nearby cameras share one domain; distant views are partitioned once
            // during scene preparation, not simulated in their own render graphs.
            // Worlds remain the same hash lattice, clock and wind across all domains.
            // Partition by the configured maximum, not the changing precipitation.
            const f32 max_domain_radius=Snowfall::DomainRadiusCap(Snowfall::SlotsForLayers(weather._snow_particle_density_multiplier));
            struct Cluster { Vector3f lo,hi; };
            Vector<Cluster> clusters;
            for (const Camera *camera:cameras)
            {
                if (!camera) continue;
                const auto p=camera->Position();
                if (!std::isfinite(p.x)||!std::isfinite(p.y)||!std::isfinite(p.z)) continue;
                bool merged=false;
                for (auto &cluster:clusters)
                {
                    auto lo=cluster.lo,hi=cluster.hi;
                    for (u32 axis=0;axis<3;++axis) {lo[axis]=std::min(lo[axis],p[axis]);hi[axis]=std::max(hi[axis],p[axis]);}
                    if (kSnowViewRadius+0.5f*std::sqrt(Math::SqrMagnitude(hi-lo))<=max_domain_radius)
                    {
                        cluster={lo,hi};merged=true;break;
                    }
                }
                if (!merged)
                {
                    if (clusters.size()>=Snowfall::kMaxSceneDomains) {Reject("snow_world_cell_domain_budget_exceeded"); continue;}
                    clusters.push_back({p,p});
                }
            }
            for (auto &d:snow._domains) d->_active=false;
            if (clusters.empty()) return;
            while (snow._domains.size()<clusters.size()) snow._domains.push_back(MakeRef<SnowDomain>());
            VfxWorldCellDesc desc;
            desc._seed=0x534e4f57u;
            desc._cell_size_m=Snowfall::kCellSizeMeters;
            desc._slots_per_cell=Snowfall::SlotsForLayers(density_layers);
            desc._fall_speed_mps=weather._snow_fall_speed_mps;
            desc._snow_tumbling=snow_tumbling;
            desc._flutter_amplitude_m=snow_tumbling
                ? static_cast<f32>(std::clamp(snow._clock._snow_motion._flutter_m._value,0.0,0.5))
                : weather._snow_flutter_amplitude_m;
            desc._base_size_m=weather._snow_particle_size_m;
            desc._color=Vector4f(0.65f,0.70f,0.76f,0.64f);
            desc._snow_density_layers=density_layers;
            desc._size_variation=1.0f;
            desc._scene_domain=true;
            RDG::RenderGraph graph;
            u32 generated=0u;
            for (u32 i=0;i<clusters.size();++i)
            {
                auto &domain=*snow._domains[i];
                const auto &cluster=clusters[i];
                const Vector3f center=(cluster.lo+cluster.hi)*0.5f;
                const f32 radius=kSnowViewRadius+0.5f*std::sqrt(Math::SqrMagnitude(cluster.hi-cluster.lo));
                VfxWorldCellView view;
                view._world_position={center.x,center.y,center.z};
                view._outer_radius_m=radius;
                view._inner_radius_m=radius-1.0f;
                SnowExposureMap exposure;
                const bool exposure_ok=domain._exposure.Record(graph,scene,center,kSnowExposureExtent,exposure);
                if (!exposure_ok)
                    Reject("snow_exposure_unavailable");
                String error;
                if (!_snow_producer.Record(graph,desc,snow._clock,view,domain._drawable,error,exposure_ok?&exposure:nullptr))
                {
                    domain._exposure.Reset();
                    Reject(error.c_str());
                    // A failed domain must not disable unrelated cameras.
                    continue;
                }
                domain._center=center;
                domain._radius=radius;
                domain._active=true;
                ++generated;
                if (exposure._rebuilt) ++_diagnostics._snow_exposure_rebuilds;
                _diagnostics._snow_signature_cpu_ms+=exposure._signature_cpu_ms;
                _diagnostics._snow_tested_submeshes+=exposure._tested_submeshes;
                _diagnostics._snow_included_submeshes+=exposure._included_submeshes;
                _diagnostics._snow_particles+=domain._drawable._count;
                _diagnostics._snow_logical_bytes+=static_cast<u64>(domain._drawable._capacity)*(sizeof(GpuParticleState)+sizeof(u32))+static_cast<u64>(domain._drawable._cell_capacity)*sizeof(VfxWorldCellGpuCell)+20u;
                if (exposure._height) _diagnostics._snow_logical_bytes+=256u*256u*(4u+8u);
            }
            if (generated>0)
            {
                RenderPassContext pass{};
                auto &graphics=GraphicsContext::Get();
                if (graphics.HasProducingFrame()) pass._frame=graphics.GetProducingFrameContext();
                else pass._frame._frame_index=graphics.GetFrameCount();
                graph.Execute(graphics,pass);
                graph.EndFrame();
                for (auto &domain:snow._domains)
                {
                    domain->_drawable._state_handle={};domain->_drawable._visible_handle={};domain->_drawable._args_handle={};
                }
                snow._active=true;
                ++_diagnostics._snow_scene_generates;
            }
        }
        AssetRef<ComputeShader> _compute_asset;
        AssetRef<Shader> _graphics_asset;
        AssetRef<Shader> _pixel_candidate_asset;
        Ref<ComputeShader> _compute;
        Ref<Shader> _graphics;
        Ref<Shader> _pixel_candidate_graphics;
        u64 _compute_revision=0u, _graphics_revision=0u;
        u64 _pixel_candidate_revision=0u;
        Ref<IndexBuffer> _quad;
        std::array<ComputeShaderKernelId, kKernelCount> _kernels{};
        Diagnostics _diagnostics;
        u64 _frame = 0u;
        bool _readback_enabled = false;
        u32 _threadgroup_size = kKernelWidth;
        bool _benchmark_sparse_dispatch = false;
        u32 _benchmark_pixel_path = 0u;
        bool _device_invalidated = false;
        Ref<ReadbackStorage> _readback = MakeRef<ReadbackStorage>();

        void Reject(const char *code)
        {
            ++_diagnostics._rejected_emitters;
            if (_logged_errors.insert(code).second)
                LOG_WARNING("GPU VFX rejected: {}",code);
        }
        void Reject(const Ref<Pool> &pool,const char *code)
        {
            Reject(code);
            if (auto mailbox=pool->_packet._telemetry)
                mailbox->Update([&](VfxGpuTelemetry &v){v._fallback_reason=code;});
        }
        std::set<String> _logged_errors;
        bool EnsureCompute()
        {
            if (_device_invalidated)
                return false;
            const auto &caps = GraphicsContext::Get().Device().Capabilities();
            if (caps._shader_model_major < 6u || (caps._shader_model_major == 6u && caps._shader_model_minor < 6u) || caps._resource_binding_tier == 0u)
                return false;
            if (!_compute_asset.IsAssigned())
            {
                const char *asset_path = _benchmark_sparse_dispatch ? "Shaders/hlsl/Compute/vfx_gpu_sim_sparse.alasset" :
                                         _threadgroup_size == 64u ? "Shaders/hlsl/Compute/vfx_gpu_sim_tg64.alasset" :
                                         _threadgroup_size == 256u ? "Shaders/hlsl/Compute/vfx_gpu_sim_tg256.alasset" :
                                                                     "Shaders/hlsl/Compute/vfx_gpu_sim.alasset";
                _compute_asset=AssetSystem::Get().Load<ComputeShader>(asset_path);
            }
            auto shader=_compute_asset.Get();
            const auto revision=_compute_asset.Handle().GetRevision();
            if (shader && shader==_compute && revision==_compute_revision)
                return true;
            if (!shader || !shader->Compile())
                return false;
            for (u32 k = 0; k < kKernelCount; ++k)
            {
                _kernels[k] = shader->FindKernel(kKernelNames[k]);
                if (_kernels[k] == kInvalidComputeShaderKernelId)
                    return false;
            }
            _compute = std::move(shader);
            _compute_revision=revision;
            return true;
        }
        bool EnsureGraphics()
        {
            if (_device_invalidated)
                return false;
            if (!_graphics_asset.IsAssigned())
                _graphics_asset=AssetSystem::Get().Load<Shader>("Shaders/hlsl/vfx_gpu_particle.alasset");
            auto shader=_graphics_asset.Get();
            const auto revision=_graphics_asset.Handle().GetRevision();
            if (!_quad)
            {
                u32 indices[]={0,1,2,0,2,3};
                _quad=IndexBuffer::Create(indices,6u,"VFX/GpuQuad");
            }
            if (shader && shader==_graphics && revision==_graphics_revision)
                return _quad!=nullptr;
            if (!shader || !shader->Compile())
                return false;
            _graphics=std::move(shader);
            _graphics_revision=revision;
            return _quad!=nullptr;
        }

        bool EnsurePixelCandidateGraphics()
        {
            if (_device_invalidated || _benchmark_pixel_path==0u)
                return false;
            if (!_pixel_candidate_asset.IsAssigned())
                _pixel_candidate_asset=AssetSystem::Get().Load<Shader>("Shaders/hlsl/vfx_gpu_particle_benchmark.alasset");
            auto shader=_pixel_candidate_asset.Get();
            const auto revision=_pixel_candidate_asset.Handle().GetRevision();
            if (shader && shader==_pixel_candidate_graphics && revision==_pixel_candidate_revision)
                return true;
            if (!shader || !shader->Compile())
                return false;
            _pixel_candidate_graphics=std::move(shader);
            _pixel_candidate_revision=revision;
            return true;
        }

        bool PrepareCurves(Pool &p,const VfxGpuEmitterPlan &plan)
        {
            const auto &update=plan._description._update;
            p._constant_size=update._size_over_lifetime._keys.empty()?1.0f:update._size_over_lifetime._keys.front()._value;
            p._max_size_curve=p._constant_size;
            for (const auto &k:update._size_over_lifetime._keys)
                p._max_size_curve=std::max(p._max_size_curve,k._value);
            if (!update._color_over_lifetime._keys.empty())
                p._constant_color=update._color_over_lifetime._keys.front()._color;
            if (p._fast_path)
                return true;
            Vector<SizeCurveKey> sizes;
            Vector<GradientCurveKey> colors;
            if (!ConstantCurve(update._size_over_lifetime))
                for (const auto &key:update._size_over_lifetime._keys)
                    sizes.push_back({key._time,key._value});
            if (!ConstantGradient(update._color_over_lifetime))
                for (const auto &key:update._color_over_lifetime._keys)
                    colors.push_back({key._time,{0,0,0},{key._color.x,key._color.y,key._color.z,key._color.w}});
            p._curve_count=static_cast<u32>(sizes.size());
            p._gradient_count=static_cast<u32>(colors.size());
            if (sizes.empty())
                sizes.push_back({0,1});
            if (colors.empty())
                colors.push_back({0,{0,0,0},{1,1,1,1}});
            p._curve=Buffer(sizeof(SizeCurveKey),static_cast<u32>(sizes.size()),"VFX/SizeCurve",false);
            p._gradient=Buffer(sizeof(GradientCurveKey),static_cast<u32>(colors.size()),"VFX/ColorGradient",false);
            if (!p._curve || !p._gradient)
                return false;
            // Persistent upload version; immutable for the entire asset epoch.
            p._curve->SetPersistentData(reinterpret_cast<const u8*>(sizes.data()),static_cast<u32>(sizes.size()*sizeof(SizeCurveKey)));
            p._gradient->SetPersistentData(reinterpret_cast<const u8*>(colors.data()),static_cast<u32>(colors.size()*sizeof(GradientCurveKey)));
            return true;
        }

        void Dispatch(CommandBuffer *cmd, Pool &p, EKernel k, u32 groups, GPUBuffer *birth = nullptr,
                      GPUBuffer *visible = nullptr, GPUBuffer *args = nullptr, GPUBuffer *sort = nullptr,
                      GPUBuffer *renderer_args = nullptr)
        {
            auto &s = *_compute;
            auto kernel = _kernels[k];
            Bind(s, kernel, "_VfxState", p._state.get());
            Bind(s, kernel, "_VfxAliveIn", p._alive[p._front].get());
            Bind(s, kernel, "_VfxAliveOut", p._alive[1u-p._front].get());
            Bind(s, kernel, "_VfxFree", p._free.get());
            Bind(s, kernel, "_VfxCounters", p._counters.get());
            Bind(s, kernel, "_VfxSpawnFlags", p._flags.get());
            Bind(s, kernel, "_VfxBirthRanges", birth);
            Bind(s, kernel, "_VfxStateRead", p._state.get());
            Bind(s, kernel, "_VfxAliveRead", p._alive[p._front].get());
            Bind(s, kernel, "_VfxCountersRead", p._counters.get());
            Bind(s, kernel, "_VfxVisibleIndices", visible);
            Bind(s, kernel, "_VfxArgs", args);
            if (sort)
                Bind(s, kernel, "_VfxSortRecords",sort);
            if (renderer_args)
                Bind(s, kernel, "_VfxRendererArgs",renderer_args);
            // Init/finalize are the only writers; update/cull never bind this resource as UAV.
            // The graph owns external hazards, while the per-dispatch access declarations order
            // repeated UAV-to-indirect-to-UAV transitions within the scene compute pass.
            if (p._dispatch_args && (k==kInit || k==kFinalize))
            {
                RHI::ResourceAccessDesc access{RHI::EAccessType::kStorageWrite,RHI::EPipelineStage::kComputeShader};
                access._buffer_range={0u,sizeof(DispatchArguments)};
                cmd->RequireAccess(p._dispatch_args.get(),access);
                Bind(s,kernel,"_VfxDispatchArgs",p._dispatch_args.get());
            }
            if (p._dispatch_args && (k==kUpdate || k==kUpdateModules || k==kViewCull || k==kViewCullExtended))
            {
                RHI::ResourceAccessDesc access{RHI::EAccessType::kIndirectRead,RHI::EPipelineStage::kDrawIndirect};
                access._buffer_range={0u,sizeof(DispatchArguments)};
                cmd->RequireAccess(p._dispatch_args.get(),access);
                cmd->Dispatch(_compute.get(),kernel,p._dispatch_args.get(),0u);
                ++_diagnostics._submitted_indirect_dispatches;
            }
            else
            {
                cmd->Dispatch(_compute.get(),kernel,static_cast<u16>(groups),1u,1u);
                _diagnostics._submitted_direct_groups += groups;
            }
            ++_diagnostics._submitted_dispatches;
            cmd->UavBarrier();
        }
        void Constants(const Pool &p, const DispatchTick &tick)
        {
            auto &s = *_compute;
            const auto &plan = p._packet._plan;
            const auto &d = plan._description;
            const auto &b = d._initialize;
            const auto &u = d._update;
            const auto seed = plan._seed ^ static_cast<u64>(GuidHasher{}(d._id));
            const auto requested = static_cast<u32>(std::min<u64>(tick._plan._requested, UINT32_MAX));
            s.SetInts("_VfxTickInfo", {static_cast<i32>(p._capacity), static_cast<i32>(requested), static_cast<i32>(tick._kept),
                                      static_cast<i32>(tick._plan._birth_ranges.size())});
            s.SetInts("_VfxSeedShape", {static_cast<i32>(seed), static_cast<i32>(seed >> 32u), static_cast<i32>(b._shape._type),
                                       static_cast<i32>(b._shape._distribution)});
            const bool local=d._space==EVfxSimulationSpace::kLocal;
            s.SetVector("_VfxStep",Vector4f(tick._plan._delta_time,u._drag,u._angular_velocity_degrees*0.0174532925199433f,local?1.0f:0.0f));
            s.SetVector("_VfxShapeParams",Vector4f(b._shape._radius,b._shape._angle_degrees*0.0174532925199433f,0,0));
            s.SetVector("_VfxBirthVelocity",Vector4f(tick._plan._parameters._birth_velocity,0.0f));
            s.SetMatrix("_VfxEmitterToWorld", tick._plan._emitter_to_world);
            s.SetVector("_VfxDirectionSpeed", Vector4f(b._direction, 0.0f));
            s.SetVector("_VfxBoxSize", Vector4f(b._shape._size, 0.0f));
            s.SetVector("_VfxLifetimeSpeed", Vector4f(b._lifetime._min,b._lifetime._max,b._speed._min,b._speed._max));
            const f32 size = p._fast_path ? p._constant_size : 1.0f;
            s.SetVector("_VfxSizeRanges", Vector4f(b._size_x._min*size,b._size_x._max*size,b._size_y._min*size,b._size_y._max*size));
            s.SetVector("_VfxRotation", Vector4f(b._rotation_degrees._min*0.0174532925199433f,b._rotation_degrees._max*0.0174532925199433f,0.0f,0.0f));
            Vector4f color = b._color;
            if (p._fast_path)
                for (u32 i=0;i<4;++i)
                    color[i] *= p._constant_color[i];
            s.SetVector("_VfxColor", color);
            s.SetVector("_VfxAcceleration", Vector4f(u._gravity + u._acceleration + tick._plan._parameters._acceleration,0.0f));
            if (u._wind_strength > 0.0f || u._collision_plane)
            {
                const auto &wind = tick._plan._wind;
                s.SetVector("_VfxWindDirectionSpeed",Vector4f(wind._direction,wind._speed));
                s.SetVector("_VfxWindGust",Vector4f(wind._gust_strength,wind._gust_spatial_frequency,wind._turbulence,wind._cur_gust_phase));
                s.SetVector("_VfxWindAdvection",Vector4f(wind._cur_advection,wind._has_global_wind?u._wind_strength:0.0f));
                const auto plane = u._collision_plane;
                s.SetVector("_VfxPlane",plane?Vector4f(1.0f,plane->_height,plane->_restitution,0.0f):Vector4f(0.0f));
            }
        }

        bool NeedsReadback(const Ref<ReadbackGate> &gate,bool force) const
        {
            return !gate->_inflight.load(std::memory_order_acquire) &&
                   (force || !gate->_requested || _frame-gate->_last_frame>=kTelemetryInterval);
        }

        void RecordCounterTelemetry(CommandBuffer *cmd,const Ref<Pool> &pool)
        {
            const auto gate=pool->_counter_gate;
            if (gate->_inflight.exchange(true,std::memory_order_acq_rel))
                return;
            gate->_requested=true;
            gate->_last_frame=_frame;
            const std::weak_ptr<Pool> weak=pool;
            const std::weak_ptr<VfxGpuTelemetryMailbox> mailbox=pool->_packet._telemetry;
            const auto epoch=pool->_epoch;
            const auto tick=pool->_submitted_tick;
            const auto frame=_frame;
            cmd->ReadbackBuffer(pool->_counters.get(),false,kCounterCount*sizeof(u32),
                [weak,mailbox,gate,epoch,tick,frame](const u8 *bytes,u32 size)
                {
                    gate->_inflight.store(false,std::memory_order_release);
                    if (!bytes || size!=kCounterCount*sizeof(u32) || weak.expired())
                        return;
                    if (auto m=mailbox.lock())
                    {
                        std::array<u32,kCounterCount> c{};
                        std::memcpy(c.data(),bytes,size);
                        m->Update([&](VfxGpuTelemetry &v)
                        {
                            if (v._epoch!=epoch || v._restart_required || (v._completed_valid && tick<v._completed_tick))
                                return;
                            v._completed_valid=true;
                            v._completed_tick=tick;
                            v._actual_counts_available=true;
                            v._sample_frame=frame;
                            v._alive=c[0];v._free_count=c[2];v._spawn_requested=c[3];v._spawn_accepted=c[4];
                            v._invalid=c[7];v._spawned=c[13];v._died=c[14];v._dropped=c[15];
                        });
                    }
                });
        }

        void RecordViewTelemetry(CommandBuffer *cmd,const Ref<Pool> &pool,const ViewPool &view,u64 view_id)
        {
            const auto gate=view._readback_gate;
            if (gate->_inflight.exchange(true,std::memory_order_acq_rel))
                return;
            gate->_requested=true;
            gate->_last_frame=_frame;
            const std::weak_ptr<Pool> weak=pool;
            const std::weak_ptr<ReadbackGate> weak_gate=gate;
            const std::weak_ptr<VfxGpuTelemetryMailbox> mailbox=pool->_packet._telemetry;
            const auto epoch=pool->_epoch;
            const auto tick=pool->_submitted_tick;
            const auto frame=_frame;
            cmd->ReadbackBuffer(view._args.get(),false,5u*sizeof(u32),
                [weak,weak_gate,mailbox,epoch,tick,frame,view_id](const u8 *bytes,u32 size)
                {
                    auto alive_gate=weak_gate.lock();
                    if (!alive_gate)
                        return;
                    alive_gate->_inflight.store(false,std::memory_order_release);
                    if (!bytes || size!=5u*sizeof(u32) || weak.expired())
                        return;
                    if (auto m=mailbox.lock())
                    {
                        std::array<u32,5> args{};
                        std::memcpy(args.data(),bytes,size);
                        m->Update([&](VfxGpuTelemetry &v)
                        {
                            if (v._epoch!=epoch || v._restart_required)
                                return;
                            auto found=std::find_if(v._views.begin(),v._views.end(),[&](const auto &item){return item._view_id==view_id;});
                            if (found==v._views.end())
                            {
                                v._views.emplace_back();
                                found=std::prev(v._views.end());
                            }
                            if (found->_counts_available && found->_sample_frame>frame)
                                return;
                            found->_view_id=view_id;
                            found->_completed_tick=tick;
                            found->_sample_frame=frame;
                            found->_counts_available=true;
                            found->_visible=args[1];
                            found->_args_count=args[1]; // instance count encoded in DrawIndexedArguments
                        });
                    }
                });
        }

        template<class T>
        void Read(CommandBuffer *cmd, GPUBuffer *buffer, u32 count, Vector<T> Readback::*member, u64 epoch)
        {
            const auto readback = _readback;
            cmd->ReadbackBuffer(buffer, false, count * sizeof(T), [readback, member, epoch](const u8 *bytes, u32 size)
            {
                if (!bytes)
                    return;
                std::lock_guard lock(readback->_mutex);
                auto &v = readback->_value;
                v._epoch = epoch;
                auto &out = v.*member;
                out.resize(size / sizeof(T));
                std::memcpy(out.data(), bytes, out.size() * sizeof(T));
            });
        }
    };

    VfxGpuRuntime::VfxGpuRuntime() : _impl(MakeScope<Impl>()) {}
    VfxGpuRuntime::~VfxGpuRuntime() = default;
    void VfxGpuRuntime::BeginFrame()
    {
        _impl->_diagnostics = {};
        ++_impl->_frame;
        if (!_impl->_device_invalidated && GraphicsContext::Get().GetFenceValueGPU()==~u64(0))
            InvalidateDeviceResources();
        for (auto &[key,pool] : _impl->_pools)
        {
            std::erase_if(pool->_views,[&](const auto &entry) {return _impl->_frame-entry.second._last_used_frame>120u;});
            if (auto mailbox=pool->_packet._telemetry)
                mailbox->Update([&](VfxGpuTelemetry &v)
                {
                    std::erase_if(v._views,[&](const auto &item) {return !pool->_views.contains(item._view_id);});
                    v._logical_bytes=PoolLogicalBytes(*pool);
                });
            if (_impl->_readback_enabled)
                SamplePoolAllocations(*pool,_impl->_frame);
        }
        std::erase_if(_impl->_pools, [](const auto &entry)
        {
            const auto scene = entry.second->_scene.lock();
            return !scene || scene->_scene == nullptr;
        });
        std::erase_if(_impl->_snow, [](const auto &entry)
        {
            const auto owner=entry.second._scene.lock();
            return !owner || owner->_scene==nullptr;
        });
    }
    void VfxGpuRuntime::ReleaseSceneGpuVfx(u64 scene_id)
    {
        _impl->_snow.erase(scene_id);
        std::erase_if(_impl->_pools,[scene_id](const auto &entry)
        {
            if (std::get<0>(entry.first)!=scene_id)
                return false;
            if (auto mailbox=entry.second->_packet._telemetry)
                mailbox->Update([](VfxGpuTelemetry &v){v._logical_bytes=0;v._allocation_sampled=false;v._allocation_coverage_complete=false;v._last_lifecycle_event="scene_released";});
            return true;
        });
    }
    void VfxGpuRuntime::InvalidateDeviceResources()
    {
        if (_impl->_device_invalidated)
            return;
        _impl->_device_invalidated=true;
        for (auto &[key,pool]:_impl->_pools)
            if (auto mailbox=pool->_packet._telemetry)
                mailbox->Update([](VfxGpuTelemetry &v)
                {
                    v._restart_required=true;
                    v._fallback_reason="gpu_vfx_device_invalidated";
                    v._last_lifecycle_event="device_invalidated";
                    v._actual_counts_available=false;
                    v._submitted_valid=false;
                    v._completed_valid=false;
                    v._views.clear();
                    v._logical_bytes=0u;
                    v._allocation_sampled=false;
                    v._allocation_coverage_complete=false;
                });
        _impl->_pools.clear();
        _impl->_snow.clear();
        _impl->_snow_texture.Reset();
        _impl->_compute.reset();
        _impl->_graphics.reset();
        _impl->_pixel_candidate_graphics.reset();
        _impl->_quad.reset();
        _impl->_compute_asset.Reset();
        _impl->_graphics_asset.Reset();
        _impl->_pixel_candidate_asset.Reset();
        _impl->_compute_revision=_impl->_graphics_revision=0u;
        _impl->_pixel_candidate_revision=0u;
        _impl->_readback=MakeRef<ReadbackStorage>();
    }
    void VfxGpuRuntime::ResumeAfterDeviceRestore()
    {
        _impl->_device_invalidated=false;
    }
    void VfxGpuRuntime::SetReadbackEnabled(bool enabled) { _impl->_readback_enabled = enabled; }
    bool VfxGpuRuntime::SetBenchmarkThreadgroupSize(u32 threadgroup_size)
    {
        if (!_impl->_pools.empty() || _impl->_compute_asset.IsAssigned() ||
            (_impl->_benchmark_sparse_dispatch && threadgroup_size!=kKernelWidth) ||
            (threadgroup_size!=64u && threadgroup_size!=128u && threadgroup_size!=256u))
            return false;
        _impl->_threadgroup_size=threadgroup_size;
        return true;
    }
    bool VfxGpuRuntime::SetBenchmarkSparseDispatch(bool enabled)
    {
        if (!_impl->_pools.empty() || _impl->_compute_asset.IsAssigned() ||
            (enabled && _impl->_threadgroup_size!=kKernelWidth))
            return false;
        _impl->_benchmark_sparse_dispatch=enabled;
        return true;
    }
    bool VfxGpuRuntime::SetBenchmarkPixelPath(u32 path)
    {
        if (!_impl->_pools.empty() || _impl->_graphics_asset.IsAssigned() || path>2u)
            return false;
        _impl->_benchmark_pixel_path=path;
        return true;
    }
    VfxGpuRuntime::Readback VfxGpuRuntime::LatestReadback() const
    {
        std::lock_guard lock(_impl->_readback->_mutex);
        return _impl->_readback->_value;
    }
    VfxGpuRuntime::Diagnostics VfxGpuRuntime::GetDiagnostics() const
    {
        auto result = _impl->_diagnostics;
        result._pool_count = static_cast<u32>(_impl->_pools.size());
        for (const auto &[key,p] : _impl->_pools)
        {
            result._logical_pool_bytes += PoolLogicalBytes(*p);
        }
        return result;
    }

    void VfxGpuRuntime::PrepareScene(const SceneManagement::Scene &scene,std::span<Camera *const> cameras)
    {
        if (_impl->_device_invalidated)
            return;
        _impl->PrepareSnowfall(scene,cameras);
        Vector<VfxGpuEmitterPacket> packets;
        for (const auto &system : scene.GetRegister().SystemView())
            if (system && system->GetSystemTypeId() == ECS::VfxSystem::StaticSystemTypeId())
            {
                packets = static_cast<ECS::VfxSystem *>(system.get())->ConsumeGpuRenderPackets();
                break;
            }
        if (packets.empty())
        {
            // An empty authored VFX scene may still have transient weather.
            std::erase_if(_impl->_pools,[&](const auto &entry)
            {
                if (std::get<0>(entry.first)!=scene.ID()) return false;
                if (auto mailbox=entry.second->_packet._telemetry)
                    mailbox->Update([](VfxGpuTelemetry &v){v._logical_bytes=0;v._allocation_sampled=false;v._allocation_coverage_complete=false;v._last_lifecycle_event="scene_released";});
                return true;
            });
            return;
        }
        std::set<PoolKey> live;
        RDG::RenderGraph graph;
        bool has_work = false;
        for (auto &packet : packets)
        {
            const auto &plan = packet._plan;
            auto key = PoolKey(scene.ID(), plan._entity_identity, plan._description._id);
            live.insert(key);
            if (!_impl->EnsureCompute())
            {
                _impl->Reject("gpu_vfx_capability_or_compute_shader_unavailable");
                if (packet._telemetry)
                    packet._telemetry->Update([](VfxGpuTelemetry &v){v._fallback_reason="gpu_vfx_capability_or_compute_shader_unavailable";});
                continue;
            }
            auto &p = _impl->_pools[key];
            const bool reset = !p || p->_epoch != plan._epoch || p->_capacity != plan._description._capacity;
            if (reset)
            {
                p = MakeRef<Pool>();
                p->_capacity = plan._description._capacity;
                p->_epoch = plan._epoch;
                p->_scene = scene.LifetimeReference();
                const auto n = p->_capacity;
                p->_state = Buffer(sizeof(GpuParticleState), n, "VFX/State");
                p->_alive[0] = Buffer(4,n,"VFX/AliveA");
                p->_alive[1] = Buffer(4,n,"VFX/AliveB");
                p->_free = Buffer(4,n,"VFX/Free");
                p->_counters = Buffer(4,kCounterCount,"VFX/Counters");
                p->_flags = Buffer(4,std::min(kSpawnLimit,n),"VFX/SpawnFlags");
                if (_impl->_benchmark_sparse_dispatch)
                    p->_dispatch_args=Buffer(4,3,"VFX/SparseDispatchArgs",true,true);
                p->_fast_path=FastPath(plan);
                if (!p->_fast_path && !_impl->PrepareCurves(*p,plan))
                    p->_state.reset();
                else if (p->_fast_path)
                    _impl->PrepareCurves(*p,plan);
            }
            if (!Valid(*p) || (_impl->_benchmark_sparse_dispatch && !p->_dispatch_args))
            {
                ++_impl->_diagnostics._rejected_emitters;
                _impl->_pools.erase(key);
                continue;
            }
            u64 upload_bytes=0u;
            if (reset && p->_curve)
                upload_bytes+=p->_curve->GetResourceDesc()._size+p->_gradient->GetResourceDesc()._size;
            Vector<DispatchTick> ticks;
            for (const auto &tick : plan._ticks)
            {
                DispatchTick dispatch;
                dispatch._plan = tick;
                Vector<BirthRange> ranges;
                for (const auto &range : tick._birth_ranges)
                {
                    ranges.push_back({dispatch._kept, range._count, range._first_birth_offset, range._birth_interval});
                    dispatch._kept += range._count;
                }
                if (!ranges.empty())
                {
                    dispatch._ranges = Buffer(sizeof(BirthRange), static_cast<u32>(ranges.size()), "VFX/BirthRanges", false);
                    if (!dispatch._ranges)
                    {
                        _impl->Reject("gpu_vfx_birth_range_allocation_failed");
                        continue;
                    }
                    dispatch._ranges->SetData(ranges);
                    upload_bytes+=ranges.size()*sizeof(BirthRange);
                }
                ticks.push_back(std::move(dispatch));
            }
            p->_packet = std::move(packet);
            p->_packet._plan._ticks.clear();
            if (_impl->_readback_enabled)
                SamplePoolAllocations(*p,_impl->_frame);
            if (reset && p->_packet._telemetry)
                p->_packet._telemetry->Update([&](VfxGpuTelemetry &v){v._last_lifecycle_event="pool_generation_created";v._compute_shader_revision=_impl->_compute_revision;});
            const bool dispatched=reset || !ticks.empty();
            const bool counter_readback=static_cast<bool>(p->_packet._telemetry) &&
                (p->_submitted_valid || dispatched) && _impl->NeedsReadback(p->_counter_gate,p->_packet._plan._draining || _impl->_readback_enabled);
            if (!dispatched && !counter_readback)
                continue;
            has_work = true;
            RDG::PassDesc desc;
            desc._type = RDG::EPassType::kCompute;
            graph.AddPass(dispatched?"VFX/GpuSimulate":"VFX/TelemetryCounters",desc,
                [p,ticks,dispatched](RDG::RenderGraphBuilder &builder)
                {
                    if (dispatched)
                        DeclarePoolWrite(builder,*p);
                    else
                        builder.Read(builder.Import(p->_counters.get()),EResourceUsage::kCopySrc);
                    for (const auto &tick : ticks)
                        if (tick._ranges)
                            builder.Read(builder.Import(tick._ranges.get()));
                },
                [impl=_impl.get(),p,ticks,reset,dispatched,counter_readback,upload_bytes](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
                {
                    const auto start=std::chrono::steady_clock::now();
                    const auto groups = (p->_capacity + impl->_threadgroup_size - 1u)/impl->_threadgroup_size;
                    if (reset)
                    {
                        impl->Constants(*p,DispatchTick{});
                        impl->Dispatch(cmd,*p,kInit,groups);
                    }
                    for (const auto &tick : ticks)
                    {
                        impl->Constants(*p,tick);
                        impl->Dispatch(cmd,*p,kReset,1);
                        const auto &update=p->_packet._plan._description._update;
                        const bool modules=update._wind_strength>0.0f || update._collision_plane.has_value();
                        impl->Dispatch(cmd,*p,modules?kUpdateModules:kUpdate,groups);
                        impl->Dispatch(cmd,*p,kReserve,1);
                        if (tick._kept != 0u)
                        {
                            const auto spawn_groups = (tick._kept + impl->_threadgroup_size - 1u)/impl->_threadgroup_size;
                            impl->Dispatch(cmd,*p,modules?kSpawnModules:kSpawn,spawn_groups,tick._ranges.get());
                            impl->Dispatch(cmd,*p,kCompact,spawn_groups);
                        }
                        impl->Dispatch(cmd,*p,kFinalize,1);
                        p->_front = 1u-p->_front;
                    }
                    if (dispatched)
                    {
                        p->_submitted_valid=true;
                        p->_submitted_tick=ticks.empty()?0u:ticks.back()._plan._tick;
                        if (auto mailbox=p->_packet._telemetry)
                            mailbox->Update([&](VfxGpuTelemetry &v)
                            {
                                v._submitted_valid=true;
                                v._submitted_tick=p->_submitted_tick;
                                v._submitted_frame=impl->_frame;
                                v._capacity=p->_capacity;
                                v._cpu_upload_bytes=upload_bytes;
                                v._logical_bytes=PoolLogicalBytes(*p);
                                v._cpu_submit_ms=std::chrono::duration<f64,std::milli>(std::chrono::steady_clock::now()-start).count();
                                v._fallback_reason.clear();
                                v._compute_shader_revision=impl->_compute_revision;
                            });
                    }
                    if (counter_readback)
                        impl->RecordCounterTelemetry(cmd,p);
                    if (impl->_readback_enabled && dispatched)
                    {
                        impl->Read(cmd,p->_counters.get(),kCounterCount,&Readback::_counts,p->_epoch);
                        impl->Read(cmd,p->_alive[p->_front].get(),p->_capacity,&Readback::_alive,p->_epoch);
                        impl->Read(cmd,p->_free.get(),p->_capacity,&Readback::_free,p->_epoch);
                        impl->Read(cmd,p->_state.get(),p->_capacity*static_cast<u32>(sizeof(GpuParticleState)),&Readback::_particles,p->_epoch);
                        if (p->_dispatch_args)
                            impl->Read(cmd,p->_dispatch_args.get(),3u,&Readback::_dispatch_args,p->_epoch);
                    }
                });
        }
        std::erase_if(_impl->_pools,[&](const auto &entry) {return std::get<0>(entry.first)==scene.ID() && !live.contains(entry.first);});
        if (has_work)
        {
            RenderPassContext pass{};
            auto &graphics = GraphicsContext::Get();
            if (graphics.HasProducingFrame())
                pass._frame = graphics.GetProducingFrameContext();
            else
                pass._frame._frame_index = graphics.GetFrameCount(); // native standalone test graph
            graph.Execute(GraphicsContext::Get(),pass);
            graph.EndFrame();
        }
    }

    void VfxGpuRuntime::RecordView(RDG::RenderGraph &graph, RenderPassContext &data)
    {
        if (!data._scene_data._scene || !data._view._camera || !data._rg_handles._color_target.IsValid() ||
            !data._rg_handles._depth_target.IsValid())
            return;
        const auto scene_id = data._scene_data._scene->ID();
        if (auto it=_impl->_snow.find(scene_id);it!=_impl->_snow.end() && it->second._active &&
            it->second._generated_frame==_impl->_frame)
        {
            if (!_impl->_snow_texture.IsAssigned())
                _impl->_snow_texture=AssetSystem::Get().Load<Texture2D>("Materials/Snow/T_SnowAtlas_Natural.alasset");
            auto texture=_impl->_snow_texture.Get();
            if (texture)
            {
                VfxRendererDesc renderer;
                renderer._type=EVfxRendererType::kBillboard;
                renderer._blend=EVfxBlendMode::kPremultiplied;
                renderer._sort=EVfxSortMode::kNone;
                renderer._soft_particle_distance=0.12f;
                renderer._apply_medium_fog=data._rg_handles._volumetric_fog_accum.IsValid() &&
                    data._rg_handles._atmosphere_l.IsValid() && data._rg_handles._atmosphere_t.IsValid();
                const auto camera_pos=data._view._camera->Position();
                const Impl::SnowDomain *best=nullptr;
                f32 best_distance=std::numeric_limits<f32>::max();
                for (const auto &domain:it->second._domains)
                {
                    if (!domain->_active) continue;
                    const f32 d2=Math::SqrMagnitude(camera_pos-domain->_center);
                    if (d2<best_distance && std::sqrt(d2)+Impl::kSnowViewRadius<=domain->_radius+0.15f)
                    {
                        best=domain.get();best_distance=d2;
                    }
                }
                if (best && RecordWorldCellDrawable(graph,data,best->_drawable,renderer,texture,Impl::kSnowViewRadius))
                    ++_impl->_diagnostics._snow_view_draws;
            }
        }
        for (const auto &[key,p] : _impl->_pools)
        {
            if (std::get<0>(key)!=scene_id || !p->_packet._plan._visible)
                continue;
            if (!_impl->EnsureGraphics())
            {
                _impl->Reject(p,"gpu_vfx_graphics_shader_unavailable");
                continue;
            }
            auto &v = p->_views[data._view._view_id];
            v._last_used_frame = _impl->_frame;
            if (!v._visible)
                v._visible = Buffer(4,p->_capacity,"VFX/Visible");
            if (!v._args)
                v._args = Buffer(4,5,"VFX/IndirectArgs",true,true);
            if (!v._visible || !v._args)
                continue;
            const auto &renderers=p->_packet._plan._description._renderers;
            const bool needs_sort=std::any_of(renderers.begin(),renderers.end(),[](const auto &r)
                {return r._sort==EVfxSortMode::kBackToFront;});
            const u32 sort_capacity=needs_sort?std::bit_ceil(p->_capacity):0u;
            if (needs_sort && !v._sorted)
                v._sorted=Buffer(sizeof(SortRecord),sort_capacity,"VFX/ViewSort");
            if (!needs_sort)
                v._sorted.reset();
            v._renderer_args.resize(renderers.size());
            Vector<u32> mesh_index_counts(renderers.size(),0u);
            bool has_mesh_args=false;
            for (u32 ri=0;ri<renderers.size();++ri)
            {
                const auto &r=renderers[ri];
                const auto mesh=ri<p->_packet._mesh_snapshots.size()?p->_packet._mesh_snapshots[ri]:nullptr;
                if (r._type!=EVfxRendererType::kMesh || !mesh || r._mesh_submesh>=mesh->SubmeshCount() ||
                    r._mesh_submesh+1u>=mesh->BoundBox().size() || !mesh->GetVertexBuffer() ||
                    !mesh->GetIndexBuffer(static_cast<u16>(r._mesh_submesh)))
                {
                    v._renderer_args[ri].reset();
                    continue;
                }
                const auto count=mesh->GetIndicesCount(static_cast<u16>(r._mesh_submesh));
                if (count<=0)
                    continue;
                if (!v._renderer_args[ri])
                    v._renderer_args[ri]=Buffer(4,5,"VFX/MeshIndirectArgs",true,true);
                if (v._renderer_args[ri])
                {
                    mesh_index_counts[ri]=static_cast<u32>(count);
                    has_mesh_args=true;
                }
            }
            if (auto mailbox=p->_packet._telemetry)
                mailbox->Update([&](VfxGpuTelemetry &t){t._graphics_shader_revision=_impl->_graphics_revision;t._logical_bytes=PoolLogicalBytes(*p);});
            if (_impl->_readback_enabled)
                SamplePoolAllocations(*p,_impl->_frame);
            const auto view = v;
            const auto view_id=data._view._view_id;
            const bool view_readback=static_cast<bool>(p->_packet._telemetry) &&
                _impl->NeedsReadback(view._readback_gate,_impl->_readback_enabled);
            const auto vp = data._view._camera->GetViewProj();
            const auto view_matrix=data._view._camera->GetView();
            const u32 front = p->_front;
            RDG::RGHandle visible, args, sorted;
            Vector<RDG::RGHandle> renderer_args(renderers.size());
            RDG::PassDesc compute;
            compute._type = RDG::EPassType::kCompute;
            graph.AddPass("VFX/ViewCull", compute,
                [p,view,front,&visible,&args](RDG::RenderGraphBuilder &b)
                {
                    b.Read(b.Import(p->_state.get()));
                    b.Read(b.Import(p->_alive[front].get()));
                    b.Read(b.Import(p->_counters.get()));
                    if (p->_dispatch_args)
                        b.Read(b.Import(p->_dispatch_args.get()),EResourceUsage::kIndirectArgument);
                    visible = b.Write(b.Import(view._visible.get()),EResourceUsage::kWriteUAV);
                    args = b.Write(b.Import(view._args.get()),EResourceUsage::kWriteUAV);
                },
                [impl=_impl.get(),p,view,vp,view_id,view_readback](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
                {
                    impl->_compute->SetInts("_VfxTickInfo",{static_cast<i32>(p->_capacity),0,0,0});
                    impl->_compute->SetMatrix("_VfxViewProj",vp);
                    impl->Dispatch(cmd,*p,kViewPrepare,1,nullptr,view._visible.get(),view._args.get());
                    if (!p->_fast_path)
                    {
                        const auto &plan=p->_packet._plan;
                        const bool local=plan._description._space==EVfxSimulationSpace::kLocal;
                        const bool stretch=std::any_of(plan._description._renderers.begin(),plan._description._renderers.end(),
                            [](const auto &r){return r._type==EVfxRendererType::kStretchedBillboard;});
                        impl->_compute->SetMatrix("_VfxEmitterToWorld",plan._emitter_to_world);
                        impl->_compute->SetVector("_VfxViewInfo",Vector4f(local?1.0f:0.0f,p->_max_size_curve*plan._parameters._size,
                            stretch?1.0f:0.0f,MaxMeshRadius(p->_packet)));
                        const auto scale=DrawScale(*p);
                        impl->_compute->SetVector("_VfxViewScale",Vector4f(scale.x,scale.y,0,0));
                    }
                    impl->Dispatch(cmd,*p,p->_fast_path?kViewCull:kViewCullExtended,(p->_capacity+impl->_threadgroup_size-1u)/impl->_threadgroup_size,
                                   nullptr,view._visible.get(),view._args.get());
                    if (view_readback)
                        impl->RecordViewTelemetry(cmd,p,view,view_id);
                    if (impl->_readback_enabled)
                        impl->Read(cmd,view._args.get(),5,&Readback::_args,p->_epoch);
                });
            if (view._sorted)
            {
                graph.AddPass("VFX/ViewSort",compute,
                    [p,view,&visible,&args,&sorted](RDG::RenderGraphBuilder &b)
                    {
                        b.Read(b.Import(p->_state.get()));
                        // The sort init uses canonical RW UAV views for visible/args;
                        // declare conservative version-producing accesses to enforce UAV state.
                        visible=b.Write(visible,EResourceUsage::kWriteUAV);
                        args=b.Write(args,EResourceUsage::kWriteUAV);
                        sorted=b.Write(b.Import(view._sorted.get()),EResourceUsage::kWriteUAV);
                    },
                    [impl=_impl.get(),p,view,view_matrix,sort_capacity](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
                    {
                        const auto &plan=p->_packet._plan;
                        const auto groups=(sort_capacity+impl->_threadgroup_size-1u)/impl->_threadgroup_size;
                        impl->_compute->SetInts("_VfxTickInfo",{static_cast<i32>(p->_capacity),0,0,0});
                        impl->_compute->SetInts("_VfxSortParams",{static_cast<i32>(sort_capacity),0,0,0});
                        impl->_compute->SetMatrix("_VfxSortView",view_matrix);
                        impl->_compute->SetMatrix("_VfxEmitterToWorld",plan._emitter_to_world);
                        impl->_compute->SetVector("_VfxViewInfo",Vector4f(plan._description._space==EVfxSimulationSpace::kLocal?1.0f:0.0f,0,0,0));
                        impl->Dispatch(cmd,*p,kSortInit,groups,nullptr,view._visible.get(),view._args.get(),view._sorted.get());
                        for (u32 length=2u;length<=sort_capacity;length<<=1u)
                            for (u32 stride=length>>1u;stride>0u;stride>>=1u)
                            {
                                impl->_compute->SetInts("_VfxSortParams",{static_cast<i32>(sort_capacity),static_cast<i32>(length),static_cast<i32>(stride),0});
                                impl->Dispatch(cmd,*p,kSortBitonic,groups,nullptr,nullptr,nullptr,view._sorted.get());
                            }
                        if (impl->_readback_enabled)
                            impl->Read(cmd,view._sorted.get(),sort_capacity*4u,&Readback::_sorted_records,p->_epoch);
                    });
            }
            if (has_mesh_args)
            {
                graph.AddPass("VFX/RendererArgs",compute,
                    [view,&args,&renderer_args,mesh_index_counts](RDG::RenderGraphBuilder &b)
                    {
                        args=b.Write(args,EResourceUsage::kWriteUAV);
                        for (u32 i=0;i<mesh_index_counts.size();++i)
                            if (mesh_index_counts[i])
                                renderer_args[i]=b.Write(b.Import(view._renderer_args[i].get()),EResourceUsage::kWriteUAV);
                    },
                    [impl=_impl.get(),p,view,mesh_index_counts](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
                    {
                        for (u32 i=0;i<mesh_index_counts.size();++i)
                        {
                            if (!mesh_index_counts[i])
                                continue;
                            impl->_compute->SetInts("_VfxRendererArgInfo",{static_cast<i32>(mesh_index_counts[i]),0,0,0});
                            impl->Dispatch(cmd,*p,kRendererArgs,1,nullptr,nullptr,view._args.get(),nullptr,view._renderer_args[i].get());
                            if (impl->_readback_enabled)
                                impl->Read(cmd,view._renderer_args[i].get(),5,&Readback::_mesh_args,p->_epoch);
                        }
                    });
            }
            for (u32 ri=0;ri<renderers.size();++ri)
            {
                const auto &r = renderers[ri];
                const bool is_sorted=r._sort==EVfxSortMode::kBackToFront;
                const bool is_mesh=r._type==EVfxRendererType::kMesh;
                const bool medium=r._apply_medium_fog;
                if (is_sorted && !sorted.IsValid())
                {
                    _impl->Reject(p,"gpu_vfx_sort_allocation_failed");
                    continue;
                }
                const auto fog=data._rg_handles._volumetric_fog_accum;
                const auto atmosphere_l=data._rg_handles._atmosphere_l;
                const auto atmosphere_t=data._rg_handles._atmosphere_t;
                if (medium && (!fog.IsValid() || !atmosphere_l.IsValid() || !atmosphere_t.IsValid()))
                {
                    _impl->Reject(p,"gpu_vfx_medium_resources_unavailable");
                    continue;
                }
                Ref<VertexBuffer> vb;
                Ref<IndexBuffer> ib=_impl->_quad;
                Ref<const Mesh> mesh;
                Ref<GPUBuffer> draw_args=view._args;
                auto draw_args_handle=args;
                if (is_mesh)
                {
                    if (!mesh_index_counts[ri] || !renderer_args[ri].IsValid())
                    {
                        _impl->Reject(p,"gpu_vfx_mesh_or_submesh_unavailable");
                        continue;
                    }
                    mesh=p->_packet._mesh_snapshots[ri];
                    vb=mesh->GetVertexBuffer();
                    ib=mesh->GetIndexBuffer(static_cast<u16>(r._mesh_submesh));
                    draw_args=view._renderer_args[ri];
                    draw_args_handle=renderer_args[ri];
                }
                const bool pixel_candidate=_impl->_benchmark_pixel_path!=0u && p->_fast_path && !is_sorted && !is_mesh && !medium &&
                                           r._material_guid.IsEmpty() && r._soft_particle_distance<=1e-5f;
                if (pixel_candidate && !_impl->EnsurePixelCandidateGraphics())
                {
                    _impl->Reject(p,"gpu_vfx_benchmark_pixel_shader_unavailable");
                    continue;
                }
                Ref<Material> mat;
                if (!r._material_guid.IsEmpty())
                {
                    if (ri>=p->_packet._material_snapshots.size() || !p->_packet._material_snapshots[ri])
                    {
                        _impl->Reject(p,"gpu_vfx_material_unavailable");
                        continue;
                    }
                    mat = p->_packet._material_snapshots[ri]->CreateInstance();
                }
                else
                    mat = MakeRef<Material>(pixel_candidate?_impl->_pixel_candidate_graphics.get():_impl->_graphics.get(),"VFX/GpuMaterial");
                if (!mat || !mat->GetActiveShader())
                    continue;
                const bool additive=r._blend==EVfxBlendMode::kAdditive;
                const bool premul=r._blend==EVfxBlendMode::kPremultiplied;
                const char *suffix=additive?"additive":premul?"premul":"alpha";
                String pass_name="vfx_gpu_";
                if (pixel_candidate)
                    pass_name+=_impl->_benchmark_pixel_path==1u?"candidate_b_":"candidate_c_";
                if (is_mesh)
                    pass_name+="mesh_";
                if (medium)
                    pass_name+="medium_";
                if (is_sorted)
                    pass_name+="sorted_";
                if (!p->_fast_path && !is_mesh && !medium && !is_sorted)
                    pass_name+="extended_";
                pass_name+=suffix;
                const i16 pass=mat->GetActiveShader()->FindPass(pass_name);
                const auto buffer_whitelist = [&](const auto &binding) {
                    return binding.first==Shader::PropertyID("g_vfx_state") ||
                           (!is_sorted && binding.first==Shader::PropertyID("g_vfx_visible_indices")) ||
                           (is_sorted && binding.first==Shader::PropertyID("g_vfx_sorted")) ||
                           (!p->_fast_path && (binding.first==Shader::PropertyID("g_vfx_size_curve") ||
                                              binding.first==Shader::PropertyID("g_vfx_color_gradient")));
                };
                const auto texture_whitelist = [&](const auto &binding) {
                    return binding.first == Shader::PropertyID("_MainTex") || binding.first == Shader::PropertyID("_VfxSceneDepth") ||
                           (medium && (binding.first==Shader::PropertyID("_VolumetricFogAccum") ||
                                       binding.first==Shader::PropertyID("_AtmosphereL") ||
                                       binding.first==Shader::PropertyID("_AtmosphereT")));
                };
                if (pass < 0 || !std::all_of(mat->BoundBuffers().begin(), mat->BoundBuffers().end(),buffer_whitelist) ||
                    !std::all_of(mat->BoundTextures().begin(),mat->BoundTextures().end(),texture_whitelist))
                {
                    _impl->Reject(p,"gpu_vfx_material_contract_mismatch");
                    continue;
                }
                const auto &binds = mat->GetActiveShader()->GetBindResInfo(static_cast<u16>(pass),mat->ActiveVariantHash(static_cast<u16>(pass)));
                const auto has = [&](const char *name, EBindResDescType type) {
                    auto it = binds.find(name);
                    return it != binds.end() && (it->second._res_type & type) != 0u;
                };
                const auto &ds = mat->GetActiveShader()->PipelineDepthStencilState(static_cast<u16>(pass));
                const auto &rs = mat->GetActiveShader()->PipelineRasterizerState(static_cast<u16>(pass));
                const auto &bs = mat->GetActiveShader()->PipelineBlendState(static_cast<u16>(pass));
                const bool add = additive;
                const bool extended_contract=p->_fast_path ||
                    (has("g_vfx_size_curve",kBuffer)&&has("g_vfx_color_gradient",kBuffer)&&has("_VfxDrawLocal",kCBufferUInt)&&
                     has("_VfxCurveCount",kCBufferUInt)&&has("_VfxGradientCount",kCBufferUInt)&&has("_VfxDrawTransform",kCBufferMatrix)&&
                     has("_VfxDrawSizeScale",kCBufferFloats)&&has("_VfxDrawColorScale",kCBufferFloats)&&
                     (is_mesh ? (has("_VfxMeshScale",kCBufferFloats)&&has("_VfxMeshRotation",kCBufferFloats)&&has("_VfxMeshAlignment",kCBufferUInt))
                              : (has("_VfxRendererType",kCBufferUInt)&&has("_VfxColumns",kCBufferUInt)&&has("_VfxRows",kCBufferUInt))));
                const bool medium_contract=!medium || (has("_VolumetricFogAccum",kTexture3D)&&has("_AtmosphereL",kTexture3D)&&has("_AtmosphereT",kTexture3D));
                if (!extended_contract || !medium_contract || !has("g_vfx_state", kBuffer) ||
                    !has(is_sorted?"g_vfx_sorted":"g_vfx_visible_indices", kBuffer) ||
                    !has("_MainTex",kTexture2D) ||
                    (!pixel_candidate && (!has("_VfxSceneDepth",kTexture2D) || !has("_VfxSoftDistance",kCBufferFloat) ||
                                          (!medium && !has("_VfxBlendMode",kCBufferUInt)))) ||
                    ds._b_depth_write || ds._depth_test_func == ECompareFunc::kAlways || ds._depth_test_func == ECompareFunc::kNever ||
                    rs._cull_mode != ECullMode::kNone || !bs._b_enable || bs._color_mask != EColorMask::k_RGBA ||
                    bs._color_op != EBlendOp::kAdd || bs._alpha_op != EBlendOp::kAdd ||
                    bs._src_color != (premul ? EBlendFactor::kOne : EBlendFactor::kSrcAlpha) ||
                    bs._dst_color != (add ? EBlendFactor::kOne : EBlendFactor::kOneMinusSrcAlpha) ||
                    bs._src_alpha != EBlendFactor::kOne || bs._dst_alpha != (add ? EBlendFactor::kOne : EBlendFactor::kOneMinusSrcAlpha) ||
                    (is_mesh && !MatchesVertexLayout(*vb,*mat->GetActiveShader(),static_cast<u16>(pass),mat->ActiveVariantHash(static_cast<u16>(pass)))))
                {
                    _impl->Reject(p,"gpu_vfx_material_contract_mismatch");
                    continue;
                }
                Ref<const Texture> texture;
                if (ri<p->_packet._texture_snapshots.size())
                    texture = p->_packet._texture_snapshots[ri];
                if (!texture && !r._texture_guid.IsEmpty())
                {
                    _impl->Reject(p,"gpu_vfx_texture_unavailable");
                    continue;
                }
                if (!texture)
                {
                    auto it = mat->BoundTextures().find(Shader::PropertyID("_MainTex"));
                    if (it != mat->BoundTextures().end())
                        texture = it->second;
                }
                if (!texture && Texture::s_p_default_white)
                    texture = std::dynamic_pointer_cast<const Texture>(Texture::s_p_default_white->SharedFromThis());
                if (!texture)
                    continue;
                const auto color = data._rg_handles._color_target;
                const auto depth = data._rg_handles._depth_target;
                const auto soft = data._rg_handles._depth_tex;
                const auto exposure = data._rg_handles._pre_exposure_ev;
                const auto output = MakeRef<RDG::RGHandle>();
                graph.AddPass("VFX/Draw",RDG::PassDesc{},
                    [&,p,visible,sorted,draw_args_handle,color,depth,soft,exposure,texture,output,is_sorted,medium,pixel_candidate,fog,atmosphere_l,atmosphere_t,vb](RDG::RenderGraphBuilder &b)
                    {
                        b.Read(color,EResourceUsage::kWriteRTV);
                        b.Read(depth,EResourceUsage::kDSV);
                        b.Read(b.Import(p->_state.get()));
                        if (!p->_fast_path)
                        {
                            b.Read(b.Import(p->_curve.get()));
                            b.Read(b.Import(p->_gradient.get()));
                        }
                        b.Read(is_sorted?sorted:visible);
                        b.Read(draw_args_handle,EResourceUsage::kIndirectArgument);
                        if (vb)
                            b.Read(b.Import(vb.get()),EResourceUsage::kVertexBuffer);
                        b.Read(b.Import(const_cast<Texture*>(texture.get())));
                        if (!pixel_candidate && soft.IsValid())
                            b.Read(soft);
                        if (exposure.IsValid())
                            b.Read(exposure);
                        if (medium)
                        {
                            b.Read(fog);
                            b.Read(atmosphere_l);
                            b.Read(atmosphere_t);
                        }
                        *output = b.Write(color);
                        data._rg_handles._color_target = *output;
                    },
                    [impl=_impl.get(),p,mat,view,pass,vb,ib,mesh,draw_args,depth,soft,texture,output,r,is_mesh,is_sorted,medium,pixel_candidate,
                      fog,atmosphere_l,atmosphere_t](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &ctx)
                    {
                        auto *dst = g.Resolve<RenderTexture>(*output);
                        auto *ds = g.Resolve<RenderTexture>(depth);
                        if (!dst || !ds)
                            return;
                        cmd->SetRenderTargetLoadAction(dst,ELoadStoreAction::kLoad);
                        cmd->SetRenderTargetLoadAction(ds,ELoadStoreAction::kLoad);
                        cmd->SetRenderTarget(dst,ds);
                        if (ctx._view._p_per_camera_cbuf)
                            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera,ctx._view._p_per_camera_cbuf);
                        if (ctx._view._p_per_scene_cbuf)
                            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerScene,ctx._view._p_per_scene_cbuf);
                        mat->SetBuffer("g_vfx_state",p->_state.get());
                        if (is_sorted)
                            mat->SetBuffer("g_vfx_sorted",view._sorted.get());
                        else
                            mat->SetBuffer("g_vfx_visible_indices",view._visible.get());
                        if (!p->_fast_path)
                        {
                            mat->SetBuffer("g_vfx_size_curve",p->_curve.get());
                            mat->SetBuffer("g_vfx_color_gradient",p->_gradient.get());
                            mat->SetInt("_VfxRendererType",static_cast<i32>(r._type));
                            mat->SetInt("_VfxColumns",static_cast<i32>(r._flipbook_columns));
                            mat->SetInt("_VfxRows",static_cast<i32>(r._flipbook_rows));
                            if (is_mesh)
                            {
                                mat->SetVector("_VfxMeshScale",Vector4f(r._mesh_scale,0.0f));
                                mat->SetVector("_VfxMeshRotation",Vector4f(r._mesh_rotation_degrees*0.0174532925199433f,0.0f));
                                mat->SetInt("_VfxMeshAlignment",static_cast<i32>(r._mesh_alignment));
                            }
                            mat->SetInt("_VfxDrawLocal",p->_packet._plan._description._space==EVfxSimulationSpace::kLocal?1:0);
                            mat->SetInt("_VfxCurveCount",static_cast<i32>(p->_curve_count));
                            mat->SetInt("_VfxGradientCount",static_cast<i32>(p->_gradient_count));
                            mat->SetMatrix("_VfxDrawTransform",p->_packet._plan._emitter_to_world);
                            mat->SetVector("_VfxDrawSizeScale",DrawScale(*p));
                            mat->SetVector("_VfxDrawColorScale",DrawColor(*p));
                        }
                        mat->SetTexture("_MainTex",const_cast<Texture*>(texture.get()));
                        if (!pixel_candidate)
                        {
                            auto *soft_depth = soft.IsValid() ? g.Resolve<Texture>(soft) : nullptr;
                            mat->SetTexture("_VfxSceneDepth",soft_depth ? soft_depth : Texture::s_p_default_white);
                            mat->SetFloat("_VfxSoftDistance",soft_depth ? r._soft_particle_distance : 0.0f);
                            if (!medium)
                                mat->SetInt("_VfxBlendMode",r._blend==EVfxBlendMode::kAdditive?1:r._blend==EVfxBlendMode::kPremultiplied?2:0);
                        }
                        if (medium)
                        {
                            auto *f=g.Resolve<Texture>(fog),*l=g.Resolve<Texture>(atmosphere_l),*t=g.Resolve<Texture>(atmosphere_t);
                            if (!f || !l || !t)
                                return;
                            mat->SetTexture("_VolumetricFogAccum",f);
                            mat->SetTexture("_AtmosphereL",l);
                            mat->SetTexture("_AtmosphereT",t);
                        }
                        cmd->DrawIndexedIndirect(vb.get(),ib.get(),nullptr,mat.get(),static_cast<u16>(pass),draw_args.get());
                        ++impl->_diagnostics._submitted_indirect_commands;
                        if (pixel_candidate)
                            ++impl->_diagnostics._submitted_pixel_candidate_draws;
                    });
            }
        }
    }

    bool VfxGpuRuntime::RecordWorldCellDrawable(RDG::RenderGraph &graph, RenderPassContext &data,
                                               const VfxWorldCellDrawable &drawable,const VfxRendererDesc &renderer,
                                               Ref<const Texture> texture,f32 view_radius)
    {
        // Stateless producers share the original native particle ABI, shader asset,
        // quad geometry, material bindings and RDG/indirect draw boundary. No Pool entry.
        if (!drawable._state || !drawable._visible || !drawable._args ||
            !data._rg_handles._color_target.IsValid() || !data._rg_handles._depth_target.IsValid() ||
            renderer._type!=EVfxRendererType::kBillboard || renderer._sort!=EVfxSortMode::kNone ||
            renderer._blend!=EVfxBlendMode::kPremultiplied || !renderer._material_guid.IsEmpty() ||
            !_impl->EnsureGraphics())
            return false;
        const bool original_medium=renderer._apply_medium_fog;
        const auto fog=data._rg_handles._volumetric_fog_accum;
        const auto atmosphere_l=data._rg_handles._atmosphere_l;
        const auto atmosphere_t=data._rg_handles._atmosphere_t;
        if (!texture && !renderer._texture_guid.IsEmpty())
            return false;
        if (!texture && Texture::s_p_default_white)
            texture=std::dynamic_pointer_cast<const Texture>(Texture::s_p_default_white->SharedFromThis());
        if (!texture)
            return false;
        auto mat=MakeRef<Material>(_impl->_graphics.get(),"VFX/WorldCellMaterial");
        // Only the scene snowfall producer owns this built-in texture. Keep
        // generic world-cell callers on their existing material/shader passes.
        const bool snow_atlas=view_radius>0.0f && texture.get()==_impl->_snow_texture.Get().get();
        if (snow_atlas && (texture->Width()!=1024 || texture->Height()!=1024 || texture->MipmapLevel()!=9))
        {
            if (_impl->_logged_errors.insert("snow_atlas_bad_texture").second)
                LOG_WARNING("Snow atlas requires 1024x1024 and exactly 9 authored mips; got {}x{} mips={}",texture->Width(),texture->Height(),texture->MipmapLevel());
            return false;
        }
        if (drawable._snow_tumbling && !snow_atlas)
            return false; // never interpret orientation records as generic age/lifetime
        // Weather-owned quality switch. Unlit snow still uses correct camera medium L/T.
        // Ordinary world-cell VFX retain their existing material and medium contract.
        const bool lit=snow_atlas && data._scene_data._scene && data._scene_data._scene->GetWeatherSnapshot()._snowflake_lighting;
        if (!snow_atlas && original_medium && (!fog.IsValid() || !atmosphere_l.IsValid() || !atmosphere_t.IsValid()))
            return false;
        const auto *camera_data=snow_atlas && data._view._p_per_camera_cbuf
            ? ConstantBuffer::As<CBufferPerCameraData>(data._view._p_per_camera_cbuf) : nullptr;
        const bool use_atmosphere=camera_data && camera_data->_atmosphere_transport_enabled>.5f;
        const bool use_legacy_fog=camera_data && !use_atmosphere && camera_data->_volumetric_fog_enabled>.5f;
        const bool medium=snow_atlas ? (use_atmosphere || use_legacy_fog) : original_medium;
        if((use_atmosphere && (!atmosphere_l.IsValid() || !atmosphere_t.IsValid())) ||
           (use_legacy_fog && !fog.IsValid()))
        {
            if(_impl->_logged_errors.insert("snow_missing_medium").second)
                LOG_WARNING("Snowfall: active view medium resource missing; draw rejected.");
            return false;
        }
        const bool compose=snow_atlas && !lit && medium;
        const bool read_fog=medium && (!snow_atlas || use_legacy_fog);
        const bool read_atmosphere=medium && (!snow_atlas || use_atmosphere);
        const auto dir_shadow=data._rg_handles._main_light_shadow_map;
        const auto spot_shadow=data._rg_handles._addi_shadow_maps;
        const auto point_shadow=data._rg_handles._point_light_shadow_maps;
        const auto sh=data._rg_handles._environment_sh;
        const auto solar_lut=data._rg_handles._environment_transmittance_lut;
        const char *pass_name=drawable._snow_tumbling
            ? (medium?"vfx_gpu_world_cell_snow_tumble_atlas_medium_premul":"vfx_gpu_world_cell_snow_tumble_atlas_premul")
            : (snow_atlas
                ? (medium?"vfx_gpu_world_cell_snow_atlas_medium_premul":"vfx_gpu_world_cell_snow_atlas_premul")
                : (medium?"vfx_gpu_world_cell_medium_premul":"vfx_gpu_world_cell_premul"));
        if(lit)
            pass_name=drawable._snow_tumbling
                ? (medium?"vfx_gpu_world_cell_snow_lit_tumble_atlas_medium_premul":"vfx_gpu_world_cell_snow_lit_tumble_atlas_premul")
                : (medium?"vfx_gpu_world_cell_snow_lit_atlas_medium_premul":"vfx_gpu_world_cell_snow_lit_atlas_premul");
        else if(compose)
            pass_name=drawable._snow_tumbling?"vfx_gpu_world_cell_snow_compose_tumble_atlas_medium_premul":"vfx_gpu_world_cell_snow_compose_atlas_medium_premul";
        if(snow_atlas && _impl->_logged_errors.insert(pass_name).second)
            LOG_INFO("Snowfall: {} lighting={} view medium fog={} atmosphere={} light resources declared dir={} spot={} point={} sh={} sun={}",
                     pass_name,lit,read_fog,read_atmosphere,lit&&dir_shadow.IsValid(),lit&&spot_shadow.IsValid(),
                     lit&&point_shadow.IsValid(),lit&&sh.IsValid(),lit&&solar_lut.IsValid());
        const auto pass=mat->GetActiveShader()->FindPass(pass_name);
        if (pass<0)
            return false;
        const auto quad=_impl->_quad;
        const auto color=data._rg_handles._color_target;
        const auto depth=data._rg_handles._depth_target;
        const auto soft=data._rg_handles._depth_tex;
        const auto exposure=data._rg_handles._pre_exposure_ev;
        const auto output=MakeRef<RDG::RGHandle>();
        // Keep only the three buffer owners and relative transform; the view's
        // CPU cell selection can be released by the caller once recorded.
        const auto state=drawable._state,visible=drawable._visible,args=drawable._args;
        const auto state_handle=drawable._state_handle,visible_handle=drawable._visible_handle,args_handle=drawable._args_handle;
        const auto anchor=drawable._anchor_transform;
        graph.AddPass("VFX/WorldCellDraw",RDG::PassDesc{},
            [&,state,visible,args,state_handle,visible_handle,args_handle,color,depth,soft,exposure,texture,output,medium,read_fog,read_atmosphere,fog,atmosphere_l,atmosphere_t,lit,dir_shadow,spot_shadow,point_shadow,sh,solar_lut](RDG::RenderGraphBuilder &b)
            {
                b.Read(color,EResourceUsage::kWriteRTV);
                b.Read(depth,EResourceUsage::kDSV);
                b.Read(state_handle.IsValid()?state_handle:b.Import(state.get()));
                b.Read(visible_handle.IsValid()?visible_handle:b.Import(visible.get()));
                b.Read(args_handle.IsValid()?args_handle:b.Import(args.get()),EResourceUsage::kIndirectArgument);
                b.Read(b.Import(const_cast<Texture*>(texture.get())));
                if (soft.IsValid())
                    b.Read(soft);
                if (exposure.IsValid())
                    b.Read(exposure);
                if (read_fog) b.Read(fog);
                if (read_atmosphere)
                {
                    b.Read(atmosphere_l);
                    b.Read(atmosphere_t);
                }
                if(lit)
                {
                    if(dir_shadow.IsValid()) b.Read(dir_shadow,EResourceUsage::kReadSRV);
                    if(spot_shadow.IsValid()) b.Read(spot_shadow,EResourceUsage::kReadSRV);
                    if(point_shadow.IsValid()) b.Read(point_shadow,EResourceUsage::kReadSRV);
                    if(sh.IsValid()) b.Read(sh,EResourceUsage::kReadSRV);
                    if(solar_lut.IsValid()) b.Read(solar_lut,EResourceUsage::kReadSRV);
                }
                *output=b.Write(color);
                data._rg_handles._color_target=*output;
            },
            [impl=_impl.get(),state,visible,args,anchor,mat,quad,pass,renderer,depth,soft,texture,output,medium,
              read_fog,read_atmosphere,fog,atmosphere_l,atmosphere_t,view_radius,lit,dir_shadow,spot_shadow,point_shadow,sh,solar_lut](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &ctx)
            {
                auto *dst=g.Resolve<RenderTexture>(*output),*ds=g.Resolve<RenderTexture>(depth);
                if (!dst || !ds)
                    return;
                cmd->SetRenderTargetLoadAction(dst,ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ds,ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(dst,ds);
                if (ctx._view._p_per_camera_cbuf)
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera,ctx._view._p_per_camera_cbuf);
                if (ctx._view._p_per_scene_cbuf)
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerScene,ctx._view._p_per_scene_cbuf);
                mat->SetBuffer("g_vfx_state",state.get());
                mat->SetBuffer("g_vfx_visible_indices",visible.get());
                mat->SetMatrix("_VfxDrawTransform",anchor);
                mat->SetFloat("_VfxWorldCellRadius",view_radius);
                mat->SetTexture("_MainTex",const_cast<Texture*>(texture.get()));
                auto *soft_depth=soft.IsValid()?g.Resolve<Texture>(soft):nullptr;
                mat->SetTexture("_VfxSceneDepth",soft_depth?soft_depth:Texture::s_p_default_white);
                mat->SetFloat("_VfxSoftDistance",soft_depth?renderer._soft_particle_distance:0.0f);
                if(lit)
                {
                    u32 flags=0u;
                    if(dir_shadow.IsValid())
                        if(auto *map=g.Resolve<Texture>(dir_shadow)) { mat->SetTexture("_SnowDirectionalShadow",map); flags|=1u; }
                    if(spot_shadow.IsValid())
                        if(auto *map=g.Resolve<Texture>(spot_shadow)) { mat->SetTexture("_SnowSpotShadow",map); flags|=2u; }
                    if(point_shadow.IsValid())
                        if(auto *map=g.Resolve<Texture>(point_shadow)) { mat->SetTexture("_SnowPointShadow",map); flags|=4u; }
                    if(sh.IsValid())
                        if(auto *buf=g.Resolve<GPUBuffer>(sh)) { mat->SetBuffer("_SnowEnvironmentSH",buf); flags|=8u; }
                    if(solar_lut.IsValid()) flags|=16u;
                    mat->SetFloat("_VfxGpuPadding",static_cast<f32>(flags));
                }
                if (!medium)
                    mat->SetInt("_VfxBlendMode",2);
                if (read_fog)
                {
                    auto *f=g.Resolve<Texture>(fog);
                    if(!f) return;
                    mat->SetTexture("_VolumetricFogAccum",f);
                }
                if (read_atmosphere)
                {
                    auto *l=g.Resolve<Texture>(atmosphere_l),*t=g.Resolve<Texture>(atmosphere_t);
                    if(!l || !t) return;
                    mat->SetTexture("_AtmosphereL",l);
                    mat->SetTexture("_AtmosphereT",t);
                }
                cmd->DrawIndexedIndirect(nullptr,quad.get(),nullptr,mat.get(),static_cast<u16>(pass),args.get());
                ++impl->_diagnostics._submitted_indirect_commands;
            });
        return true;
    }
}
