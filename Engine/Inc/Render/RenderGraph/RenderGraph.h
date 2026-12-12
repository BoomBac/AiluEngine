#pragma once
#ifndef __RENDER_GRAPH__
#define __RENDER_GRAPH__

#include "Render/Buffer.h"
#include "Render/ResourcePool.h"
#include "Render/Texture.h"
#include "Render/RenderGraph/RelativeExtent.h"
#include "RenderGraphFwd.h"
#include "RenderGraphSnapshot.h"

#include <algorithm>
#include <variant>

namespace Ailu::Render
{
    struct RenderPassContext;
    class Material;
}

namespace std
{
    template<>
    struct hash<Ailu::Render::RDG::RGHandle>
    {
        std::size_t operator()(const Ailu::Render::RDG::RGHandle &handle) const
        {
            return handle._id ^ handle._version;
        }
    };
}// namespace std

namespace Ailu::Render
{
    class CommandBuffer;
}

namespace Ailu::Render::RDG
{
    struct ResourceAccess
    {
        EResourceUsage _usage = EResourceUsage::kNone;
        ELoadStoreAction _load = ELoadStoreAction::kLoad;
        ELoadStoreAction _store = ELoadStoreAction::kStore;
        ClearValue _clear_value = ClearValue::Color(0.0f, 0.0f, 0.0f, 0.0f);
        u32 _mip_level = 0u;
        u32 _mip_count = 1u;
        u32 _array_slice = 0u;
        u32 _array_slice_count = 1u;
        bool _all_sub_resources = true;

        static ResourceAccess All(EResourceUsage usage)
        {
            ResourceAccess access;
            access._usage = usage;
            return access;
        }

        static ResourceAccess MipRange(EResourceUsage usage, u32 mip_level, u32 mip_count, u32 array_slice = 0u, u32 array_slice_count = 1u)
        {
            ResourceAccess access;
            access._usage = usage;
            access._mip_level = mip_level;
            access._mip_count = mip_count;
            access._array_slice = array_slice;
            access._array_slice_count = array_slice_count;
            access._all_sub_resources = false;
            return access;
        }

        bool isWrite() const
        {
            return static_cast<uint32_t>(_usage & (EResourceUsage::kWriteUAV |
                                                   EResourceUsage::kWriteRTV | EResourceUsage::kDSV |
                                                   EResourceUsage::kCopyDst |
                                                   EResourceUsage::kAccelStructWrite)) != 0;
        }

        bool isRead() const
        {
            return static_cast<uint32_t>(_usage & (EResourceUsage::kReadSRV |
                                                   EResourceUsage::kCopySrc | EResourceUsage::kIndirectArgument |
                                                   EResourceUsage::kAccelStructRead |
                                                   EResourceUsage::kVertexBuffer)) != 0;
        }
    };

    inline RenderGraphAccessSnapshot::RenderGraphAccessSnapshot(const ResourceAccess &access)
        : _usage(access._usage), _load(access._load), _store(access._store), _mip_level(access._mip_level), _mip_count(access._mip_count),
          _array_slice(access._array_slice), _array_slice_count(access._array_slice_count), _all_sub_resources(access._all_sub_resources)
    {
    }

    struct ResourceAccessRecord
    {
        RGHandle _handle;
        ResourceAccess _access;
    };

    class RenderGraphBuilder;
    class RenderGraph;
    class RenderPass;

    struct RGGlobalTextureBinding
    {
        RGHandle _handle{};
        RenderPass *_producer = nullptr;
    };

    using SetupFunction = std::function<void(RenderGraphBuilder &builder)>;
    using ExecuteFunction = std::function<void(RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)>;

    struct CompiledResourceUsage
    {
        RGHandle _handle{};
        EResourceState _required_state = EResourceState::kCommon;
        u32 _sub_resource = kTotalSubRes;
    };
    struct CompiledRenderPass
    {
        RenderPass *_pass = nullptr;
        Vector<CompiledResourceUsage> _resource_usages;
        Vector<CompiledResourceUsage> _final_resource_usages;
        u32 _submission_index = 0u;
        bool _allow_parallel_recording = true;
    };

    struct RenderGraphCompileStats
    {
        u32 _pass_count = 0u;
        u32 _compiled_pass_count = 0u;
        u32 _resource_count = 0u;
        u32 _resource_version_count = 0u;
        u32 _dependency_edge_count = 0u;
        u32 _usage_count = 0u;
    };

