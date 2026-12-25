// Private cloud transport implementation included by VolumetricClouds.cpp.
// The sparse hierarchy is built from GPU snapshot cell statistics, not an authored fixture.
namespace
{
    constexpr u32 kHOX=96, kHOY=24, kHOZ=96;
    constexpr u32 kHODX=2*kHOX, kHODY=2*kHOY, kHODZ=2*kHOZ;
    constexpr u32 kHOMX=kHODX/8, kHOMY=kHODY/8, kHOMZ=kHODZ/8;
    constexpr u32 kHOCells=kHOX*kHOY*kHOZ;
    constexpr u32 kHOPhotons=262144, kHOPhotonBatch=16384, kHOCycles=8, kHOSlice=4;
    constexpr f64 kHOPhaseG=.45*.90+.2395*.51-.1705*.19+.14*.94;
    struct HONode
    {
        std::array<i32,6> adj;
        std::array<f32,6> cond{};
        f32 diag=0, mass=0;
        i32 parent=-1;
        f32 leak=0; // HLSL reads asfloat(node.pad)
        std::array<i32,8> child;
        HONode() { adj.fill(-1); child.fill(-1); }
    };
    static_assert(sizeof(HONode)==96);
    struct HOTopology
    {
        std::vector<HONode> nodes;
        std::vector<i32> map;
        std::vector<u32> counts, offsets;
        f32 max_sigma=0;
        std::atomic<i32> status{0};
    };
    struct HODim
    {
        i32 x,y,z;
        i32 size() const {return x*y*z;}
        i32 flat(i32 x_,i32 y_,i32 z_) const {return (z_*y+y_)*x+x_;}
        std::array<i32,3> coord(i32 i) const {return {i%x,i/x%y,i/(x*y)};}
    };
    static void BuildHOTopology(HOTopology &out,const std::vector<f32> &stats,Vector3f size)
    {
        if(stats.size()!=kHOCells*2)return;
        HODim dim{(i32)kHOX,(i32)kHOY,(i32)kHOZ};
        out.map.assign(kHOCells,-1);
        std::vector<i32> keys;
        std::vector<HONode> fine;
        std::vector<f64> diffusion;
        const f64 h[3]={size.x/kHOX,size.y/kHOY,size.z/kHOZ};
        const f64 volume=h[0]*h[1]*h[2];
        for(u32 i=0;i<kHOCells;++i)
        {
            const f32 m=stats[2*i],mx=stats[2*i+1];
            if(!std::isfinite(m)||!std::isfinite(mx)||m<0||mx<0)return;
            out.max_sigma=std::max(out.max_sigma,mx);
            if(m<=0)continue;
            out.map[i]=static_cast<i32>(fine.size());
            keys.push_back((i32)i);fine.emplace_back();fine.back().mass=m;
            diffusion.push_back(volume/(3.0*(1.0-kHOPhaseG)*m));
        }
        if(fine.empty()||!(out.max_sigma>0))return;
        const i32 stride[]={1,dim.x,dim.x*dim.y},limits[]={dim.x,dim.y,dim.z};
        for(size_t i=0;i<fine.size();++i)
        {
            const auto xyz=dim.coord(keys[i]);auto &n=fine[i];
            f64 total=0,leak=0;
            for(i32 k=0;k<6;++k)
            {
                const i32 a=k/2,sg=k%2?1:-1,coord=xyz[a]+sg;
                const i32 j=coord<0||coord>=limits[a]?-1:out.map[keys[i]+sg*stride[a]];
                const f64 area=volume/h[a];
                const f64 conduct=j>=0?area/(h[a]*.5*(1.0/diffusion[i]+1.0/diffusion[j])):
                                            area/(h[a]*.5/diffusion[i]+2.0);
                n.adj[k]=j;n.cond[k]=static_cast<f32>(conduct);
                total+=conduct;if(j<0)leak+=conduct;
            }
            n.diag=static_cast<f32>(total);n.leak=static_cast<f32>(leak);
            if(!std::isfinite(n.diag)||n.diag<=0)return;
        }
        std::vector<std::vector<HONode>> levels;
        levels.push_back(std::move(fine));
        while(levels.back().size()>24)
        {
            auto &f=levels.back();
            HODim next{(dim.x+1)/2,(dim.y+1)/2,(dim.z+1)/2};
            std::vector<i32> dense(next.size(),-1),nextkeys,parents(keys.size());
            std::vector<HONode> coarse;
            std::vector<u32> child_counts;
            for(size_t i=0;i<keys.size();++i)
            {
                const auto c=dim.coord(keys[i]);const auto key=next.flat(c[0]/2,c[1]/2,c[2]/2);
                i32 j=dense[key];
                if(j<0){j=(i32)coarse.size();dense[key]=j;nextkeys.push_back(key);coarse.emplace_back();child_counts.push_back(0);}
                parents[i]=j;f[i].parent=j;
                auto &cn=coarse[j];if(child_counts[j]>=8)return;
                cn.child[child_counts[j]++]=(i32)i;cn.leak+=f[i].leak;
            }
            for(size_t i=0;i<f.size();++i)
            {
                auto &n=coarse[parents[i]];
                for(i32 k=0;k<6;++k)
                {
                    i32 a=f[i].adj[k];if(a<0)continue;
                    i32 j=parents[a];if(j==parents[i])continue;
                    if(n.adj[k]>=0&&n.adj[k]!=j)return;
                    n.adj[k]=j;n.cond[k]+=f[i].cond[k];
                }
            }
            for(auto &n:coarse)
            {
                n.diag=n.leak;for(auto c:n.cond)n.diag+=c;
                if(!std::isfinite(n.diag)||n.diag<=0)return;
            }
            if(coarse.size()>=f.size())return;
            levels.push_back(std::move(coarse));keys=std::move(nextkeys);dim=next;
        }
        u32 total=0;
        for(const auto &l:levels){out.offsets.push_back(total);out.counts.push_back((u32)l.size());total+=(u32)l.size();}
        out.nodes.reserve(total);
        for(size_t i=0;i<levels.size();++i)
        {
            for(auto n:levels[i])
            {
                for(auto &a:n.adj)if(a>=0)a+=out.offsets[i];
                if(n.parent>=0)n.parent+=out.offsets[i+1];
                for(auto &c:n.child)if(c>=0)c+=out.offsets[i-1];
                out.nodes.push_back(n);
            }
        }
        out.status.store(1,std::memory_order_release);
    }
    static Ref<GPUBuffer> HOBuffer(u32 count,u32 stride,const String &name,bool writable)
    {
        BufferDesc d;
        d._target=EGPUBufferTarget::kStructured|EGPUBufferTarget::kCopySource|EGPUBufferTarget::kCopyDestination;
        d._element_num=count;d._element_size=stride;d._size=count*stride;
        d._is_random_write=writable;d._is_create_uav=writable;d._is_create_srv=true;
        return GPUBuffer::Create(d,name);
    }
    static Ref<Texture3D> HOTex(u16 w,u16 h,u16 d,EALGFormat format,const char *name)
    {
        TextureDesc desc{};desc._width=w;desc._height=h;desc._depth=d;
        desc._dimension=ETextureDimension::kTex3D;desc._format=format;
        desc._is_random_access=true;desc._is_color_target=false;desc._mip_num=1;
        auto r=Texture3D::Create(desc);
        if(r){r->Name(name);r->Apply();}
        return r;
    }
    static bool HOReady(const Ref<ComputeShader> &shader,ComputeShaderKernelId kernel)
    {
        return shader && shader->IsKernelValid(kernel) &&
            shader->GetKernelVariantState(kernel,shader->ActiveVariant(kernel))==EShaderVariantState::kReady &&
            shader->GetKernelVariantCompilationState(kernel,shader->ActiveVariant(kernel))==EShaderVariantState::kReady;
    }
}

