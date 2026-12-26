#include "Render/Vfx/VfxWorldCellProducer.h"
#include "Render/Vfx/VfxGpuAbi.h"
#include "Render/Vfx/VfxSnowWorldCellAbi.h"
#include "Weather/SnowfallLattice.h"
#include "Render/Vfx/SnowPrecipitationExposure.h"
#include "Render/Texture.h"
#include <bit>
#include "Framework/Common/AssetSystem.h"
#include "RHI/Device.h"
#include "Render/GraphicsContext.h"
#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kKernelWidth = 128u;
        bool FiniteVector(const std::array<f64,3> &value)
        {
            return std::all_of(value.begin(),value.end(),[](f64 v){return std::isfinite(v);});
        }

        Ref<GPUBuffer> CreateBuffer(u32 stride, u32 count, const String &name, bool output, bool indirect = false)
        {
            BufferCreateDesc desc{};
            desc._resource._size = static_cast<u64>(stride)*std::max(count,1u);
            desc._resource._usage = RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination;
            desc._resource._memory = RHI::EMemoryUsage::kGpuOnly;
            if (!indirect)
            {
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kShaderResource;
                auto view = RHI::DefaultBufferViewDesc(desc._resource,RHI::EBufferViewType::kShaderResource,RHI::EBufferViewMode::kStructured);
                view._stride = stride;
                desc._default_views._srv = view;
            }
            if (output)
            {
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kStorage;
                auto view = RHI::DefaultBufferViewDesc(desc._resource,RHI::EBufferViewType::kStorage,RHI::EBufferViewMode::kStructured);
                view._stride = stride;
                desc._default_views._uav = view;
            }
            if (indirect)
                desc._resource._usage = desc._resource._usage | RHI::EBufferUsage::kIndirect;
            desc._upload_stride = stride;
            return GPUBuffer::CreateSync(desc,name);
        }
    }

    bool VfxWorldCellClock::AdvanceTicks(u64 ticks, const std::array<f64,3> &wind_mps)
    {
        if (ticks > std::numeric_limits<u64>::max()-_tick || !FiniteVector(wind_mps) || !FiniteVector(_wind_translation))
            return false;
        auto next = _wind_translation;
        for (u32 axis=0;axis<3;++axis)
            next[axis] = std::fma(wind_mps[axis],static_cast<f64>(ticks)*kFixedStep,next[axis]);
        if (!FiniteVector(next))
            return false;
        _wind_translation = next;
        _wind_velocity = wind_mps;
        _tick += ticks;
        return true;
    }

    bool VfxWorldCellFloor(f64 coordinate, f64 cell_size, i64 &cell_id)
    {
        if (!std::isfinite(coordinate) || !std::isfinite(cell_size) || cell_size<=0)
            return false;
        const f64 v = std::floor(coordinate/cell_size);
        // double(INT64_MAX) rounds to +2^63, which must be rejected before the cast.
        if (!std::isfinite(v) || v < -9223372036854775808.0 || v >= 9223372036854775808.0)
            return false;
        cell_id = static_cast<i64>(v);
        return true;
    }

    bool BuildVfxWorldCellSelection(const VfxWorldCellDesc &desc,const VfxWorldCellClock &clock,
        const VfxWorldCellView &view,VfxWorldCellSelection &out,String &error)
    {
        out = {};
        error.clear();
        const bool layered_snow=desc._snow_density_layers>=0.0f;
        const u32 particle_budget=layered_snow ? Snowfall::kSceneDomainParticleBudget : VfxWorldCellDesc::kMaxParticles;
        const bool valid_snow_contract=layered_snow
            ? desc._scene_domain && std::isfinite(desc._snow_density_layers) && desc._snow_density_layers>0.0f &&
              desc._snow_density_layers<=Snowfall::kMaxDensityMultiplier &&
              desc._slots_per_cell==Snowfall::SlotsForLayers(desc._snow_density_layers) &&
              desc._cell_size_m==Snowfall::kCellSizeMeters && desc._base_size_m<=Snowfall::kMaxSizeMeters &&
              desc._flutter_amplitude_m<=Snowfall::kMaxFlutterMeters &&
              view._outer_radius_m<=Snowfall::DomainRadiusCap(desc._slots_per_cell)+1e-5
            : desc._snow_density_layers==-1.0f;
        if (!valid_snow_contract || (desc._snow_tumbling && !layered_snow) || (clock._integrated_fall_displacement_m &&
                (!std::isfinite(*clock._integrated_fall_displacement_m) || *clock._integrated_fall_displacement_m<0.0)))
        {
            error="world_cell_invalid_input";
            return false;
        }
        if (!FiniteVector(view._world_position) || !FiniteVector(clock._wind_translation) || !FiniteVector(clock._wind_velocity) ||
            !std::isfinite(desc._cell_size_m) || desc._cell_size_m<0.01 || desc._cell_size_m>1000.0 ||
            desc._slots_per_cell==0 || desc._slots_per_cell>particle_budget ||
            !std::isfinite(desc._fall_speed_mps) || desc._fall_speed_mps<0 || desc._fall_speed_mps>100 ||
            !std::isfinite(desc._flutter_amplitude_m) || desc._flutter_amplitude_m<0 || desc._flutter_amplitude_m>desc._cell_size_m ||
            !std::isfinite(desc._base_size_m) || desc._base_size_m<=0 || desc._base_size_m>desc._cell_size_m ||
            !std::isfinite(desc._density) || desc._density<0 || desc._density>1 ||
            !std::isfinite(desc._size_variation) || desc._size_variation<0 || desc._size_variation>1 ||
            view._frustum_planes.size()>6u ||
            !std::isfinite(view._inner_radius_m) || !std::isfinite(view._outer_radius_m) ||
            view._inner_radius_m<0 || view._outer_radius_m<=view._inner_radius_m)
        {
            error = "world_cell_invalid_input";
            return false;
        }
        for (u32 axis=0;axis<3;++axis)
            if (std::abs(clock._wind_velocity[axis])>static_cast<f64>(std::numeric_limits<f32>::max())*0.5)
            {
                error="world_cell_wind_out_of_range";
                return false;
            }
        for (u32 axis=0;axis<4;++axis)
            if (!std::isfinite(desc._color[axis]) || desc._color[axis]<0 || (axis==3 && desc._color[axis]>1))
            {
                error = "world_cell_invalid_color";
                return false;
            }
        for (const auto &plane:view._frustum_planes)
        {
            if (!std::all_of(plane.begin(),plane.end(),[](f64 v){return std::isfinite(v);}) ||
                std::hypot(plane[0],plane[1],plane[2])<=1e-12)
            {
                error = "world_cell_invalid_frustum";
                return false;
            }
        }
        auto advection = clock._wind_translation;
        // Translation in the infinite source lattice, not watertight wrap/reseed per camera.
        advection[1] -= clock._integrated_fall_displacement_m.value_or(
            static_cast<f64>(clock._tick)*VfxWorldCellClock::kFixedStep*desc._fall_speed_mps);
        const f64 amplitude = desc._flutter_amplitude_m;
        const f64 extra = amplitude + 0.7071067811865475*desc._base_size_m;
        const f64 cell_radius = desc._cell_size_m*0.8660254037844386+extra;
        std::array<i64,3> minimum{},maximum{};
        u64 box_count=1;
        for (u32 axis=0;axis<3;++axis)
        {
            const f64 coordinate = view._world_position[axis]-advection[axis];
            i64 anchor_cell{};
            // Keep adjacent integer-cell IDs distinguishable at double precision.
            if (!std::isfinite(coordinate) || std::abs(coordinate/desc._cell_size_m)>4503599627370494.0 ||
                std::abs(view._world_position[axis]/desc._cell_size_m)>4503599627370494.0 ||
                !VfxWorldCellFloor(view._world_position[axis],desc._cell_size_m,anchor_cell) ||
                !VfxWorldCellFloor(coordinate-view._outer_radius_m-extra,desc._cell_size_m,minimum[axis]) ||
                !VfxWorldCellFloor(coordinate+view._outer_radius_m+extra,desc._cell_size_m,maximum[axis]))
            {
                error = "world_cell_coordinate_out_of_range";
                return false;
            }
            out._anchor[axis] = static_cast<f64>(anchor_cell)*desc._cell_size_m;
            if (!std::isfinite(out._anchor[axis]) || std::abs(out._anchor[axis])>std::numeric_limits<f32>::max())
            {
                error = "world_cell_anchor_out_of_range";
                return false;
            }
            out._camera_relative[axis] = static_cast<f32>(view._world_position[axis]-out._anchor[axis]);
            const f64 extent = static_cast<f64>(maximum[axis])-static_cast<f64>(minimum[axis])+1.0;
            if (extent<1 || extent>VfxWorldCellDesc::kMaxCells || box_count>VfxWorldCellDesc::kMaxCells/static_cast<u64>(extent))
            {
                error = "world_cell_selection_budget_exceeded";
                return false;
            }
            box_count *= static_cast<u64>(extent);
        }
        out._cells.reserve(static_cast<size_t>(box_count));
        for (i64 z=minimum[2];z<=maximum[2];++z)
            for (i64 y=minimum[1];y<=maximum[1];++y)
                for (i64 x=minimum[0];x<=maximum[0];++x)
                {
                    const i64 key[3]={x,y,z};
                    std::array<f64,3> center{};
                    VfxWorldCellGpuCell cell;
                    for (u32 axis=0;axis<3;++axis)
                    {
                        // Do cancellation in double; the f32 output carries only a small offset.
                        const f64 origin = std::fma(static_cast<f64>(key[axis]),desc._cell_size_m,advection[axis]-out._anchor[axis]);
                        cell._origin[axis] = static_cast<f32>(origin);
                        center[axis] = origin+desc._cell_size_m*0.5-out._camera_relative[axis];
                        const u64 bits=static_cast<u64>(key[axis]);
                        cell._id_lo[axis]=static_cast<u32>(bits);
                        cell._id_hi[axis]=static_cast<u32>(bits>>32u);
                    }
                    if (std::hypot(center[0],center[1],center[2])>view._outer_radius_m+cell_radius)
                        continue;
                    bool culled=false;
                    for (const auto &plane:view._frustum_planes)
                        if (plane[0]*center[0]+plane[1]*center[1]+plane[2]*center[2]+plane[3] <
                            -cell_radius*std::hypot(plane[0],plane[1],plane[2]))
                        {
                            culled=true;
                            break;
                        }
                    if (culled)
                        continue;
                    if (out._cells.size()>=particle_budget/desc._slots_per_cell)
                    {
                        error = "world_cell_particle_budget_exceeded";
                        out={};
                        return false;
                    }
                    out._cells.push_back(cell);
                }
        out._particle_count=static_cast<u32>(out._cells.size())*desc._slots_per_cell;
        return true;
    }

    struct VfxWorldCellProducer::Impl
    {
        AssetRef<ComputeShader> _asset;
        Ref<ComputeShader> _shader;
        u64 _revision = 0u;
        ComputeShaderKernelId _kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _snow_tumbling_kernel = kInvalidComputeShaderKernelId;

        bool EnsureShader()
        {
            auto *resources = AssetSystem::TryGet();
            if (!resources || resources->IsCpuOnly())
                return false;
            auto &graphics=GraphicsContext::Get();
            const auto &caps=graphics.Device().Capabilities();
            if (caps._shader_model_major<6u || (caps._shader_model_major==6u && caps._shader_model_minor<6u) || caps._resource_binding_tier==0)
                return false;
            if (!_asset.IsAssigned())
                _asset=resources->Load<ComputeShader>("Shaders/hlsl/Compute/vfx_world_cell_generate.alasset");
            auto shader=_asset.Get();
            const auto rev=_asset.Handle().GetRevision();
            if (shader && shader==_shader && rev==_revision)
                return _kernel!=kInvalidComputeShaderKernelId;
            if (!shader || !shader->Compile())
                return false;
            _kernel=shader->FindKernel("VfxWorldCellGenerate");
            _snow_tumbling_kernel=shader->FindKernel("VfxSnowWorldCellTumblingGenerate");
            _shader=std::move(shader);
            _revision=rev;
            return _kernel!=kInvalidComputeShaderKernelId;
        }
    };

    VfxWorldCellProducer::VfxWorldCellProducer() : _impl(MakeScope<Impl>()) {}
    VfxWorldCellProducer::~VfxWorldCellProducer() = default;

    bool VfxWorldCellProducer::Record(RDG::RenderGraph &graph,const VfxWorldCellDesc &desc,const VfxWorldCellClock &clock,
                                     const VfxWorldCellView &view,VfxWorldCellDrawable &out,String &error,const SnowExposureMap *exposure)
    {
        out._state_handle={}; out._visible_handle={}; out._args_handle={};
        out._count=0; out._snow_tumbling=false; out._selection={}; out._anchor_transform=Matrix4x4f::Identity();
        if (!BuildVfxWorldCellSelection(desc,clock,view,out._selection,error))
            return false;
        if (!_impl->EnsureShader())
        {
            error="world_cell_compute_unavailable";
            return false;
        }
        if (desc._snow_tumbling && _impl->_snow_tumbling_kernel==kInvalidComputeShaderKernelId)
        {
            error="snow_tumbling_compute_unavailable";
            return false;
        }
        out._snow_tumbling=desc._snow_tumbling;
        out._count=out._selection._particle_count;
        const u32 cell_count=static_cast<u32>(out._selection._cells.size());
        if (!out._state || !out._visible || !out._args || out._capacity<out._count)
        {
            out._capacity=std::bit_ceil(std::max(1u,out._count));
            out._state=CreateBuffer(sizeof(GpuParticleState),out._capacity,"VFX/WorldCellState",true);
            out._visible=CreateBuffer(sizeof(u32),out._capacity,"VFX/WorldCellVisible",true);
            out._args=CreateBuffer(sizeof(u32),5,"VFX/WorldCellArgs",true,true);
        }
        if (!out._cells || out._cell_capacity<cell_count)
        {
            out._cell_capacity=std::bit_ceil(std::max(1u,cell_count));
            out._cells=CreateBuffer(sizeof(VfxWorldCellGpuCell),out._cell_capacity,"VFX/WorldCellSelection",false);
        }
        auto cells=out._cells;
        if (!out._state || !out._visible || !out._args || !cells)
        {
            error="world_cell_buffer_allocation_failed";
            out={};
            return false;
        }
        if (!out._selection._cells.empty())
            cells->SetData(out._selection._cells);
        else
            cells->SetData(Vector<VfxWorldCellGpuCell>(1));
        for (u32 axis=0;axis<3;++axis)
            out._anchor_transform[3][axis]=static_cast<f32>(out._selection._anchor[axis]);
        const auto shader=_impl->_shader;
        const auto kernel=desc._snow_tumbling?_impl->_snow_tumbling_kernel:_impl->_kernel;
        const auto state=out._state, visible=out._visible,args=out._args;
        const auto count=out._count;
        const Vector4f camera(out._selection._camera_relative,0.0f);
        const Vector4f radial(static_cast<f32>(view._inner_radius_m),static_cast<f32>(view._outer_radius_m),
                              static_cast<f32>(desc._cell_size_m),desc._flutter_amplitude_m);
        const Vector4f velocity(static_cast<f32>(clock._wind_velocity[0]),static_cast<f32>(clock._wind_velocity[1])-desc._fall_speed_mps,
                                static_cast<f32>(clock._wind_velocity[2]),desc._base_size_m);
        const u32 phase=static_cast<u32>(clock._tick%VfxWorldCellClock::kFlutterPeriodTicks);
        const auto &motion=clock._snow_motion;
        const Vector4f snow_motion(
            static_cast<f32>((phase+motion._fractional_tick)/VfxWorldCellClock::kFlutterPeriodTicks),
            static_cast<f32>(motion.FlutterRate()),
            static_cast<f32>(motion._wind_blend._value),
            static_cast<f32>(motion.BlendRate()));
        const Vector4f snow_wind(static_cast<f32>(motion._gust_phase),
            static_cast<f32>(motion._gust_phase_rate),
            static_cast<f32>(motion._angular_amplitude_rad._value),motion._paused?1.0f:0.0f);
        const auto exposure_texture=exposure?exposure->_height:Ref<RenderTexture>{};
        const auto exposure_handle=exposure?exposure->_height_handle:RDG::RGHandle{};
        const auto exposure_bounds=exposure_texture?exposure->_bounds:Vector4f(0.0f);
        const bool layered_snow=desc._snow_density_layers>=0.0f;
        // z=0 ordinary, z=1 legacy scene-domain, z=2 weather-layered scene domain.
        const Vector4f controls(layered_snow?desc._snow_density_layers:desc._density,desc._size_variation,
                               layered_snow?2.0f:(desc._scene_domain?1.0f:0.0f),exposure_texture?1.0f:0.0f);
        auto *default_texture=Texture::s_p_default_white;
        RDG::PassDesc pass;
        pass._type=RDG::EPassType::kCompute;
        graph.AddPass("VFX/WorldCellGenerate",pass,
            [&out,state,visible,args,cells,exposure_texture,exposure_handle,default_texture](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(builder.Import(cells.get()));
                if (exposure_texture)
                    builder.Read(exposure_handle.IsValid()?exposure_handle:builder.Import(exposure_texture.get()));
                else if (default_texture)
                    builder.Read(builder.Import(default_texture));
                out._state_handle=builder.Write(builder.Import(state.get()),EResourceUsage::kWriteUAV);
                out._visible_handle=builder.Write(builder.Import(visible.get()),EResourceUsage::kWriteUAV);
                out._args_handle=builder.Write(builder.Import(args.get()),EResourceUsage::kWriteUAV);
            },
            [shader,kernel,state,visible,args,cells,count,desc,camera,radial,velocity,phase,controls,snow_motion,snow_wind,exposure_texture,exposure_bounds,default_texture,anchor=out._selection._anchor](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
            {
                shader->SetInts("_WorldCellInfo",{static_cast<i32>(count),static_cast<i32>(desc._slots_per_cell),static_cast<i32>(phase),
                                                 static_cast<i32>(VfxWorldCellClock::kFlutterPeriodTicks)});
                shader->SetInts("_WorldCellSeed",{static_cast<i32>(desc._seed),static_cast<i32>(desc._seed>>32u),0,0});
                shader->SetVector("_WorldCellCamera",camera);
                shader->SetVector("_WorldCellRadius",radial);
                shader->SetVector("_WorldCellVelocity",velocity);
                shader->SetVector("_WorldCellColor",desc._color);
                shader->SetVector("_WorldCellControls",controls);
                if (desc._snow_tumbling)
                {
                    shader->SetVector("_SnowMotion",snow_motion);
                    shader->SetVector("_SnowWind",snow_wind);
                }
                shader->SetVector("_WorldCellExposureBounds",exposure_bounds);
                shader->SetVector("_WorldCellWorldAnchor",Vector4f(static_cast<f32>(anchor[0]),static_cast<f32>(anchor[1]),static_cast<f32>(anchor[2]),0.0f));
                shader->SetTexture(kernel,"_WorldCellExposure",exposure_texture?static_cast<Texture*>(exposure_texture.get()):default_texture);
                shader->SetBuffer(kernel,"_WorldCells",cells.get());
                shader->SetBuffer(kernel,"_WorldCellState",state.get());
                shader->SetBuffer(kernel,"_WorldCellVisible",visible.get());
                shader->SetBuffer(kernel,"_WorldCellArgs",args.get());
                cmd->Dispatch(shader.get(),kernel,static_cast<u16>(std::max(1u,(count+kKernelWidth-1u)/kKernelWidth)),1u,1u);
                cmd->UavBarrier();
            });
        error.clear();
        return true;
    }
}