    class AILU_API RenderPass
    {
    public:
        friend class RenderGraph;
        static void Reset(RenderPass *pass)
        {
            if (pass)
            {
                pass->_input_handles.clear();
                pass->_output_handles.clear();
                pass->_input_access_records.clear();
                pass->_output_access_records.clear();
                pass->_callback = nullptr;
                pass->_name = "noname";
                pass->_is_debugger_internal = false;
                pass->_compile_index = ~0u;
            }
        }
        RenderPass() : RenderPass("noname") {};
        RenderPass(const String &name, EPassType type = EPassType::kGraphics) : _name(name), _type(type) {};
        void Read(RGHandle handle)
        {
            if (std::find(_input_handles.begin(), _input_handles.end(), handle) == _input_handles.end())
            {
                _input_handles.push_back(handle);
            }
        }
        void Write(RGHandle handle)
        {
            if (std::find(_output_handles.begin(), _output_handles.end(), handle) == _output_handles.end())
            {
                _output_handles.push_back(handle);
            }
        }
        void SetCallback(ExecuteFunction callback)
        {
            _callback = std::move(callback);
        }
        void Execute(RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            if (_callback)
            {
                _callback(graph, cmd, data);
            }
        }
        //private:
        String _name;
        EPassType _type;
        bool _is_debugger_internal = false;
        u32 _compile_index = ~0u;
        Vector<RGHandle> _input_handles; // 输入资源句柄
        Vector<RGHandle> _output_handles;// 输出资源句柄
        Vector<ResourceAccessRecord> _input_access_records;
        Vector<ResourceAccessRecord> _output_access_records;
        ExecuteFunction _callback;
    };

    class AILU_API RenderGraph
    {
        friend class RenderGraphBuilder;
    public:
        RenderGraph();
        ~RenderGraph();
        /// <summary>
        /// 只能在setup阶段调用
        /// </summary>
        /// <param name="desc"></param>
        /// <param name="name"></param>
        /// <returns></returns>
        RGHandle CreateResource(const TextureDesc &desc, const String &name);
        RGHandle CreateResource(TextureDesc desc, const RelativeExtentDesc &relative, u32 viewport_width, u32 viewport_height, const String &name);
        RGHandle CreateResource(const BufferDesc &desc, const String &name);
        RGHandle CreateResource(const TextureCreateDesc &desc, const String &name);
        RGHandle CreateResource(const BufferCreateDesc &desc, const String &name);
        // Import borrows the wrapper through graph recording. The existing command/registry protocol retains native resources through their fence.
        RGHandle Import(GpuResource *external);
        // Returns a borrowed physical resource. A transient keeps its graph-owned pool lease until EndFrame; this never transfers ownership.
        GpuResource *Export(RGHandle handle);

        RGHandle GetTexture(const String &name);
        RGHandle GetBuffer(const String &name);
        String GetResourceName(RGHandle handle) const;
        // Stable logical role label for this graph only; never renames the physical Texture or weakens access identity checks.
        void SetResourceDebugName(RGHandle handle, StringView name);
        TextureCreateDesc GetTextureCreateDesc(RGHandle handle) const;
        bool GetPhysicalTextureDesc(RGHandle handle, RHI::TextureDesc &out_desc) const;
        void SetTextureDebugSemantic(RGHandle handle, EVolumeTextureAlphaInterpretation meaning);
        EVolumeTextureAlphaInterpretation GetTextureDebugSemantic(RGHandle handle) const;
        bool GetUniqueTextureHandle(StringView name, RGHandle &out_handle) const;
        bool GetPassAccessTextureHandle(u32 pass_record_index, StringView pass_name, u32 access_index,
                                        bool is_output, StringView resource_name, RGHandle &out_handle) const;
        bool AddBoundaryPreviewPass(u32 pass_record_index, StringView pass_name, u32 access_index, bool is_output,
                                    StringView resource_name, RenderTexture *preview_target, Ref<Material> blit_material,
                                    u16 source_view_index, u16 blit_pass_index, u32 mip_level, u32 array_slice,
                                    std::function<bool()> request_is_current);
        u32 GetPassNameOrdinal(const CompiledRenderPass &compiled_pass) const;
        bool AddBoundaryTextureObserver(u32 pass_record_index, StringView pass_name, u32 access_index, bool is_output,
            StringView resource_name, u32 mip_level, Ref<RenderTexture> color, Ref<RenderTexture> depth,
            std::function<void(Texture *, CommandBuffer *)> draw, std::function<bool()> request_is_current);
        u32 GetPassRecordIndex(const CompiledRenderPass &compiled_pass) const;

        // 添加一个渲染Pass
        void AddPass(const String &name, PassDesc desc, SetupFunction setup_func, ExecuteFunction executor);