struct VolumetricCloudsPass::HighOrderState
{
    struct Key
    {
        std::vector<u64> values;
        bool operator==(const Key &r)const{return values==r.values;}
    };
    struct Epoch
    {
        Key key; CloudsShaderParams params;
        Vector3f lo{},extent{},wind{},sun{},sun_u{},sun_v{};
        Vector4f bounds{},projection{};
        Ref<Texture3D> density,major;
        Ref<GPUBuffer> stats,nodes,map,counts,work,cache,validation;
        std::array<Ref<Texture3D>,4> fields;
        Ref<HOTopology> topo;
        std::atomic<i32> validated{0};
        u32 phase=0,slice=0,photons=0,cycles=0;
        u64 start_frame=0;
    };
    AssetRef<ComputeShader> shader_ref;
    Ref<Epoch> pending,active;
    u64 last_frame=~0ull;
    const void *scene=nullptr;

    static Vector3f Cross(Vector3f a,Vector3f b)
    {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
    static Key MakeKey(const VolumetricCloudsPass &p,const RenderPassContext &ctx)
    {
        const auto &a=p._params;Key k;
        auto add=[&](u64 v){k.values.push_back(v);};
        auto f=[&](f32 v){u32 x;std::memcpy(&x,&v,4);add(x);};
        auto vec4=[&](Vector4f v){f(v.x);f(v.y);f(v.z);f(v.w);};
        auto vec3=[&](Vector3f v){f(v.x);f(v.y);f(v.z);};
        auto tex=[&](const GpuResource *v){add(reinterpret_cast<uintptr_t>(v));add(v?v->UploadRevision():0);};
        add(reinterpret_cast<uintptr_t>(ctx._scene_data._scene));
        add(a._region_count);f(a._height);f(a._thickness);f(a._density_multply);f(a._threshold);vec4(a._params);
        vec3(a._scattering);vec3(a._absorption);
        add(a._coverage_advected);add(a._structure_mask);add(a._structure_slices);
        vec4(a._coverage_world);vec4(a._region_densities);
        for(u32 i=0;i<a._region_count;++i){vec4(a._region_bounds[i]);vec4(a._region_shape[i]);}
        tex(a._coverage.get());tex(a._coverage_paint.get());tex(a._structure.get());
        // A frozen but world-anchored deformation is not a rigid translation under global wind.
        if(CloudShapeAtlas(a))vec3(a._cloud_wind_advection);
        tex(p._shape_noise.get());tex(p._detail_noise.get());
        const auto &c=ctx._scene_data._environment->_clouds;
        f(c._planet_radius_km);f(c._planet_anchor_x_m);f(c._planet_anchor_y_m);f(c._planet_anchor_z_m);
        return k;
    }
    static bool Domain(const CloudsShaderParams&a,const ECS::EnvironmentCloudSettings&c,Vector3f&lo,Vector3f&extent)
    {
        f64 x0=1e20,z0=1e20,x1=-1e20,z1=-1e20,alt0=1e20,alt1=-1e20;
        for(u32 i=0;i<a._region_count;++i)
        {
            const auto b=a._region_bounds[i],s=a._region_shape[i];
            if(!(b.z>0&&b.w>0&&s.y>0))return false;
            x0=std::min(x0,f64(b.x-b.z));x1=std::max(x1,f64(b.x+b.z));
            z0=std::min(z0,f64(b.y-b.w));z1=std::max(z1,f64(b.y+b.w));
            alt0=std::min(alt0,f64(s.x));alt1=std::max(alt1,f64(s.x+s.y));
        }
        const f64 R=f64(c._planet_radius_km)*1000.,ax=c._planet_anchor_x_m,ay=c._planet_anchor_y_m,az=c._planet_anchor_z_m;
        const f64 dx=std::max(std::abs(x0-ax),std::abs(x1-ax)),dz=std::max(std::abs(z0-az),std::abs(z1-az));
        const f64 nearx=std::clamp(ax,x0,x1)-ax,nearz=std::clamp(az,z0,z1)-az;
        if(!(R>0&&alt0>=0&&(R+alt0)*(R+alt0)>dx*dx+dz*dz))return false;
        const f64 y0=ay-R+std::sqrt((R+alt0)*(R+alt0)-dx*dx-dz*dz);
        const f64 y1=ay-R+std::sqrt((R+alt1)*(R+alt1)-nearx*nearx-nearz*nearz);
        lo=Vector3f((f32)x0,(f32)y0,(f32)z0);extent=Vector3f((f32)(x1-x0),(f32)(y1-y0),(f32)(z1-z0));
        return std::isfinite(extent.x+extent.y+extent.z)&&extent.x>1&&extent.y>1&&extent.z>1&&
            extent.x<100000&&extent.y<20000&&extent.z<100000;
    }
    static bool Compatible(const Epoch &e,const Key&key,Vector3f sun,Vector3f wind)
    {
        const float tolerance=.25f*std::min(e.extent.x/kHOX,e.extent.z/kHOZ);
        return e.key==key && Math::DotProduct(e.sun,sun)>.9999619f &&
            Math::Magnitude(wind-e.wind)<tolerance;
    }
    static bool Eligible(const VolumetricCloudsPass&p,const RenderPassContext&ctx)
    {
        const auto *env=ctx._scene_data._environment;const auto &a=p._params;
        if(!env||!env->_clouds._cloud_high_order_transport||a._region_count==0||
            a._region_count>ECS::EnvironmentCloudSettings::kMaxRegions||a._hero_cloud_density||a._params.x>3.5f||CloudShapeDynamicFlow(a))return false;
        const auto &s=a._scattering,&b=a._absorption;
        // This validated transport closure solves monochromatic conservative scattering only.
        return s.x>0&&std::abs(s.x-s.y)<s.x*1e-4f&&std::abs(s.x-s.z)<s.x*1e-4f&&
            std::max({std::abs(b.x),std::abs(b.y),std::abs(b.z)})<s.x*1e-4f;
    }
    Ref<Epoch> Record(VolumetricCloudsPass &owner,RDG::RenderGraph &graph,const RenderPassContext &ctx,
        RDG::RGHandle shape,RDG::RGHandle detail,RDG::RGHandle structure,RDG::RGHandle hero,
        RDG::RGHandle weather,RDG::RGHandle paint)
    {
        if(!Eligible(owner,ctx))
        {
            // Shared state belongs to one rendered scene; cubemap/other scenes must not cancel it.
            if(scene==ctx._scene_data._scene){pending.reset();active.reset();shader_ref.Reset();scene=nullptr;}
            return {};
        }
        const auto sun_raw=ctx._scene_data._mainlight_world_position;
        Vector3f sun(-sun_raw.x,-sun_raw.y,-sun_raw.z);
        const f32 mag=Math::Magnitude(sun);
        if(!std::isfinite(mag)||mag<1e-5f||sun.y<=0)return {};
        sun=sun/mag;
        const auto wind=owner._params._cloud_wind_advection;
        const auto key=MakeKey(owner,ctx);
        if(scene!=ctx._scene_data._scene)
        {
            if(last_frame==ctx._frame._frame_index)return {};
            scene=ctx._scene_data._scene;pending.reset();active.reset();
        }
        if(active && !(active->key==key))active.reset();
        if(active && Math::DotProduct(active->sun,sun)<.99939f)active.reset(); // >2 deg: fall back, don't use stale directional field.
        if(active && Math::Magnitude(wind-active->wind)>std::min(active->extent.x/kHOX,active->extent.z/kHOZ))active.reset();
        if(last_frame==ctx._frame._frame_index)return active;
        last_frame=ctx._frame._frame_index;
        if(pending && !Compatible(*pending,key,sun,wind))pending.reset();
        if(pending && pending->phase==9)
        {
            const i32 check=pending->validated.load(std::memory_order_acquire);
            if(check>0)
            {
                active=pending;
                // Only compact FP16 field textures and snapshot metadata remain after publication.
                active->density.reset();active->major.reset();active->stats.reset();active->nodes.reset();
                active->map.reset();active->counts.reset();active->work.reset();active->cache.reset();
                active->validation.reset();active->topo.reset();pending.reset();
            }
            else if(check<0)pending.reset();
        }
        if(!pending && (!active||!Compatible(*active,key,sun,wind)))
        {
            auto e=MakeRef<Epoch>();e->key=key;e->params=owner._params;e->wind=wind;e->sun=sun;e->start_frame=last_frame;
            if(!Domain(e->params,ctx._scene_data._environment->_clouds,e->lo,e->extent))return active;
            e->sun_u=Cross(std::abs(sun.y)>.999f?Vector3f(0,0,1):Vector3f(0,1,0),sun);
            e->sun_u=e->sun_u/Math::Magnitude(e->sun_u);e->sun_v=Cross(sun,e->sun_u);
            f32 u0=1e20f,u1=-1e20f,v0=1e20f,v1=-1e20f,max_t=-1e20f;
            for(u32 i=0;i<8;++i)
            {
                // Trace in box-local coordinates to avoid precision loss at large world positions.
                const Vector3f p((i&1)?e->extent.x:0,(i&2)?e->extent.y:0,(i&4)?e->extent.z:0);
                f32 u=Math::DotProduct(p,e->sun_u),v=Math::DotProduct(p,e->sun_v),t=Math::DotProduct(p,sun);
                u0=std::min(u0,u);u1=std::max(u1,u);v0=std::min(v0,v);v1=std::max(v1,v);max_t=std::max(max_t,t);
            }
            e->bounds=Vector4f(u0,u1,v0,v1);e->projection=Vector4f(max_t+1,0,0,(u1-u0)*(v1-v0));
            e->density=HOTex(kHODX,kHODY,kHODZ,EALGFormat::kALGFormatR32_FLOAT,"CloudHO_Snapshot");
            e->major=HOTex(kHOMX,kHOMY,kHOMZ,EALGFormat::kALGFormatR32_FLOAT,"CloudHO_Majorant");
            e->stats=HOBuffer(kHOCells,8,"CloudHO_CellStats",true);e->topo=MakeRef<HOTopology>();
            pending=e;
        }
        const auto e=pending;
        if(!e||e->phase==9)return active;
        if(last_frame-e->start_frame>360u){pending.reset();return active;}
        // Enable resources lazily. Persistent field names are unique to their individual allocation.
        if(!shader_ref.IsAssigned())shader_ref=AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/cloud_high_order_transport.alasset");
        const auto shader=shader_ref.Get();
        auto ready=[](const auto &v){return v&&v->IsReady();};
        if(!ready(e->density)||!ready(e->major)||!ready(e->stats))return active;
        if(e->phase==10)
        {
            const auto v=graph.Import(e->validation.get());
            graph.AddPass("CloudHO_ValidationReadback",RDG::PassDesc{},
                [=](RDG::RenderGraphBuilder&b){b.Read(v,EResourceUsage::kCopySrc);},
                [=](RDG::RenderGraph&g,CommandBuffer *cmd,const RenderPassContext&)
                {
                    e->phase=9;
                    cmd->ReadbackBuffer(g.Resolve<GPUBuffer>(v),false,16,[e](const u8 *bytes,u32 size)
                    {
                        u32 flags[4]={1,1,1,1};
                        if(bytes&&size>=sizeof(flags))std::memcpy(flags,bytes,sizeof(flags));
                        e->validated.store((flags[0]|flags[1]|flags[2]|flags[3])?-1:1,std::memory_order_release);
                    });
                });
            return active;
        }
        if(e->phase==0)
        {
            const auto cs=owner._cloud_gen.Get();
            if(!cs)return active;
            const auto k=cs->FindKernel("CloudHODensityBake");
            if(!HOReady(cs,k))return active;
            const auto dh=graph.Import(e->density.get());
            if(!dh.IsValid())return active;
            auto out=MakeRef<RDG::RGHandle>();
            const auto slice=e->slice,count=std::min(kHOSlice,kHODZ-slice);
            graph.AddPass("CloudHO_SnapshotSlice",RDG::PassDesc{RDG::EPassType::kCompute},
                [=](RDG::RenderGraphBuilder &b)
                {
                    std::vector<RDG::RGHandle> seen;
                    for(auto h:{shape,detail,structure,hero,weather,paint})if(h.IsValid()&&std::find(seen.begin(),seen.end(),h)==seen.end()){b.Read(h);seen.push_back(h);}
                    if(slice)b.Read(dh,EResourceUsage::kWriteUAV);
                    *out=b.Write(dh,EResourceUsage::kWriteUAV);
                },
                [=,&owner](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
                {
                    auto *st=g.Resolve<Texture3D>(structure),*hr=g.Resolve<Texture3D>(hero);
                    auto *sh=g.Resolve<Texture3D>(shape),*dt=g.Resolve<Texture3D>(detail);
                    auto *wt=g.Resolve<Texture>(weather),*pt=paint.IsValid()?g.Resolve<Texture>(paint):nullptr;
                    auto *d=g.Resolve<Texture>(*out);if(!sh||!dt||!st||!hr||!wt||!d)return;
                    owner.UpdateShaderParams(e->params,*cs);
                    cs->SetTexture3DFullMipChain(k,"_ShapeNoise",sh);
                    cs->SetTexture3DFullMipChain(k,"_DetailNoise",dt);
                    cs->SetTexture3DFullMipChain(k,"_CloudStructure",st);
                    cs->SetTexture3DFullMipChain(k,"_HeroCloudDensity",hr);
                    cs->SetTexture(k,"_WeatherMap",wt);
                    cs->SetTexture(k,"_CloudCoveragePaint",pt?pt:Texture::s_p_default_white);
                    cs->SetVector("_HOSnapshotLo",Vector4f(e->lo,0));cs->SetVector("_HOSnapshotExtent",Vector4f(e->extent,0));
                    cs->SetVector("_HOSnapshotSlice",Vector4f((f32)slice,(f32)count,0,0));
                    cs->SetTexture(k,"_HOSnapshotOut",d);
                    auto [x,y,z]=cs->CalculateDispatchNum(k,kHODX,kHODY,count);cmd->Dispatch(cs.get(),k,x,y,z);
                    e->slice+=count;if(e->slice==kHODZ)e->phase=1;
                });
            return active;
        }
        if(!shader)return active;
        auto setCommon=[e](ComputeShader &s)
        {
            s.SetVector("_HOLo",Vector4f::kZero);s.SetVector("_HOSz",Vector4f(e->extent,0));
            s.SetVector("_HOSun",Vector4f(e->sun,0));s.SetVector("_HOSunU",Vector4f(e->sun_u,0));s.SetVector("_HOSunV",Vector4f(e->sun_v,0));
            s.SetVector("_HOBounds",e->bounds);s.SetVector("_HOProj",e->projection);
            s.SetVector("_HODim",Vector4f(kHODX,kHODY,kHODZ,0));s.SetVector("_HOMacroDim",Vector4f(kHOMX,kHOMY,kHOMZ,0));
            const u32 n=e->topo&&!e->topo->counts.empty()?e->topo->counts[0]:0;
            s.SetVector("_HOGrid",Vector4f(kHOX,kHOY,kHOZ,(f32)(n*10)));
        };
        if(e->phase==1)
        {
            const auto k=shader->FindKernel("HOStats");if(!HOReady(shader,k))return active;
            auto dh=graph.Import(e->density.get()),st=graph.Import(e->stats.get());auto out=MakeRef<RDG::RGHandle>();
            graph.AddPass("CloudHO_CellStats",RDG::PassDesc{RDG::EPassType::kCompute},
                [=](RDG::RenderGraphBuilder&b){b.Read(dh);*out=b.Write(st,EResourceUsage::kWriteUAV);},
                [=](RDG::RenderGraph&g,CommandBuffer *cmd,const RenderPassContext&)
                {
                    setCommon(*shader);shader->SetTexture(k,"_HODensity",g.Resolve<Texture>(dh));shader->SetBuffer(k,"_HOCellStats",g.Resolve<GPUBuffer>(*out));
                    auto [x,y,z]=shader->CalculateDispatchNum(k,kHOX,kHOY,kHOZ);cmd->Dispatch(shader.get(),k,x,y,z);e->phase=2;
                });
            return active;
        }
        if(e->phase==2)
        {
            const auto k=shader->FindKernel("HOMajor");if(!HOReady(shader,k))return active;
            auto st=graph.Import(e->stats.get()),mh=graph.Import(e->major.get());auto out=MakeRef<RDG::RGHandle>();
            graph.AddPass("CloudHO_Majorant",RDG::PassDesc{RDG::EPassType::kCompute},
                [=](RDG::RenderGraphBuilder&b){b.Read(st);*out=b.Write(mh,EResourceUsage::kWriteUAV);},
                [=](RDG::RenderGraph&g,CommandBuffer *cmd,const RenderPassContext&)
                {
                    setCommon(*shader);shader->SetBuffer(k,"_HOCellStatsIn",g.Resolve<GPUBuffer>(st));shader->SetTexture(k,"_HOMajorOut",g.Resolve<Texture>(*out));
                    auto [x,y,z]=shader->CalculateDispatchNum(k,kHOMX,kHOMY,kHOMZ);cmd->Dispatch(shader.get(),k,x,y,z);e->phase=3;
                });
            return active;
        }
        if(e->phase==3)
        {
            auto st=graph.Import(e->stats.get());const auto topo=e->topo;const auto ext=e->extent;
            graph.AddPass("CloudHO_TopologyReadback",RDG::PassDesc{},
                [=](RDG::RenderGraphBuilder&b){b.Read(st,EResourceUsage::kCopySrc);},
                [=](RDG::RenderGraph&g,CommandBuffer *cmd,const RenderPassContext&)
                {
                    e->phase=4;
                    cmd->ReadbackBuffer(g.Resolve<GPUBuffer>(st),false,kHOCells*8,[topo,ext](const u8 *bytes,u32 size)
                    {
                        if(!bytes||size<kHOCells*8){topo->status.store(-1,std::memory_order_release);return;}
                        std::vector<f32> stats(kHOCells*2);std::memcpy(stats.data(),bytes,kHOCells*8);
                        auto *jobs=JobSystem::TryGet();
                        if(!jobs){topo->status.store(-1,std::memory_order_release);return;}
                        try {jobs->Dispatch([topo,ext,stats=std::move(stats)]()
                        {
                            try{BuildHOTopology(*topo,stats,ext);}catch(...){}
                            if(topo->status.load(std::memory_order_acquire)!=1)topo->status.store(-1,std::memory_order_release);
                        });}catch(...){topo->status.store(-1,std::memory_order_release);}
                    });
                });
            return active;
        }
        if(e->phase==4)
        {
            const i32 status=e->topo->status.load(std::memory_order_acquire);
            if(status<0){pending.reset();return active;}if(status==0)return active;
            const auto &topo=*e->topo;
            if(!e->nodes)
            {
                const u32 n=topo.counts[0],total=(u32)topo.nodes.size();
                e->nodes=HOBuffer(total,sizeof(HONode),"CloudHO_Nodes",false);e->map=HOBuffer(kHOCells,4,"CloudHO_Map",false);
                e->counts=HOBuffer(n*10+4,4,"CloudHO_Counts",true);e->work=HOBuffer(3*total+4*n+8,4,"CloudHO_Work",true);
                e->cache=HOBuffer(n*13,4,"CloudHO_Cache",true);e->validation=HOBuffer(4,4,"CloudHO_Validate",true);
                if(!e->nodes||!e->map||!e->counts||!e->work||!e->cache||!e->validation){pending.reset();return active;}
                e->nodes->SetPersistentData(reinterpret_cast<const u8*>(topo.nodes.data()),total*sizeof(HONode));
                e->map->SetPersistentData(reinterpret_cast<const u8*>(topo.map.data()),kHOCells*4);
                const u32 zero[4]{};e->validation->SetPersistentData(reinterpret_cast<const u8*>(zero),sizeof(zero));
                for(auto &tex:e->fields)tex=HOTex(kHOX,kHOY,kHOZ,EALGFormat::kALGFormatR16G16B16A16_FLOAT,"CloudHO_Field");
            }
            if(!ready(e->nodes)||!ready(e->map)||!ready(e->counts)||!ready(e->work)||!ready(e->cache)||!ready(e->validation))return active;
            for(auto &v:e->fields)if(!ready(v))return active;
            e->phase=5;
        }
        // Fixed kernel sequence is recorded as one RDG pass per scheduled stage; all UAV
        // dependencies inside a V-cycle are explicit barriers, never simultaneous SRV/UAV bindings.
        const char *names[]={"HOClear","Photons","Init","Prepare","Smooth","Restrict","Prolong","Leaf","Dot","UpdateP","Mat","UpdateXR","Pack","DensePack","HOVerify"};
        std::array<ComputeShaderKernelId,15> kernels;
        for(u32 i=0;i<kernels.size();++i){kernels[i]=shader->FindKernel(names[i]);if(!HOReady(shader,kernels[i]))return active;}
        const auto nh=graph.Import(e->nodes.get()),maph=graph.Import(e->map.get()),dh=graph.Import(e->density.get()),mh=graph.Import(e->major.get());
        auto ch=graph.Import(e->counts.get()),wh=graph.Import(e->work.get()),cah=graph.Import(e->cache.get()),vh=graph.Import(e->validation.get());
        std::array<RDG::RGHandle,4> fh;for(u32 i=0;i<4;++i)fh[i]=graph.Import(e->fields[i].get());
        struct Out {RDG::RGHandle counts,work,cache,validation;std::array<RDG::RGHandle,4> fields;};
        auto out=MakeRef<Out>();const u32 phase=e->phase;
        const char *pass=phase==5?"CloudHO_Clear":phase==6?"CloudHO_PhotonBatch":phase==7?"CloudHO_VCycle":"CloudHO_Pack";
        graph.AddPass(pass,RDG::PassDesc{RDG::EPassType::kCompute},
            [=](RDG::RenderGraphBuilder&b)
            {
                if(phase==5){out->counts=b.Write(ch,EResourceUsage::kWriteUAV);return;}
                b.Read(nh);b.Read(maph);
                if(phase==6){b.Read(dh);b.Read(mh);b.Read(ch,EResourceUsage::kWriteUAV);out->counts=b.Write(ch,EResourceUsage::kWriteUAV);return;}
                b.Read(ch,EResourceUsage::kWriteUAV);out->counts=b.Write(ch,EResourceUsage::kWriteUAV);
                b.Read(wh,EResourceUsage::kWriteUAV);out->work=b.Write(wh,EResourceUsage::kWriteUAV);
                if(phase==8)
                {
                    out->cache=b.Write(cah,EResourceUsage::kWriteUAV);out->validation=b.Write(vh,EResourceUsage::kWriteUAV);
                    for(u32 i=0;i<4;++i)out->fields[i]=b.Write(fh[i],EResourceUsage::kWriteUAV);
                }
            },
            [=](RDG::RenderGraph&g,CommandBuffer *cmd,const RenderPassContext&)
            {
                setCommon(*shader);
                const auto &topo=*e->topo;const u32 n=topo.counts[0],total=(u32)topo.nodes.size();
                auto *cnt=g.Resolve<GPUBuffer>(out->counts);
                auto *work=phase>=7?g.Resolve<GPUBuffer>(out->work):nullptr;
                auto *cache=phase==8?g.Resolve<GPUBuffer>(out->cache):nullptr;
                auto *verify=phase==8?g.Resolve<GPUBuffer>(out->validation):nullptr;
                auto run=[&](u32 id,Vector4f p,Vector4f q,u32 x,u32 y=1,u32 z=1)
                {
                    auto k=kernels[id];
                    shader->SetVector("_HOP",p);shader->SetVector("_HOQ",q);
                    if(id==0||id==1||id==2||id==12||id==14)shader->SetBuffer(k,"_HOCounts",cnt);
                    if(id==1){shader->SetTexture(k,"_HODensity",g.Resolve<Texture>(dh));shader->SetTexture(k,"_HOMajor",g.Resolve<Texture>(mh));}
                    if(id==1||id==13)shader->SetBuffer(k,"_HOMap",g.Resolve<GPUBuffer>(maph));
                    if(id==4||id==5||id==6||id==7||id==8||id==10||id==12||id==13||id==14)shader->SetBuffer(k,"_HONodes",g.Resolve<GPUBuffer>(nh));
                    if(id>=2&&id<=12)shader->SetBuffer(k,"_HOWork",work);
                    if(id==12||id==13||id==14)shader->SetBuffer(k,"_HOCache",cache);
                    if(id==14)shader->SetBuffer(k,"_HOValidation",verify);
                    if(id==13){const char* slots[]={"_HOTexA","_HOTexB","_HOTexC","_HOTexD"};for(u32 j=0;j<4;++j)shader->SetTexture(k,slots[j],g.Resolve<Texture>(out->fields[j]));}
                    const u32 tx=id==13?4:id==7?32:id==8?256:64,ty=id==13?4:1,tz=ty;cmd->Dispatch(shader.get(),k,(u16)((x+tx-1)/tx),(u16)((y+ty-1)/ty),(u16)((z+tz-1)/tz));
                    if(work)cmd->UavBarrier(work);if(cache)cmd->UavBarrier(cache);
                };
                auto op=[&](u32 id,u32 level=0,u32 mode=0,f32 v=0,u32 threads=0)
                {run(id,Vector4f((f32)topo.offsets[level],(f32)topo.counts[level],(f32)total,(f32)n),Vector4f((f32)mode,v,0,0),threads?threads:topo.counts[level]);};
                if(phase==5){run(0,Vector4f(0,(f32)(10*n+4),0,0),Vector4f::kZero,10*n+4);e->phase=6;return;}
                if(phase==6)
                {
                    run(1,Vector4f((f32)e->photons,kHOPhotonBatch,kHOPhotons,8),Vector4f(0,311,0,0),kHOPhotonBatch);
                    e->photons+=kHOPhotonBatch;if(e->photons>=kHOPhotons)e->phase=7;return;
                }
                if(phase==7)
                {
                    if(e->cycles==0)op(2,0,0,kHOPhotons);
                    op(3);
                    for(u32 l=0;l+1<topo.counts.size();++l){op(4,l,0);op(4,l,1);op(5,l+1);}
                    op(7,(u32)topo.counts.size()-1,0,0,32);
                    for(i32 l=(i32)topo.counts.size()-2;l>=0;--l){op(6,l);op(4,l,0);op(4,l,1);}
                    op(8,0,0,0,256);op(9);op(10);op(8,0,1,0,256);op(11);
                    if(++e->cycles==kHOCycles)e->phase=8;return;
                }
                op(12,0,0,kHOPhotons);
                run(13,Vector4f(0,(f32)n,(f32)total,(f32)n),Vector4f(0,topo.max_sigma,0,0),kHOX,kHOY,kHOZ);
                op(14,0,0,topo.max_sigma);
                e->phase=10;
            });
        return active;
    }
};