        // 编译RenderGraph，解析资源依赖关系
        bool Compile();

        // Make the compute output a declared consumer of all graphics passes.
        void AddVertexBufferReads(const Vector<RGHandle> &handles);

        const RenderGraphCompileStats &GetCompileStats() const { return _compile_stats; }

        void EndFrame();

        // 执行RenderGraph
        // True means all CPU commands were queued; GPU completion is separately fence/readback driven.
        bool Execute(GraphicsContext &context, const RenderPassContext &data);

        // Returns a value snapshot published during Execute; callers never traverse the live graph.
        Vector<RenderGraphDebugSnapshot> GetDebugSnapshots() const;
        // Opt-in value-only diagnostics. Call while recording is idle; returns empty before successful compilation.
        Vector<RenderGraphResourceSnapshot> GetCompiledResourceSnapshots() const;
        void SetDebugEnabled(bool enabled) { _debug_enabled.store(enabled, std::memory_order_relaxed); }
        bool IsDebugEnabled() const { return _debug_enabled.load(std::memory_order_relaxed); }
        void SetLifetimeDebugEnabled(bool enabled) { _lifetime_debug_enabled.store(enabled, std::memory_order_relaxed); }

        template<typename T>
        T *Resolve(RGHandle handle)
        {
            if (auto node = GetResourceNode(handle); node != nullptr)
            {
                return dynamic_cast<T *>(node->GetResource());
            }
            return nullptr;
        }

        // Every GPU access to a RenderGraph resource must be covered by the current pass declaration.  Persistent
        // shader-global registries must not retain RenderGraph resources across passes, cameras, or graph executions.
        bool ContainsResource(const GpuResource *resource) const;

        // Persistent Shader/ComputeShader global registries may only reference non-RG resources.  This guard is
        // called from their setters while a RenderGraph pass callback is being recorded.
        static bool ValidatePersistentGlobalResource(const GpuResource *resource, StringView api_name);

    public:
        Vector<RenderPass> _debug_passes;
        bool _is_debug = false;

    private:
        struct BoundaryTextureObserver
        {
            u32 _pass_record_index;
            RGHandle _source;
            u32 _mip_level;
            bool _is_output;
            Ref<RenderTexture> _color, _depth;
            std::function<void(Texture *, CommandBuffer *)> _draw;
            std::function<bool()> _request_is_current;
        };
        void RecordBoundaryTextureObservers(GraphicsContext &context, const CompiledRenderPass &pass, bool is_output);
        Vector<BoundaryTextureObserver> _boundary_texture_observers;
        struct ResourceNode;
        RGHandle *FindHandlePtr(RGHandle handle);
        void ResetResourceNodeVersions(ResourceNode &node);
        void ReleaseTransientResource(ResourceNode &node);
        void CreatePhysicalResources(RGHandle handle);
        Texture *CreatePhysicsTexture(RGHandle handle);
        GPUBuffer *CreatePhysicsBuffer(RGHandle handle);
        bool PrepareResources();
        bool CompileResourceUsages();
        bool ValidateResourceAccesses();
        bool PublishGlobalTexture(ShaderPropertyId property_id, RGHandle handle, RenderPass *producer);
        RGHandle ReadGlobalTexture(ShaderPropertyId property_id) const;

        ResourceNode *GetResourceNode(RGHandle handle)
        {
            if (auto iter = _external_resources.find(handle._id); iter != _external_resources.end())
                return &iter->second;
            if (auto iter = _transient_resources.find(handle._id); iter != _transient_resources.end())
                return &iter->second;
            return nullptr;
        }
        //export to a .dot file for graphviz
        void ExportToFile(const WString &filename);
        void ExportTimelineToFile(const WString &filename);
    private:
    private:
        using PassPool = TResourcePool<RenderPass>;
        using TexturePool = THashableResourcePool<TexturePoolKey, Texture, TexturePoolKeyHash, TexturePoolKeyEqual>;
        using BufferPool = THashableResourcePool<BufferCreateDesc, GPUBuffer, BufferCreateDescHash, BufferCreateDescEqual>;
        struct ResourceVersion
        {
            RGHandle _handle;
            RenderPass* _producer = nullptr;
            Vector<RenderPass*> _consumers;
            i32 _first_use = -1;
            i32 _last_use = -1;
        };
        struct ResourceNode
        {
        public:
            ResourceNode() {}
            ResourceNode(StringView name) : _name(name), _extern_raw_res(nullptr), _flag(0u) {};
            ResourceNode(const TextureCreateDesc &desc, StringView name) : _name(name), _creation(desc), _flag(0u)
            {
                _is_transient = true;
                _is_tex = true;
                const auto &physical = desc._key._resource;
                _is_render_output = RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment);
                _is_external = false;
                _mip_count = physical._mip_levels;
                _array_slice_count = physical._array_layers;
                _is_depth_resource = RHI::HasAnyFlags(RHI::GetFormatInfo(physical._format)._aspects, RHI::EFormatAspect::kDepth);
            };
            ResourceNode(const BufferCreateDesc &desc, StringView name) : _name(name), _creation(desc), _flag(0u)
            {
                _is_transient = true;
                _is_tex = false;
                _is_render_output = false;
                _is_external = false;
                _mip_count = 1u;
                _array_slice_count = 1u;
                _is_depth_resource = false;
            };
            GpuResource* GetResource() const
            {
                if (_is_external)
                    return _extern_raw_res;
                if (_is_tex)
                    return _pool_tex_handle._res;
                else
                    return _pool_buffer_handle._res;
            }
            String _name;
            std::variant<TextureCreateDesc, BufferCreateDesc> _creation;
            TextureCreateDesc &TextureRequest() { return std::get<TextureCreateDesc>(_creation); }
            const TextureCreateDesc &TextureRequest() const { return std::get<TextureCreateDesc>(_creation); }
            BufferCreateDesc &BufferRequest() { return std::get<BufferCreateDesc>(_creation); }
            const BufferCreateDesc &BufferRequest() const { return std::get<BufferCreateDesc>(_creation); }
            union
            {
                TexturePool::PoolResourceHandle _pool_tex_handle;
                BufferPool::PoolResourceHandle _pool_buffer_handle;
                GpuResource * _extern_raw_res;
            };
            i16 _first_write = -1;
            i16 _last_read = -1;
            union
            {
                struct
                {
                    u32 _is_tex : 1;
                    u32 _is_valid : 1;
                    u32 _is_render_output : 1;
                    u32 _is_transient : 1;
                    u32 _is_external : 1;
                };
                u32 _flag = 0u;
            };
            bool _is_allocated = false;//是否创建了物理资源
            bool _is_exported = false;
            RGHandle *_handle_ptr = nullptr;
            u32 _mip_count = 1u;
            u32 _array_slice_count = 1u;
            bool _is_depth_resource = false;
            EVolumeTextureAlphaInterpretation _volume_alpha_interpretation = EVolumeTextureAlphaInterpretation::kUnspecified;
            static constexpr u32 kInvalidCompileIndex = ~0u;
            u32 _compile_index = kInvalidCompileIndex;
            Vector<ResourceVersion> _versions;
        };
        inline static std::atomic<u32> s_next_handle_id = 1u;
        std::mutex _mutex;
        mutable std::mutex _debug_snapshot_mutex;
        Vector<RenderGraphDebugSnapshot> _debug_snapshots;
        Vector<RenderPass *> _passes;
        Vector<RenderPass *> _sorted_passes;
        Vector<CompiledRenderPass> _compiled_passes;
        //存储所有临时资源，重新编译前清空，setup阶段就分配的句柄，execute阶段直接根据句柄创建或者获取物理资源
        HashMap<String, RGHandle> _transient_tex_handles;
        HashMap<String, RGHandle> _transient_buffer_handles;
        HashMap<u32, ResourceNode> _transient_resources;
        // External resources are identified by their physical resource pointer for this graph recording.
        HashMap<GpuResource *, RGHandle> _imported_resource_handles;
        HashMap<u32, ResourceNode> _external_resources;
        // Current-graph globals keep handles only.  Persistent Shader/ComputeShader globals must never retain RG resources.
        HashMap<ShaderPropertyId, RGGlobalTextureBinding> _global_textures;
        PassPool _pass_pool{64u};
        RenderGraphCompileStats _compile_stats;
        bool _is_compiled = false;
        std::atomic<bool> _debug_enabled{true};
        std::atomic<bool> _lifetime_debug_enabled{false};

    };

    class AILU_API RenderGraphBuilder
    {
    public:
        RenderGraphBuilder(RenderGraph &graph, RenderPass &pass) : _graph(&graph), _pass(&pass) {};
        void Read(RGHandle handle,ResourceAccess accessor)
        {
            if (auto node = _graph->GetResourceNode(handle); node != nullptr)
            {
                if (handle._version >= node->_versions.size())
                {
                    LOG_ERROR("RenderGraphBuilder::Read: invalid version!");
                    return;
                }

                auto& ver = node->_versions[handle._version];
                ver._consumers.push_back(_pass);

                _pass->Read(handle);
                _pass->_input_access_records.push_back({handle, accessor});
                return;
            }
            LOG_ERROR("RenderGraphBuilder::Read: Attempted to read from a resource that does not exist in the graph.");
        }

        [[nodiscard]] RGHandle Write(RGHandle handle, ResourceAccess accessor)
        {
            if (auto node = _graph->GetResourceNode(handle); node != nullptr)
            {
                u32 new_version = ++node->_handle_ptr->_version;
                RGHandle new_handle = *node->_handle_ptr;
                node->_versions.emplace_back();
                auto& ver = node->_versions.back();
                ver._handle = new_handle;
                ver._producer = _pass;
                _pass->Write(new_handle);
                _pass->_output_access_records.push_back({new_handle, accessor});
                return new_handle;
            }
            LOG_ERROR("RenderGraphBuilder::Write: Attempted to write to a resource that does not exist in the graph.");
            return RGHandle(0u);
        }

        // Adds a write-after-write dependency without declaring a GPU read access.
        [[nodiscard]] RGHandle WriteAfter(RGHandle handle, ResourceAccess accessor)
        {
            if (auto node = _graph->GetResourceNode(handle); node != nullptr)
            {
                if (handle._version >= node->_versions.size())
                {
                    LOG_ERROR("RenderGraphBuilder::WriteAfter: invalid version!");
                    return RGHandle(0u);
                }

                node->_versions[handle._version]._consumers.push_back(_pass);
                return Write(handle, accessor);
            }
            LOG_ERROR("RenderGraphBuilder::WriteAfter: Attempted to write to a resource that does not exist in the graph.");
            return RGHandle(0u);
        }

        void Read(RGHandle handle,EResourceUsage usage = EResourceUsage::kReadSRV)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            Read(handle, accessor);
        }

        void ReadRange(RGHandle handle, EResourceUsage usage, u32 mip_level, u32 mip_count, u32 array_slice = 0u, u32 array_slice_count = 1u)
        {
            Read(handle, ResourceAccess::MipRange(usage, mip_level, mip_count, array_slice, array_slice_count));
        }

        [[nodiscard]] RGHandle Write(RGHandle handle, EResourceUsage usage = EResourceUsage::kWriteRTV)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            return Write(handle, accessor);
        }

        [[nodiscard]] RGHandle WriteAfter(RGHandle handle, EResourceUsage usage = EResourceUsage::kWriteRTV)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            return WriteAfter(handle, accessor);
        }

        [[nodiscard]] RGHandle WriteRange(RGHandle handle, EResourceUsage usage, u32 mip_level, u32 mip_count,
                                          u32 array_slice = 0u, u32 array_slice_count = 1u)
        {
            return Write(handle, ResourceAccess::MipRange(usage, mip_level, mip_count, array_slice, array_slice_count));
        }

        RGHandle GetTexture(const String &name)
        {
            return _graph->GetTexture(name);
        }
        RGHandle GetBuffer(const String &name)
        {
            return _graph->GetBuffer(name);
        }

        RGHandle Import(GpuResource *res)
        {
            return _graph->Import(res);
        }
        void SetCallback(ExecuteFunction callback)
        {
            _pass->SetCallback(std::move(callback));
        }
        RGHandle AllocTexture(const TextureDesc &desc, const String &name)
        {
            return _graph->CreateResource(desc, name);
        }
        RGHandle AllocBuffer(const BufferDesc &desc, const String &name)
        {
            return _graph->CreateResource(desc, name);
        }
        RGHandle AllocTexture(const TextureCreateDesc &desc, const String &name) { return _graph->CreateResource(desc, name); }
        RGHandle AllocBuffer(const BufferCreateDesc &desc, const String &name) { return _graph->CreateResource(desc, name); }

        void SetGlobalTextureAfterPass(ShaderPropertyId property_id, RGHandle handle)
        {
            _graph->PublishGlobalTexture(property_id, handle, _pass);
        }

        RGHandle ReadGlobalTexture(ShaderPropertyId property_id, EResourceUsage usage = EResourceUsage::kReadSRV)
        {
            const RGHandle handle = _graph->ReadGlobalTexture(property_id);
            if (!handle.IsValid())
            {
                LOG_ERROR("RenderGraphBuilder::ReadGlobalTexture: global texture property={} is not available", property_id);
                return {};
            }
            Read(handle, usage);
            return handle;
        }

    private:
        RenderGraph *_graph;
        RenderPass *_pass;
    };
}// namespace Ailu::Render::RDG

#endif// __RENDER_GRAPH__
