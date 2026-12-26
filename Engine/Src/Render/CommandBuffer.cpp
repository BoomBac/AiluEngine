#include "Render/Shader.h"
#include "Framework/Common/Log.h"
#include "Render/RenderFrameContext.h"
#include "Render/Mesh.h"
#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#include "Render/GpuResourceRegistry.h"
#include "Render/RenderTexturePool.h"
#include "pch.h"
#include "Render/RenderDefaults.h"
#include "Framework/Common/EngineRuntime.h"

#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/Allocator.hpp"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Render/CommandBuffer.h"
#include "Render/ShaderInterop.h"
#include "Render/Buffer.h"
#include <algorithm>
#include <optional>
#include <limits>
#include <cstdlib>
#include <string_view>
#include <stdexcept>
#include "Render/GfxCommand.h"
#include "Render/Material.h"
#include "Render/GraphicsContext.h"
#include "Render/Renderer.h"
#include <atomic>
#include <array>
#include <Framework/Common/Application.h>
#include <Framework/Common/AssetSystem.h>
#include <Render/GraphicsPipelineStateObject.h>
#include "Render/RendererAPI.h"
#include "Framework/Common/Profiler.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/FrameResource.h"
#include "Render/FrameAllocator.h"
#include "Render/RenderingStates.h"
#include "Animation/SkinningSystem.h"

#include "Render/RayTracing/RayTracingScene.h"
#include "Render/RayTracing/RayTracingGeometry.h"
#include "Render/RayTracing/RayTracingShader.h"

namespace Ailu::Render
{
    namespace
    {
        struct UnsubmittedCommandDeleter
        {
            void operator()(GfxCommand *command) const { CommandPool::Get().DeAlloc(command); }
        };
        using UnsubmittedCommand = std::unique_ptr<GfxCommand, UnsubmittedCommandDeleter>;

        GpuResourceHandle GetResourceHandle(const GpuResource *resource)
        {
            return resource != nullptr ? resource->Handle() : GpuResourceHandle{};
        }

        BufferHandle GetBufferHandle(const GpuResource *resource)
        {
            return resource != nullptr ? resource->TypedHandle<BufferTag>() : BufferHandle{};
        }

        class FlatPointerSet
        {
        public:
            bool Contains(const GpuResource *ptr) const noexcept
            {
                if (ptr == nullptr || _size == 0u)
                    return false;
                const size_t mask = _slots.size() - 1u;
                size_t idx = HashPtr(ptr) & mask;
                while (true)
                {
                    const GpuResource *entry = _slots[idx];
                    if (entry == ptr)
                        return true;
                    if (entry == nullptr)
                        return false;
                    idx = (idx + 1u) & mask;
                }
            }

            bool Insert(const GpuResource *ptr)
            {
                AL_ASSERT(ptr != nullptr);
                if (_slots.empty())
                    Rehash(64u);
                else if ((_size + 1u) * 100u > _slots.size() * 65u)
                    Rehash(_slots.size() * 2u);
                const size_t mask = _slots.size() - 1u;
                size_t idx = HashPtr(ptr) & mask;
                while (true)
                {
                    const GpuResource *entry = _slots[idx];
                    if (entry == ptr)
                        return false;
                    if (entry == nullptr)
                    {
                        _slots[idx] = ptr;
                        ++_size;
                        return true;
                    }
                    idx = (idx + 1u) & mask;
                }
            }

            void Clear() noexcept
            {
                if (_size != 0u)
                {
                    std::fill(_slots.begin(), _slots.end(), nullptr);
                    _size = 0u;
                }
            }

        private:
            static size_t HashPtr(const GpuResource *ptr) noexcept
            {
                const u64 x = (reinterpret_cast<uintptr_t>(ptr) >> 4u) * 0x9E3779B97F4A7C15ull;
                return static_cast<size_t>(x ^ (x >> 32u));
            }

            void Rehash(size_t new_capacity)
            {
                Vector<const GpuResource *> new_slots(new_capacity, nullptr);
                const size_t mask = new_capacity - 1u;
                for (const GpuResource *entry : _slots)
                {
                    if (entry == nullptr)
                        continue;
                    size_t idx = HashPtr(entry) & mask;
                    while (new_slots[idx] != nullptr)
                        idx = (idx + 1u) & mask;
                    new_slots[idx] = entry;
                }
                _slots = std::move(new_slots);
            }

            Vector<const GpuResource *> _slots;
            size_t _size = 0u;
        };

        class GeometryBindingCache
        {
            template<typename snapshot_t>
            struct Entry
            {
                BufferHandle _handle{};
                u64 _revision = 0u;
                u64 _epoch = 0u;
                const Ref<const snapshot_t> *_owner = nullptr;
            };
            static constexpr u32 kEntryCount = 256u;
            std::array<Entry<VertexBufferBindingSnapshot>, kEntryCount> _vertices{};
            std::array<Entry<IndexBufferBindingSnapshot>, kEntryCount> _indices{};
            u64 _epoch = 1u;

            static u32 Slot(BufferHandle handle) { return (handle._index * 0x9e3779b9u) >> 24u; }

            template<typename source_t, typename snapshot_t>
            Ref<const snapshot_t> Capture(source_t *buffer, BufferHandle handle, const std::array<Entry<snapshot_t>, kEntryCount> &entries)
            {
                const u64 revision = buffer->BindingSnapshotCacheRevision();
                const auto &entry = entries[Slot(handle)];
                if (revision != 0u && entry._epoch == _epoch && entry._handle == handle && entry._revision == revision)
                    return *entry._owner;
                return buffer->CaptureBindingSnapshot();
            }

            template<typename snapshot_t>
            void Commit(std::array<Entry<snapshot_t>, kEntryCount> &entries, BufferHandle handle, const Ref<const snapshot_t> &owner) noexcept
            {
                if (owner && owner->_cache_revision != 0u)
                    entries[Slot(handle)] = {handle, owner->_cache_revision, _epoch, &owner};
            }

        public:
            void Invalidate() noexcept
            {
                if (++_epoch == 0u)
                {
                    _vertices = {};
                    _indices = {};
                    _epoch = 1u;
                }
            }

            Ref<const VertexBufferBindingSnapshot> Capture(VertexBuffer *buffer, BufferHandle handle) { return Capture(buffer, handle, _vertices); }
            Ref<const IndexBufferBindingSnapshot> Capture(IndexBuffer *buffer, BufferHandle handle) { return Capture(buffer, handle, _indices); }
            void Commit(const CommandDraw &command) noexcept
            {
                // Borrow only a committed packet's Ref. Adding an owning cache reader would change SetData exclusivity/COW.
                Commit(_vertices, command._vb, command._vertex_bindings);
                Commit(_indices, command._ib, command._index_bindings);
            }
        };
    }

    static CommandBufferPool *s_pCommandBufferPool = nullptr;
    static RHICommandBufferPool *s_pRHICommandBufferPool = nullptr;
    //-----------------------------------------------------
#pragma region CommandBufferPool
    void CommandBufferPool::Init()
    {
        s_pCommandBufferPool = AL_NEW_TAG(EMemoryTag::kRenderer, CommandBufferPool);
        for (int i = 0; i < kInitialPoolSize; i++)
        {
            auto cmd = std::make_shared<CommandBuffer>("noname");
            s_pCommandBufferPool->_cmd_buffers.emplace_back(true, cmd);
        }
    }
    void CommandBufferPool::Shutdown()
    {
        AL_DELETE(s_pCommandBufferPool);
    }

    Ref<CommandBuffer> CommandBufferPool::Get(const String &name)
    {
        std::lock_guard lock(s_pCommandBufferPool->_mutex);
        for (auto &cmd: s_pCommandBufferPool->_cmd_buffers)
        {
            auto &[available, cmd_buf] = cmd;

            if (available)
            {
                available = false;
                cmd_buf->Clear();
                cmd_buf->Name(name);
                return cmd_buf;
            }
        }
        //u32 newId = (u32) s_pCommandBufferPool->_cmd_buffers.size();
        auto cmd = std::make_shared<CommandBuffer>(name);
        s_pCommandBufferPool->_cmd_buffers.emplace_back(false, cmd);
        ++s_pCommandBufferPool->_cur_pool_size;
        if (s_pCommandBufferPool->_cur_pool_size > 100)
            LOG_WARNING("Expand command buffer pool to {} with name {} at frame {}", s_pCommandBufferPool->_cur_pool_size, name, Application::Application::Get().GetFrameCount());
        cmd->Name(name);
        cmd->Clear();
        return cmd;
    }

    void CommandBufferPool::Release(Ref<CommandBuffer> &cmd)
    {
        std::unique_lock<std::mutex> lock(s_pCommandBufferPool->_mutex);
        for (auto &it: s_pCommandBufferPool->_cmd_buffers)
        {
            auto &[available, cmd_buf] = it;
            if (cmd_buf == cmd)
            {
                available = true;
                return;
            }
        }
    }

    void CommandBufferPool::ReleaseAll()
    {
        std::unique_lock<std::mutex> lock(s_pCommandBufferPool->_mutex);
        for (auto &it: s_pCommandBufferPool->_cmd_buffers)
        {
            auto &[available, cmd] = it;
            available = true;
            cmd->Clear();
        }
    }
#pragma endregion

#pragma region CommandBuffer
    struct CommandBuffer::Impl
    {
    public:
        class MutationScope
        {
        public:
            explicit MutationScope(Impl &impl)
#if defined(_DEBUG)
                : _impl(impl)
#endif
            {
#if defined(_DEBUG)
                if (_impl._mutation_active.test_and_set(std::memory_order_acquire))
                    throw std::logic_error("Concurrent mutation of one frontend CommandBuffer is unsupported");
#endif
            }
            ~MutationScope()
            {
#if defined(_DEBUG)
                _impl._mutation_active.clear(std::memory_order_release);
#endif
            }
            MutationScope(const MutationScope &) = delete;
            MutationScope &operator=(const MutationScope &) = delete;

        private:
#if defined(_DEBUG)
            Impl &_impl;
#endif
        };
        [[nodiscard]] MutationScope GuardMutation() { return MutationScope(*this); }
        void CaptureFrameContext()
        {
            _frame_context = {};
            _standalone_allocator.reset();
            _has_frontend_snapshot_context = false;
            _submission_frame_id = kInvalidRenderingFrameId;
            // Background resource-only producers have no frontend allocation context. Joined draw jobs use an owner-prepared buffer.
            if (g_pGfxContext != nullptr && !g_pGfxContext->IsFrontendOwnerThread())
                return;
            _has_frontend_snapshot_context = true;
            if (g_pGfxContext != nullptr && g_pGfxContext->HasProducingFrame())
            {
                _frame_context = g_pGfxContext->GetProducingFrameContext();
                _submission_frame_id = _frame_context._frame_index;
            }
            else if (auto *manager = FrameResourceManager::TryGet(); manager != nullptr)
            {
                // Standalone preview packets retain the allocation epoch, without pretending to be an admitted frame.
                const auto ticket = manager->GetActiveFrameTicket();
                _frame_context._frame_index = ticket._frame_id;
                _frame_context._frame_slot = ticket._slot_index < FrameResourceManager::kFrameResourceSlotCount ? ticket._slot_index : 0u;
                _frame_context._slot_epoch = ticket._slot_epoch;
            }
        }
        FrameAllocator &SnapshotAllocator()
        {
            if (!_has_frontend_snapshot_context)
                throw std::logic_error("Draw snapshots require an owner-prepared frontend context");
            if (_submission_frame_id == kInvalidRenderingFrameId && !_standalone_allocator)
            {
                _standalone_allocator = MakeRef<FrameAllocator>(64u * 1024u);
                _frame_context._frame_allocator = _standalone_allocator.get();
            }
            if (_frame_context._frame_allocator == nullptr)
                throw std::logic_error("Draw snapshots require a prepared frame allocation context");
            return *_frame_context._frame_allocator;
        }
        Ref<FrameAllocator> _standalone_allocator;
        bool _has_frontend_snapshot_context = false;
        RenderFrameContext _frame_context{};
        u64 _submission_frame_id = kInvalidRenderingFrameId;

#if defined(_DEBUG)
        std::atomic_flag _mutation_active = ATOMIC_FLAG_INIT;
#endif
        std::optional<u8> _stencil_reference;
        CommandDraw *_last_scene_draw = nullptr;
        Material *_last_scene_material = nullptr;
        u32 _last_scene_draw_state_version = 0u;
        u32 _last_scene_command_resources_version = 0u;
        explicit Impl(String name): _name(std::move(name)), _commands(){}
        ~Impl()
        {
            _geometry_binding_cache.Invalidate();
            // Frontend owners are destroyed before CommandPool shutdown; submitted packets have been moved out.
            for (auto *command: _commands) CommandPool::Get().DeAlloc(command);
            for (RTHandle handle: _leased_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
            for (RTHandle handle: _released_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
        }

    private:
        // 同一 pass 的 binding layout 在一次录制内固定；把 property -> slot 的解析结果缓存下来，
        // CaptureDrawState 只需遍历一次很小的 resolved 列表，不再重复做 layout 查找。
        // 解析结果类型与 Material::CaptureDrawState 共用。
        // command_resources 的任何一个写入点都递增该版本，ResolveCommandBindings 据此重建。
        std::atomic<u32> _command_resources_version{0u};

        const Vector<Material::ResolvedCommandBinding> &ResolveCommandBindings(const ShaderBindingLayout *layout)
        {
            AL_ASSERT(layout != nullptr);
            const u32 version = _command_resources_version.load(std::memory_order_relaxed);
            if (_resolved_command_bindings_layout == layout && _resolved_command_bindings_version == version)
                return _resolved_command_bindings;
            _resolved_command_bindings_layout = layout;
            _resolved_command_bindings_version = version;
            _resolved_command_bindings.clear();
            _resolved_command_bindings.reserve(_command_resources.size());
            for (const auto &[property_id, command_binding] : _command_resources)
            {
                Material::ResolvedCommandBinding resolved;
                resolved._property_id = property_id;
                resolved._binding = command_binding;
                const auto *layout_binding = layout->Find(property_id);
                if (layout_binding != nullptr && layout_binding->_bind_slot >= 0 && layout_binding->_bind_slot < 32)
                {
                    resolved._bind_slot = layout_binding->_bind_slot;
                    resolved._layout_type = static_cast<i32>(layout_binding->_resource_type);
                    resolved._is_cbuffer = layout_binding->_resource_type == EBindResDescType::kConstBuffer
                        || layout_binding->_resource_type == EBindResDescType::kConstBufferRaw;
                    resolved._has_gpu_handle = command_binding._addi_info._gpu_handle != 0u;
                    resolved._is_ok = true;
                }
                _resolved_command_bindings.emplace_back(resolved);
            }
            return _resolved_command_bindings;
        }

        void RetainOwner(Ref<GpuResource> owner)
        {
            if (owner == nullptr)
                return;
            const GpuResource *ptr = owner.get();
            if (_resource_owner_ids.Contains(ptr))
                return;
            _resource_owners.push_back(std::move(owner));
            try
            {
                _resource_owner_ids.Insert(ptr);
            }
            catch (...)
            {
                _resource_owners.pop_back();
                throw;
            }
        }
        Ref<GpuResource> RequireResourceOwner(const GpuResource *resource)
        {
            if (resource == nullptr)
                return {};
            auto shared_object = const_cast<GpuResource *>(resource)->SharedFromThis();
            if (!shared_object || !resource->Handle().IsValid())
                throw std::logic_error("Recorded GPU resources require a live adopted strong owner");
            return std::static_pointer_cast<GpuResource>(std::move(shared_object));
        }
        void RetainResource(const GpuResource *resource)
        {
            if (resource != nullptr && !_resource_owner_ids.Contains(resource))
                RetainOwner(RequireResourceOwner(resource));
        }
        GpuResourceHandle GetResourceHandle(const GpuResource *resource)
        {
            RetainResource(resource);
            return resource != nullptr ? resource->Handle() : GpuResourceHandle{};
        }
        BufferHandle GetBufferHandle(const GpuResource *resource)
        {
            const auto handle = GetResourceHandle(resource);
            return {handle._index, handle._generation};
        }
        ShaderHandle GetShaderHandle(const GpuResource *resource)
        {
            const auto handle = GetResourceHandle(resource);
            return {handle._index, handle._generation};
        }
        void RetainHandle(GpuResourceHandle handle, GpuResourceRegistry &registry)
        {
            if (!handle.IsValid())
                return;
            if (auto *resource = registry.Resolve(handle); resource != nullptr)
            {
                RetainResource(resource);
                return;
            }
            // An initialized staged wrapper may be captured before publication. Accept only a direct strong owner already pinned here.
            for (const auto &owner : _resource_owners)
            {
                if (owner->Handle() == handle)
                    return;
            }
            throw std::logic_error("A snapshot GPU handle has no published resource or previously captured direct owner");
        }
        void SetBindingOwner(ShaderPropertyId property_id, GpuResource *resource)
        {
            auto owner = RequireResourceOwner(resource);
            RetainOwner(owner);
            if (owner != nullptr)
                _binding_owners[property_id] = std::move(owner);
            else
                _binding_owners.erase(property_id);
        }
        void RetainBindingEntry(GpuResourceHandle handle, const BufferDataVersion &version, GpuResourceRegistry &registry)
        {
            // Raw frame/persistent upload handles are owned by the explicit allocation source, not resurrected after enqueue.
            RetainResource(version._upload._owner);
            RetainHandle(handle, registry);
        }
        void RetainBindingOwners(const PipelineBindingSnapshot &bindings)
        {
            auto &registry = GpuResourceRegistry::Get();
            GpuResourceRegistry::ReadScope borrow(registry);
            for (u16 index = 0u; index < bindings._entry_count; ++index)
            {
                const auto &entry = bindings._entries[index];
                RetainBindingEntry(entry._resource, entry._data_version, registry);
            }
        }
        void RetainBindingOwners(const DispatchBindingSnapshot &bindings)
        {
            for (const auto &owner : bindings._upload_owners)
                RetainOwner(owner);
            auto &registry = GpuResourceRegistry::Get();
            GpuResourceRegistry::ReadScope borrow(registry);
            RetainHandle(bindings._scene, registry);
            for (const auto &binding : bindings._scene_bindings)
                RetainHandle(binding._resource, registry);
            for (u16 index = 0u; index < bindings._entry_count; ++index)
            {
                const auto &entry = bindings._entries[index];
                RetainBindingEntry(entry._resource, entry._data_version, registry);
            }
        }

        void CaptureVertexBinding(CommandDraw *cmd, VertexBuffer *buffer)
        {
            cmd->_vb = GetBufferHandle(buffer);
            if (buffer != nullptr)
                cmd->_vertex_bindings = _geometry_binding_cache.Capture(buffer, cmd->_vb);
        }
        void CaptureIndexBinding(CommandDraw *cmd, IndexBuffer *buffer)
        {
            cmd->_ib = GetBufferHandle(buffer);
            if (buffer != nullptr)
                cmd->_index_bindings = _geometry_binding_cache.Capture(buffer, cmd->_ib);
        }
        void PushMaterialState(CommandDraw *cmd, Material *mat, u32 variant_override_hash = UINT32_MAX,
                               ConstantBuffer *per_obj_cb = nullptr)
        {
            cmd->_variant_override_hash = variant_override_hash;
            ++_rendering_states_data.MaterialCaptureCount;
            // Frontend captures caller-owned resources; new handles may still be pending until RHI frame sync.
            if (mat == nullptr)
                return;
            // 资产引用的重新解析由 AssetRegistry 的发布监听器打脏标记，这里只在版本变化时
            // 真正解析一次（未变化时只是一次原子读），不再每个 Draw 走 asset handle resolve。
            mat->RefreshAssetReferences();
            RetainResource(mat->GetActiveShader());
            for (const auto &[property_id, texture] : mat->BoundTextures())
                RetainResource(texture.get());

            const ShaderBindingLayout *binding_layout = nullptr;
            if (Shader *shader = mat->GetActiveShader(); shader != nullptr
                && cmd->_pass_index < static_cast<u16>(shader->PassCount()))
                binding_layout = shader->GetBindingLayout(cmd->_pass_index,
                    cmd->_variant_override_hash == UINT32_MAX
                        ? mat->ActiveVariantHash(cmd->_pass_index) : cmd->_variant_override_hash);
            if (binding_layout == nullptr)
            {
                // 布局不可用时退回按名解析路径，保证行为不变。
                if (per_obj_cb != nullptr)
                {
                    SetBindingOwner(RenderPropertyIds::PerObject(), per_obj_cb);
                    auto &binding = _command_resources[RenderPropertyIds::PerObject()];
                    binding._resource = per_obj_cb;
                    binding._resource_type = EBindResDescType::kConstBuffer;
                    binding._addi_info = {};
                    _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
                }
                cmd->_material_id = mat->ID();
                cmd->_material_draw_state = mat->CaptureDrawState(cmd->_pass_index,
                                                                  _frame_context._frame_slot,
                                                                  _frame_context._frame_index,
                                                                  SnapshotAllocator(),
                                                                  _global_resource_snapshot,
                                                                  nullptr, &_rendering_states_data,
                                                                  cmd->_variant_override_hash, _frame_context._slot_epoch,
                                                                  _submission_frame_id == kInvalidRenderingFrameId);
                RetainBindingOwners(cmd->_material_draw_state._bindings);
                if (_stencil_reference) cmd->_material_draw_state._stencil_ref = *_stencil_reference;
                return;
            }

            const static ShaderPropertyId per_obj_id = RenderPropertyIds::PerObject();
            constexpr i16 kInvalidSlot = -1;
            // 槽位直接取 layout 声明，随后先更新 command_resources，再解析本 draw 的绑定。
            i16 per_obj_slot = kInvalidSlot;
            if (const auto *per_obj_binding = binding_layout->Find(per_obj_id);
                per_obj_binding != nullptr && per_obj_binding->_bind_slot >= 0 && per_obj_binding->_bind_slot < 32)
            {
                per_obj_slot = static_cast<i16>(per_obj_binding->_bind_slot);
            }
            if (per_obj_slot != kInvalidSlot)
            {
                if (per_obj_cb != nullptr)
                {
                    RetainResource(per_obj_cb);
                }
                else if (!_command_resources.empty())
                {
                    // 本draw的per-object cbuffer句柄无效；若command_resources里残留的是上一个
                    // per_obj_cb draw烘焙的ConstantBuffer，则移除，避免串到本次draw
                    // （SetGlobalBuffer烘焙的raw upload不在此列）
                    auto it = _command_resources.find(per_obj_id);
                    if (it != _command_resources.end() && it->second._resource_type == EBindResDescType::kConstBuffer)
                    {
                        _command_resources.erase(it);
                        _binding_owners.erase(per_obj_id);
                        _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
            const auto &resolved_bindings = ResolveCommandBindings(binding_layout);
            Material::ResolvedCommandBinding direct_per_obj_override;
            const Material::ResolvedCommandBinding *direct_per_obj_override_ptr = nullptr;
            if (per_obj_slot != kInvalidSlot && per_obj_cb != nullptr)
            {
                direct_per_obj_override._property_id = per_obj_id;
                direct_per_obj_override._binding._resource = per_obj_cb;
                direct_per_obj_override._binding._resource_type = EBindResDescType::kConstBuffer;
                direct_per_obj_override._bind_slot = per_obj_slot;
                direct_per_obj_override._layout_type = static_cast<i32>(EBindResDescType::kConstBuffer);
                direct_per_obj_override._is_ok = true;
                direct_per_obj_override_ptr = &direct_per_obj_override;
            }
            cmd->_material_id = mat->ID();
            cmd->_material_draw_state = mat->CaptureDrawState(cmd->_pass_index,
                                                              _frame_context._frame_slot,
                                                              _frame_context._frame_index,
                                                              SnapshotAllocator(),
                                                              _global_resource_snapshot,
                                                              &resolved_bindings, &_rendering_states_data,
                                                              cmd->_variant_override_hash, _frame_context._slot_epoch,
                                                              _submission_frame_id == kInvalidRenderingFrameId,
                                                              direct_per_obj_override_ptr);
            RetainBindingOwners(cmd->_material_draw_state._bindings);
            if (_stencil_reference) cmd->_material_draw_state._stencil_ref = *_stencil_reference;
        }

    public:
        void SetRenderGraph(RDG::RenderGraph *render_graph, const String &name)
        {
            _render_graph = render_graph;
            _name = name;
        }

        void RetainBindingAuthoringOwners()
        {
            for (const auto &[property_id, owner] : _binding_owners)
            {
                const auto binding = _command_resources.find(property_id);
                if (binding != _command_resources.end() && binding->second._resource == owner.get())
                    RetainOwner(owner);
            }
        }

        void Clear()
        {
            _geometry_binding_cache.Invalidate();
            _stencil_reference.reset();
            _last_scene_draw = nullptr;
            _last_scene_material = nullptr;
            if (_commands.size() > 0)
            {
                for (auto &cmd: _commands)
                    CommandPool::Get().DeAlloc(cmd);
            }
            _commands.clear();
            _resource_owners.clear();
            _resource_owner_ids.Clear();
            _binding_owners.clear();
            for (Rect &viewport : _viewports)
                viewport = Rect();
            _command_resources.clear();
            _resolved_command_bindings_layout = nullptr;
            _resolved_command_bindings.clear();
            _render_target_load_actions.clear();
            for (RTHandle handle: _leased_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
            for (RTHandle handle: _released_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
            _leased_temp_rts.clear();
            _released_temp_rts.clear();
            _render_graph = nullptr;
            _rendering_states_data.Reset();
            _global_resource_snapshot = Shader::CaptureGlobalResourceSnapshot();
        }
        void RecordNativeCallback(std::function<void(RHICommandBuffer *)> callback)
        {
            auto *cmd = CommandPool::Get().Alloc<CommandCustom>();
            cmd->_func = std::move(callback);
            _commands.emplace_back(cmd);
        }
        void ClearRenderTarget(Color color, f32 depth, u8 stencil)
        {
            auto cmd = CommandPool::Get().Alloc<CommandClearTarget>();
            cmd->_depth = depth;
            cmd->_color_target_num = 1u;
            cmd->_colors[0] = color;
            cmd->_stencil = stencil;
            cmd->_flag = EClearFlag::kAll;
            _commands.push_back(cmd);
        }
        void ClearRenderTarget(Color c)
        {
            auto cmd = CommandPool::Get().Alloc<CommandClearTarget>();
            cmd->_color_target_num = 1u;
            cmd->_colors[0] = c;
            cmd->_flag = EClearFlag::kColor;
            _commands.push_back(cmd);
        }
        void ClearRenderTarget(f32 depth, u8 stencil)
        {
            auto cmd = CommandPool::Get().Alloc<CommandClearTarget>();
            cmd->_depth = depth;
            cmd->_stencil = stencil;
            cmd->_flag = static_cast<EClearFlag>(EClearFlag::kDepth | EClearFlag::kStencil);
            _commands.push_back(cmd);
        }
        void ClearRenderTarget(Color *colors, u16 num, f32 depth, u8 stencil)
        {
            auto cmd = CommandPool::Get().Alloc<CommandClearTarget>();
            cmd->_depth = depth;
            cmd->_color_target_num = num;
            for (u16 i = 0; i < num; ++i)
                cmd->_colors[i] = colors[i];
            cmd->_stencil = stencil;
            cmd->_flag = EClearFlag::kAll;
            _commands.push_back(cmd);
        }
        void ClearRenderTarget(Color *colors, u16 num)
        {
            auto cmd = CommandPool::Get().Alloc<CommandClearTarget>();
            cmd->_color_target_num = num;
            for (u16 i = 0; i < num; ++i)
                cmd->_colors[i] = colors[i];
            cmd->_flag = EClearFlag::kColor;
            _commands.push_back(cmd);
        }

        void SetRenderTarget(RenderTexture *color, RenderTexture *depth, bool read_only_depth_stencil = false)
        {
            auto cmd = CommandPool::Get().Alloc<CommandSetTarget>();
            UnsubmittedCommand packet_owner(cmd);
            if (color)
            {
                cmd->_color_target_num = 1u;
            }
            else
                cmd->_color_target_num = 0u;
            cmd->_color_target[0] = GetResourceHandle(color);
            cmd->_depth_target = GetResourceHandle(depth);
            cmd->_color_indices[0] = 0u;
            cmd->_depth_index = 0u;
            cmd->_read_only_depth_stencil = read_only_depth_stencil;
            if (_viewports[0].width != 0u)
            {
                cmd->_viewports[0] = _viewports[0];
                _viewports[0] = Rect();
            }
            else
            {
                RenderTexture *rt = color ? color : depth;
                cmd->_viewports[0] = Rect(0, 0, rt->Width(), rt->Height());
            }
            _commands.push_back(cmd);
            packet_owner.release();
            if (color && GetLoadAction(color) == ELoadStoreAction::kClear)
                ClearRenderTarget(Colors::kBlack);
            if (!read_only_depth_stencil && depth && GetLoadAction(depth) == ELoadStoreAction::kClear)
                ClearRenderTarget(kZFar, 0u);
        }
        void SetRenderTarget(RenderTexture *color, u16 index = 0u)
        {
            auto cmd = CommandPool::Get().Alloc<CommandSetTarget>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_color_target_num = 1u;
            cmd->_color_target[0] = GetResourceHandle(color);
            cmd->_color_indices[0] = index;
            if (_viewports[0].width != 0u)
            {
                cmd->_viewports[0] = _viewports[0];
                _viewports[0] = Rect();
            }
            else
                cmd->_viewports[0] = Rect(0, 0, color->Width(), color->Height());
            _commands.push_back(cmd);
            packet_owner.release();
            if (GetLoadAction(color) == ELoadStoreAction::kClear)
                ClearRenderTarget(Colors::kBlack);
        }
        void SetRenderTarget(RenderTexture *color, RenderTexture *depth, u16 color_index, u16 depth_index)
        {
            auto cmd = CommandPool::Get().Alloc<CommandSetTarget>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_color_target_num = color ? 1u : 0u;
            cmd->_color_target[0] = GetResourceHandle(color);
            cmd->_depth_target = GetResourceHandle(depth);
            cmd->_color_indices[0] = color_index;
            cmd->_depth_index = depth_index;
            if (_viewports[0].width != 0u)
            {
                cmd->_viewports[0] = _viewports[0];
                _viewports[0] = Rect();
            }
            else
            {
                RenderTexture *rt = color ? color : depth;
                cmd->_viewports[0] = Rect(0, 0, rt->Width(), rt->Height());
            }
            _commands.push_back(cmd);
            packet_owner.release();
            if (color && GetLoadAction(color) == ELoadStoreAction::kClear)
                ClearRenderTarget(Colors::kBlack);
            if (GetLoadAction(depth) == ELoadStoreAction::kClear)
                ClearRenderTarget(kZFar, 0u);
        }
        void SetRenderTargets(const Vector<RenderTexture *> &colors, RenderTexture *depth)
        {
            auto cmd = CommandPool::Get().Alloc<CommandSetTarget>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_color_target_num = (u16) colors.size();
            static Color s_clear_colors[RenderConstants::kMaxMRTNum] = {Colors::kBlack, Colors::kBlack, Colors::kBlack, Colors::kBlack, Colors::kBlack, Colors::kBlack, Colors::kBlack, Colors::kBlack};
            for (u16 i = 0; i < colors.size(); ++i)
            {
                auto *color = colors[i];
                cmd->_color_target[i] = GetResourceHandle(color);
                cmd->_color_indices[i] = 0u;
                if (_viewports[i].width != 0u)
                {
                    cmd->_viewports[i] = _viewports[i];
                    _viewports[i] = Rect();
                }
                else
                    cmd->_viewports[i] = color != nullptr ? Rect(0, 0, color->Width(), color->Height()) : Rect();
            }
            cmd->_depth_target = GetResourceHandle(depth);
            cmd->_depth_index = 0u;
            _commands.push_back(cmd);
            packet_owner.release();
            if (!colors.empty() && colors[0] != nullptr && GetLoadAction(colors[0]) == ELoadStoreAction::kClear)
                ClearRenderTarget(s_clear_colors, cmd->_color_target_num);
            if (depth != nullptr && GetLoadAction(depth) == ELoadStoreAction::kClear)
                ClearRenderTarget(kZFar, 0u);
        }
        void SetRenderTargets(const Vector<RTHandle> &colors, RTHandle depth)
        {
            Vector<RenderTexture *> rts(colors.size());
            for (u64 i = 0; i < colors.size(); i++)
                rts[i] = g_pRenderTexturePool->Get(colors[i]);
            SetRenderTargets(rts, g_pRenderTexturePool->Get(depth));
        }
        void SetRenderTarget(RTHandle color, RTHandle depth)
        {
            SetRenderTarget(g_pRenderTexturePool->Get(color), g_pRenderTexturePool->Get(depth));
        }
        void SetRenderTarget(RTHandle color, u16 index)
        {
            SetRenderTarget(g_pRenderTexturePool->Get(color), index);
        }
        void SetRenderTargets(const Vector<RDG::RGHandle> &colors, RDG::RGHandle depth)
        {
            Vector<RenderTexture *> rts(colors.size());
            for (u64 i = 0; i < colors.size(); i++)
                rts[i] = _render_graph->Resolve<RenderTexture>(colors[i]);
            SetRenderTargets(rts, _render_graph->Resolve<RenderTexture>(depth));
        }
        void SetRenderTarget(RDG::RGHandle color, RDG::RGHandle depth)
        {
            SetRenderTarget(_render_graph->Resolve<RenderTexture>(color), _render_graph->Resolve<RenderTexture>(depth));
        }
        void SetRenderTargetReadOnlyDepth(RDG::RGHandle color, RDG::RGHandle depth)
        {
            SetRenderTarget(_render_graph->Resolve<RenderTexture>(color), _render_graph->Resolve<RenderTexture>(depth), true);
        }
        void SetRenderTarget(RDG::RGHandle color, u16 index)
        {
            SetRenderTarget(_render_graph->Resolve<RenderTexture>(color), index);
        }
        VertexBuffer *ResolveSkinningVertexBuffer(Mesh *mesh, ConstantBuffer *per_obj_cb)
        {
            if (mesh == nullptr || per_obj_cb == nullptr)
                return mesh != nullptr ? mesh->GetVertexBuffer().get() : nullptr;
            const auto *object_data = ConstantBuffer::As<CBufferPerObjectData>(per_obj_cb);
            if (object_data != nullptr && object_data->_ObjectID >= 0)
            {
                if (auto *skinned_buffer = ECS::SkinningSystem::ResolveVertexBuffer(
                        mesh, static_cast<u32>(object_data->_ObjectID)); skinned_buffer != nullptr)
                    return skinned_buffer;
            }
            return mesh->GetVertexBuffer().get();
        }
        void DrawIndexed(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index, u32 index_start, u32 index_num)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, vb);
            CaptureIndexBinding(cmd, ib);
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_pass_index = pass_index;
            cmd->_instance_count = 1u;
            PushMaterialState(cmd, mat, UINT32_MAX, per_obj_cb);
            cmd->_index_start = index_start;
            cmd->_index_num = index_num;
            _commands.push_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawInstanced(VertexBuffer *vb, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index, u16 instance_count)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, vb);
            cmd->_ib = BufferHandle{};
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_pass_index = pass_index;
            cmd->_instance_count = instance_count;
            PushMaterialState(cmd, mat, UINT32_MAX, per_obj_cb);
            _commands.push_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawIndexedInstanced(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                  u16 pass_index, u32 instance_count, u32 start_instance, u32 index_start,
                                  u32 index_num)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, vb);
            CaptureIndexBinding(cmd, ib);
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_pass_index = pass_index;
            cmd->_instance_count = instance_count;
            cmd->_start_instance = start_instance;
            PushMaterialState(cmd, mat, UINT32_MAX, per_obj_cb);
            cmd->_index_start = index_start;
            cmd->_index_num = index_num;
            _commands.push_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawIndexedIndirect(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                 u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset, u32 max_command_count,
                                 GPUBuffer *count_buffer, u32 count_offset)
        {
            if (arg_buffer == nullptr)
                throw std::invalid_argument("DrawIndexedIndirect requires an argument buffer");
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, vb);
            CaptureIndexBinding(cmd, ib);
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_pass_index = pass_index;
            cmd->_instance_count = 0u;
            cmd->_arg_buffer = GetBufferHandle(arg_buffer);
            cmd->_arg_offset = arg_offset;
            cmd->_indirect_max_command_count = std::max(1u, max_command_count);
            cmd->_indirect_command_stride = sizeof(DrawIndexedArguments);
            cmd->_argument_owner = std::dynamic_pointer_cast<GPUBuffer>(arg_buffer->SharedFromThis());
            cmd->_argument_version = arg_buffer->CurrentDataVersion();
            cmd->_argument_upload_owner = cmd->_argument_version.PinUploadOwner();
            cmd->_indirect_count_buffer = GetBufferHandle(count_buffer);
            cmd->_indirect_count_offset = count_offset;
            if (count_buffer != nullptr)
            {
                cmd->_indirect_count_owner = std::dynamic_pointer_cast<GPUBuffer>(count_buffer->SharedFromThis());
                cmd->_indirect_count_version = count_buffer->CurrentDataVersion();
                cmd->_indirect_count_upload_owner = cmd->_indirect_count_version.PinUploadOwner();
            }
            PushMaterialState(cmd, mat, UINT32_MAX, per_obj_cb);
            _commands.push_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawSceneMesh(VertexBuffer *vb, IndexBuffer *ib, Material *material, u16 submesh_index, u16 pass_index,
                           const CBufferPrimitiveDrawData &draw_data, u32 instance_count, u32 variant_override_hash)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, vb);
            CaptureIndexBinding(cmd, ib);
            cmd->_sub_mesh = submesh_index;
            cmd->_pass_index = pass_index;
            cmd->_primitive_draw_data = draw_data;
            cmd->_is_scene_primitive_draw = true;
            cmd->_instance_count = instance_count;
            PushMaterialState(cmd, material, variant_override_hash);
            ++_rendering_states_data.SceneDrawCount;
            const u32 resource_version = _command_resources_version.load(std::memory_order_relaxed);
            const auto &state = cmd->_material_draw_state;
            if (material != nullptr && !_commands.empty() && _commands.back() == _last_scene_draw &&
                material == _last_scene_material && material->DrawStateVersion() == _last_scene_draw_state_version &&
                resource_version == _last_scene_command_resources_version)
            {
                const auto &previous = _last_scene_draw->_material_draw_state;
                if (state._shader == previous._shader && state._pass_index == previous._pass_index &&
                    state._variant_hash == previous._variant_hash && state._is_ready == previous._is_ready &&
                    state._material_version == previous._material_version && state._stencil_ref == previous._stencil_ref &&
                    state._binding_layout_version == previous._binding_layout_version &&
                    state._global_layout_version == previous._global_layout_version &&
                    state._global_binding_version == previous._global_binding_version)
                    ++_rendering_states_data.SceneDrawAdjacentStateMatchCount;
            }
            _last_scene_draw = cmd;
            _last_scene_material = material;
            _last_scene_draw_state_version = material != nullptr ? material->DrawStateVersion() : 0u;
            _last_scene_command_resources_version = resource_version;
            _commands.push_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void SetViewport(Rect viewport)
        {
            _viewports[0] = viewport;
            if (_commands.back()->GetCmdType() == EGpuCommandType::kSetTarget)
            {
                static_cast<CommandSetTarget *>(_commands.back())->_viewports[0] = viewport;
                _viewports[0] = Rect();
            }
        }
        void SetScissorRect(Rect rect, u16 index)
        {
            auto cmd = CommandPool::Get().Alloc<CommandScissor>();
            cmd->_rects[index] = rect;
            cmd->_num = 1u;
            _commands.push_back(cmd);
        }


        RTHandle GetTempRT(u16 width, u16 height, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
        {
            const FrameTicket ticket = _submission_frame_id != kInvalidRenderingFrameId
                ? FrameTicket{_frame_context._frame_index, _frame_context._frame_slot, _frame_context._slot_epoch} : FrameTicket{};
            RTHandle handle = RenderTexture::GetTempRT(ticket, width, height, name, format, mipmap_chain, linear, random_access);
            if (RTHandle::Valid(handle))
                _leased_temp_rts.emplace_back(handle);
            return handle;
        }
        void ReleaseTempRT(RTHandle handle)
        {
            if (!RTHandle::Valid(handle))
                return;
            auto it = std::find_if(_leased_temp_rts.begin(), _leased_temp_rts.end(),
                                   [handle](RTHandle lease) { return lease._id == handle._id; });
            if (it == _leased_temp_rts.end())
            {
                RenderTexture::ReleaseTempRT(handle);
                return;
            }
            _leased_temp_rts.erase(it);
            _released_temp_rts.emplace_back(handle);
        }
        Vector<RTHandle> TakeReleasedTempRTs()
        {
            _leased_temp_rts.clear();
            return std::move(_released_temp_rts);
        }

        void Blit(RTHandle src, RTHandle dst, Material *mat, u16 pass_index)
        {
            Blit(g_pRenderTexturePool->Get(src), g_pRenderTexturePool->Get(dst), mat, pass_index);
        }

        std::mutex _mutex;
        void Blit(Texture *src, RenderTexture *dst, Material *mat, u16 pass_index)
        {
            std::lock_guard lock(_mutex);
            const auto &blit_mat = Application::Get().GetRenderDefaults()->BlitMaterial();
            mat = mat ? mat : blit_mat.get();
            SetRenderTarget(dst);
            SetGlobalTexture("_BlitSourceTex", src);
            DrawFullScreenQuad(mat, pass_index);
        }
        void Blit(Texture *src, RenderTexture *dst, u16 src_view_index, u16 dst_view_index, Material *mat, u16 pass_index)
        {
            std::lock_guard lock(_mutex);
            const auto &blit_mat = Application::Get().GetRenderDefaults()->BlitMaterial();
            mat = mat ? mat : blit_mat.get();
            SetRenderTarget(dst, dst_view_index);
            SetGlobalTexture("_BlitSourceTex", src, src_view_index);
            DrawFullScreenQuad(mat, pass_index);
        }
        void Blit(RTHandle src, RenderTexture *dst, Material *mat, u16 pass_index)
        {
            Blit(g_pRenderTexturePool->Get(src), dst, mat, pass_index);
        }
        void Blit(Texture *src, RTHandle dst, Material *mat, u16 pass_index)
        {
            Blit(src, g_pRenderTexturePool->Get(dst), mat, pass_index);
        }
        void Blit(const RDG::RGHandle &src, const RDG::RGHandle &dst, Material *mat, u16 pass_index)
        {
            Blit(_render_graph->Resolve<Texture>(src), _render_graph->Resolve<RenderTexture>(dst), mat, pass_index);
        }
        void DrawFullScreenQuad(Material *mat, u16 pass_index)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, Mesh::s_fullscreen_triangle.lock()->GetVertexBuffer().get());
            CaptureIndexBinding(cmd, Mesh::s_fullscreen_triangle.lock()->GetIndexBuffer().get());
            cmd->_instance_count = 1u;
            cmd->_sub_mesh = 0u;
            cmd->_pass_index = pass_index;
            PushMaterialState(cmd, mat);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void SetGlobalBuffer(const String &name, void *data, u64 data_size)
        {
            if (data_size > UINT32_MAX || (data == nullptr && data_size != 0u))
                throw std::invalid_argument("Raw constant upload requires valid data within the u32 byte range");
            const auto property_id = ShaderPropertyRegistry::Get().Intern(name);
            FrameUploadAllocation alloc;
            Ref<GpuResource> persistent_owner;
            if (_submission_frame_id != kInvalidRenderingFrameId)
            {
                const FrameTicket ticket{_frame_context._frame_index, _frame_context._frame_slot, _frame_context._slot_epoch};
                alloc = FrameResourceManager::Get().AllocFrameUpload(ticket, static_cast<u32>(data_size), 256u);
            }
            else
            {
                alloc = AllocPersistentUpload(static_cast<u32>(data_size), 256u, persistent_owner,
                                              std::format("{}_standalone_constants", _name));
            }
            if (alloc._cpu_ptr != nullptr && data_size > 0u)
                memcpy(alloc._cpu_ptr, data, data_size);
            SetBindingOwner(property_id, alloc._owner);
            auto &binding = _command_resources[property_id];
            binding._resource = alloc._owner;
            binding._data_version = {};
            binding._data_version._upload = alloc;
            binding._data_version._size = alloc._size;
            binding._data_version._persistent_upload = _submission_frame_id == kInvalidRenderingFrameId;
            binding._resource_type = EBindResDescType::kConstBufferRaw;
            binding._addi_info = {};
            binding._addi_info._gpu_handle = alloc._gpu_handle;
            _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
        };
        void SetGlobalBuffer(const String &name, ConstantBuffer *buffer)
        {
            const auto property_id = ShaderPropertyRegistry::Get().Intern(name);
            SetBindingOwner(property_id, buffer);
            auto &binding = _command_resources[property_id];
            binding._resource = buffer;
            binding._data_version = {};
            binding._resource_type = EBindResDescType::kConstBuffer;
            binding._addi_info = {};
            _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
        }
        void SetGlobalBuffer(const String &name, GPUBuffer *buffer)
        {
            const auto property_id = ShaderPropertyRegistry::Get().Intern(name);
            SetBindingOwner(property_id, buffer);
            auto &binding = _command_resources[property_id];
            binding._resource = buffer;
            binding._data_version = {};
            binding._resource_type = buffer != nullptr && buffer->IsRandomAccess()
                ? EBindResDescType::kRWBuffer : EBindResDescType::kBuffer;
            binding._addi_info = {};
            _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
        }

        void SetGlobalTexture(const String &name, Texture *tex)
        {
            SetGlobalTexture(name, tex, Texture::kMainSRVIndex);
        }
        void SetGlobalTexture(const String &name, Texture *tex, u16 view_index)
        {
            const auto property_id = ShaderPropertyRegistry::Get().Intern(name);
            SetBindingOwner(property_id, tex);
            auto &binding = _command_resources[property_id];
            binding._resource = tex;
            binding._data_version = {};
            binding._resource_type = EBindResDescType::kTexture2D;
            binding._addi_info = {};
            binding._addi_info._view_index = view_index;
            _command_resources_version.fetch_add(1u, std::memory_order_relaxed);
        }
        void SetGlobalTexture(const String &name, RTHandle handle)
        {
            SetGlobalTexture(name, g_pRenderTexturePool->Get(handle));
        }
        void DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_matrix, u16 sub_mesh, u32 instance_count)
        {
            CBufferPerObjectData per_obj_data;
            per_obj_data._MatrixWorld = world_matrix;
            per_obj_data._MatrixInvWorld = MatrixInverse(world_matrix);
            per_obj_data._MatrixWorld_Pre = per_obj_data._MatrixWorld;
            SetGlobalBuffer(RenderConstants::kCBufNamePerObject, (u8 *) (&per_obj_data), sizeof(CBufferPerObjectData));
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, mesh->GetVertexBuffer().get());
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer(sub_mesh).get());
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = sub_mesh;
            cmd->_pass_index = 0u;
            PushMaterialState(cmd, material);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u32 instance_count)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, ResolveSkinningVertexBuffer(mesh, per_obj_cb));
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer().get());
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = 0u;
            cmd->_pass_index = 0u;
            PushMaterialState(cmd, material, UINT32_MAX, per_obj_cb);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u32 instance_count)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, ResolveSkinningVertexBuffer(mesh, per_obj_cb));
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer(sub_mesh).get());
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = sub_mesh;
            cmd->_pass_index = 0u;
            PushMaterialState(cmd, material, UINT32_MAX, per_obj_cb);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u16 pass_index, u32 instance_count)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, ResolveSkinningVertexBuffer(mesh, per_obj_cb));
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer(sub_mesh).get());
            cmd->_per_obj_cb = GetBufferHandle(per_obj_cb);
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = sub_mesh;
            cmd->_pass_index = pass_index;
            PushMaterialState(cmd, material, UINT32_MAX, per_obj_cb);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_mat, u16 sub_mesh, u16 pass_index, u32 instance_count)
        {
            CBufferPerObjectData per_obj_data;
            per_obj_data._MatrixWorld = world_mat;
            per_obj_data._MatrixInvWorld = MatrixInverse(world_mat);
            per_obj_data._MatrixWorld_Pre = per_obj_data._MatrixWorld;
            SetGlobalBuffer(RenderConstants::kCBufNamePerObject, (u8 *) (&per_obj_data), sizeof(CBufferPerObjectData));
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, mesh->GetVertexBuffer().get());
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer(sub_mesh).get());
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = sub_mesh;
            cmd->_pass_index = pass_index;
            PushMaterialState(cmd, material);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }
        void DrawMesh(Mesh *mesh, Material *material, const CBufferPerObjectData &per_obj_data, u16 sub_mesh, u16 pass_index, u32 instance_count)
        {
            SetGlobalBuffer(RenderConstants::kCBufNamePerObject, (u8 *) (&per_obj_data), sizeof(CBufferPerObjectData));
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            CaptureVertexBinding(cmd, mesh->GetVertexBuffer().get());
            CaptureIndexBinding(cmd, mesh->GetIndexBuffer(sub_mesh).get());
            cmd->_instance_count = instance_count;
            cmd->_sub_mesh = sub_mesh;
            cmd->_pass_index = pass_index;
            PushMaterialState(cmd, material);
            _commands.emplace_back(cmd);
            _geometry_binding_cache.Commit(*cmd);
            packet_owner.release();
        }


        void DrawProcedural(Material *material, u16 pass_index, u32 vertex_count, u32 instance_count)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_vb = BufferHandle{};
            cmd->_ib = BufferHandle{};
            cmd->_sub_mesh = 0;
            cmd->_pass_index = pass_index;
            cmd->_vertex_count = vertex_count;
            cmd->_instance_count = instance_count;
            PushMaterialState(cmd, material);
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void DrawProceduralIndirect(Material *material, u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset)
        {
            auto cmd = CommandPool::Get().Alloc<CommandDraw>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_vb = BufferHandle{};
            cmd->_ib = BufferHandle{};
            cmd->_sub_mesh = 0;
            cmd->_pass_index = pass_index;
            cmd->_arg_buffer = GetBufferHandle(arg_buffer);
            cmd->_arg_offset = arg_offset;
            if (arg_buffer != nullptr)
            {
                cmd->_argument_owner = std::dynamic_pointer_cast<GPUBuffer>(arg_buffer->SharedFromThis());
                cmd->_argument_version = arg_buffer->CurrentDataVersion();
                cmd->_argument_upload_owner = cmd->_argument_version.PinUploadOwner();
            }
            PushMaterialState(cmd, material);
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y)
        {
            Dispatch(cs, kernel, thread_group_x, thread_group_y, 1u);
        }
        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y, u16 thread_group_z)
        {
            if (!_has_frontend_snapshot_context)
                throw std::logic_error("Dispatch snapshots require an owner-prepared frontend context");
            if (cs == nullptr || !cs->IsKernelValid(kernel))
            {
                LOG_WARNING("CommandBuffer::Dispatch skipped invalid compute shader kernel");
                return;
            }
            auto cmd = CommandPool::Get().Alloc<CommandDispatch>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_cs = GetShaderHandle(cs);
            cmd->_group_num_x = std::max<u16>(1u, thread_group_x);
            cmd->_group_num_y = std::max<u16>(1u, thread_group_y);
            cmd->_group_num_z = std::max<u16>(1u, thread_group_z);
            cmd->_kernel = kernel;
            cmd->_arg_buffer = BufferHandle{};
            cmd->_arg_offset = 0u;
            const FrameTicket ticket = _submission_frame_id != kInvalidRenderingFrameId
                ? FrameTicket{_frame_context._frame_index, _frame_context._frame_slot, _frame_context._slot_epoch} : FrameTicket{};
            cs->CaptureDispatchState(cmd->_kernel, cmd->_bindings, &_command_resources, ticket);
            RetainBindingOwners(cmd->_bindings);
            _commands.emplace_back(cmd);
            packet_owner.release();
        }
        void Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, GPUBuffer *arg_buffer, u16 arg_offset)
        {
            if (!_has_frontend_snapshot_context)
                throw std::logic_error("Dispatch snapshots require an owner-prepared frontend context");
            if (cs == nullptr || !cs->IsKernelValid(kernel))
            {
                LOG_WARNING("CommandBuffer::DispatchIndirect skipped invalid compute shader kernel");
                return;
            }
            auto cmd = CommandPool::Get().Alloc<CommandDispatch>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_cs = GetShaderHandle(cs);
            cmd->_kernel = kernel;
            cmd->_group_num_x = 1u;
            cmd->_group_num_y = 1u;
            cmd->_group_num_z = 1u;
            const FrameTicket ticket = _submission_frame_id != kInvalidRenderingFrameId
                ? FrameTicket{_frame_context._frame_index, _frame_context._frame_slot, _frame_context._slot_epoch} : FrameTicket{};
            cs->CaptureDispatchState(cmd->_kernel, cmd->_bindings, &_command_resources, ticket);
            RetainBindingOwners(cmd->_bindings);
            cmd->_arg_buffer = GetBufferHandle(arg_buffer);
            cmd->_arg_offset = arg_offset;
            if (arg_buffer != nullptr)
            {
                cmd->_argument_owner = std::dynamic_pointer_cast<GPUBuffer>(arg_buffer->SharedFromThis());
                cmd->_argument_version = arg_buffer->CurrentDataVersion();
                cmd->_argument_upload_owner = cmd->_argument_version.PinUploadOwner();
            }
            _commands.emplace_back(cmd);
            packet_owner.release();
        }
        void DispatchRays(RayTracingShader *shader, RayTracingScene *scene, u16 width, u16 height, u16 depth)
        {
            if (!_has_frontend_snapshot_context)
                throw std::logic_error("Dispatch snapshots require an owner-prepared frontend context");
            auto cmd = CommandPool::Get().Alloc<CommandDispatchRays>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_shader = GetShaderHandle(shader);
            cmd->_scene = GetResourceHandle(scene);
            cmd->_w = std::max<u16>(1u, width);
            cmd->_h = std::max<u16>(1u, height);
            cmd->_depth = std::max<u16>(1u, depth);
            if (shader != nullptr)
            {
                const FrameTicket ticket = _submission_frame_id != kInvalidRenderingFrameId
                    ? FrameTicket{_frame_context._frame_index, _frame_context._frame_slot, _frame_context._slot_epoch} : FrameTicket{};
                shader->CaptureDispatchState(scene, cmd->_bindings, &_command_resources, ticket);
                RetainBindingOwners(cmd->_bindings);
            }
            _commands.emplace_back(cmd);
            packet_owner.release();
        }
        void BeginProfiler(const String &name)
        {
            auto cmd = CommandPool::Get().Alloc<CommandProfiler>();
            cmd->_name = name;
            cmd->_is_start = true;
            _commands.emplace_back(cmd);
        }
        void EndProfiler()
        {
            auto cmd = CommandPool::Get().Alloc<CommandProfiler>();
            cmd->_is_start = false;
            _commands.emplace_back(cmd);
        }
        void CopyCounterValue(GPUBuffer *src, GPUBuffer *dst, u32 dst_offset)
        {
            auto cmd = CommandPool::Get().Alloc<CommandCopyCounter>();
            UnsubmittedCommand packet_owner(cmd);
            if (dst != nullptr)
            {
                cmd->_destination_version = dst->CurrentDataVersion();
                cmd->_upload_owner = cmd->_destination_version.PinUploadOwner();
            }
            cmd->_src = GetBufferHandle(src);
            cmd->_dst = GetBufferHandle(dst);
            cmd->_dst_offset = dst_offset;
            _commands.emplace_back(cmd);
            packet_owner.release();
        }
        void SetRenderTargetLoadAction(RenderTexture *tex, ELoadStoreAction action)
        {
            if (tex != nullptr)
                _render_target_load_actions[tex] = action;
        }
        void SetRenderTargetLoadAction(RTHandle handle, ELoadStoreAction action)
        {
            SetRenderTargetLoadAction(g_pRenderTexturePool->Get(handle), action);
        }
        void SetRenderTargetLoadAction(RDG::RGHandle handle, ELoadStoreAction action)
        {
            SetRenderTargetLoadAction(_render_graph->Resolve<RenderTexture>(handle), action);
        }
        ELoadStoreAction GetLoadAction(RenderTexture *tex) const
        {
            if (const auto it = _render_target_load_actions.find(tex); it != _render_target_load_actions.end())
                return it->second;
            return tex != nullptr ? tex->_load_action : ELoadStoreAction::kNotCare;
        }
        void RequireState(GpuResource *res, EResourceState state, u32 sub_res)
        {
            auto cmd = CommandPool::Get().Alloc<CommandRequireResourceState>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_res = GetResourceHandle(res);
            cmd->_state = state;
            cmd->_sub_res = sub_res;
            if (res != nullptr && res->CurrentBufferDataVersion() != nullptr)
            {
                cmd->_buffer_version = *res->CurrentBufferDataVersion();
                cmd->_upload_owner = cmd->_buffer_version.PinUploadOwner();
            }
            _commands.emplace_back(cmd);
            packet_owner.release();
        }
        void RequireAccess(GpuResource *res, const RHI::ResourceAccessDesc &access)
        {
            if (!res) throw std::invalid_argument("Resource access requires a resource");
            if (const auto *error = RHI::ValidateAccess(access)) throw std::invalid_argument(error);
            auto *cmd = CommandPool::Get().Alloc<CommandRequireResourceState>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_res = GetResourceHandle(res);
            cmd->_access = access;
            cmd->_uses_access = true;
            if (const auto *version = res->CurrentBufferDataVersion())
            {
                cmd->_buffer_version = *version;
                cmd->_upload_owner = version->PinUploadOwner();
            }
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void UavBarrier(GpuResource *res)
        {
            auto cmd = CommandPool::Get().Alloc<CommandUavBarrier>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_res = GetResourceHandle(res);
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void ReadbackBuffer(GPUBuffer *buffer, bool is_counter, u32 size, ReadbackCallback callback)
        {
            auto cmd = CommandPool::Get().Alloc<CommandReadBack>();
            UnsubmittedCommand packet_owner(cmd);
            if (buffer != nullptr && !is_counter)
            {
                cmd->_buffer_version = buffer->CurrentDataVersion();
                cmd->_upload_owner = cmd->_buffer_version.PinUploadOwner();
            }
            cmd->_is_buffer = true;
            cmd->_is_counter_value = is_counter;
            cmd->_res = GetResourceHandle(buffer);
            cmd->_size = size;
            cmd->_callback = callback;
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void DestroyGpuResource(GpuResource *resource)
        {
            if (resource == nullptr)
                return;
            throw std::logic_error("Explicit GPU destruction requires a drained owner retirement boundary, not a queued command");
        }

        void BuildAS(RayTracingScene* scene,bool is_update = false)
        {
            if (scene == nullptr)
                throw std::invalid_argument("TLAS build requires a scene");
            auto snapshot = scene->CaptureBuildSnapshot(is_update);
            if (!snapshot)
                return;
            auto cmd = CommandPool::Get().Alloc<CommandBuildAS>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_dst = GetResourceHandle(scene);
            cmd->_src = is_update ? cmd->_dst : GpuResourceHandle{};
            cmd->_scratch_size = 0u;
            cmd->_tlas._build_snapshot = std::move(snapshot);
            cmd->_is_blas = false;
            cmd->_is_update = is_update;
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        void BuildAS(RayTracingGeometry* geometry,bool is_update = false)
        {
            auto cmd = CommandPool::Get().Alloc<CommandBuildAS>();
            UnsubmittedCommand packet_owner(cmd);
            cmd->_dst = GetResourceHandle(geometry);
            cmd->_src = is_update ? cmd->_dst : GpuResourceHandle{};
            cmd->_scratch_size = geometry->GetScratchBufferSize();
            const auto &desc = geometry->GetDesc();
            if (desc._vertex_buffer != nullptr)
            {
                cmd->_vertex_bindings = desc._vertex_buffer->CaptureBindingSnapshot();
                cmd->_vertex_owner = std::dynamic_pointer_cast<VertexBuffer>(desc._vertex_buffer->SharedFromThis());
            }
            for (auto *index_buffer : desc._index_buffer)
            {
                cmd->_index_bindings.emplace_back(index_buffer != nullptr ? index_buffer->CaptureBindingSnapshot() : nullptr);
                cmd->_index_owners.emplace_back(index_buffer != nullptr ? std::dynamic_pointer_cast<IndexBuffer>(index_buffer->SharedFromThis()) : nullptr);
            }
            cmd->_is_blas = true;
            cmd->_is_update = is_update;
            _commands.emplace_back(cmd);
            packet_owner.release();
        }

        bool ReadbackTextureInternal(Texture *texture, const ImageCaptureTextureDesc &texture_desc,
                                     ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id,
                                     u32 capture_index, u64 engine_frame_index,
                                     ImageCaptureReadbackCallback callback)
        {
            if (texture == nullptr)
                return false;
            auto cmd = CommandPool::Get().Alloc<CommandReadBackTexture>();
            if (cmd == nullptr)
                return false;
            UnsubmittedCommand packet_owner(cmd);
            cmd->_res = GetResourceHandle(texture);
            cmd->_all_sub_resources = texture_desc._all_sub_resources;
            cmd->_mip_level = texture_desc._mip_level;
            cmd->_mip_count = texture_desc._mip_count;
            cmd->_array_slice = texture_desc._array_slice;
            cmd->_array_slice_count = texture_desc._array_slice_count;
            cmd->_restore_state = texture_desc._restore_state;
            cmd->_has_explicit_restore_state = texture_desc._has_explicit_restore_state;
            cmd->_session_id = session_id;
            cmd->_readback_id = readback_id;
            cmd->_capture_index = capture_index;
            cmd->_engine_frame_index = engine_frame_index;
            cmd->_callback = std::move(callback);
            _commands.emplace_back(cmd);
            packet_owner.release();
            return true;
        }
        String _name;
        ShaderGlobalResourceSnapshot _global_resource_snapshot;
        Vector<GfxCommand *> _commands;
        GeometryBindingCache _geometry_binding_cache;
        Vector<Ref<GpuResource>> _resource_owners;
        HashMap<ShaderPropertyId, Ref<GpuResource>> _binding_owners;
        FlatPointerSet _resource_owner_ids;
        Array<Rect, RenderConstants::kMaxMRTNum> _viewports;
        RDG::RenderGraph *_render_graph = nullptr;
        // CommandBuffer局部资源，以kPriorityCmd烘焙进draw state snapshot
        HashMap<ShaderPropertyId, CommandResourceBinding> _command_resources;
        HashMap<RenderTexture *, ELoadStoreAction> _render_target_load_actions;
        // 上一次 ResolveCommandBindings 对应的 layout/版本；换 pass 或 command_resources 变化时失效。
        const ShaderBindingLayout *_resolved_command_bindings_layout = nullptr;
        u32 _resolved_command_bindings_version = 0u;
        Vector<Material::ResolvedCommandBinding> _resolved_command_bindings;
        Vector<RTHandle> _leased_temp_rts;
        Vector<RTHandle> _released_temp_rts;
        CommandRenderingStatesData _rendering_states_data;
    };


    CommandBuffer::CommandBuffer(String name)
    {
        Name(name);
        _impl = AL_NEW_TAG(EMemoryTag::kRenderer, Impl, std::move(name));
        _impl->CaptureFrameContext();
    }
    CommandBuffer::~CommandBuffer()
    {
        AL_DELETE(_impl);
    }
    u64 CommandBuffer::SubmissionFrameId() const
    {
        return _impl->_submission_frame_id;
    }

    const RenderFrameContext &CommandBuffer::FrameContext() const
    {
        return _impl->_frame_context;
    }

    void CommandBuffer::SetRenderGraph(RDG::RenderGraph *render_graph)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderGraph(render_graph, Name());
    }
    bool CommandBuffer::IsRenderGraphCommandBuffer() const
    {
        return _impl->_render_graph != nullptr;
    }
    bool CommandBuffer::IsResourceUploadOnly() const
    {
        return !_impl->_render_graph && !_impl->_standalone_allocator && _impl->_released_temp_rts.empty() &&
               std::all_of(_impl->_commands.begin(), _impl->_commands.end(), [](const auto *command)
               {
                   return command != nullptr && command->GetCmdType() == EGpuCommandType::kResourceUpload;
               });
    }
#if AILU_ENABLE_FRAME_DEBUGGER
    void CommandBuffer::SetCapturePassMetadata(const Render::FrameDebugger::CapturePassMetadata &metadata)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _capture_pass_metadata = metadata;
    }
#endif
    void CommandBuffer::RecordNativeCallback(std::function<void(RHICommandBuffer *)> callback)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        if (!callback)
        {
            LOG_ERROR("CommandBuffer::RecordNativeCallback requires a valid callback");
            return;
        }
        if (RendererAPI::GetAPI() != RendererAPI::ERenderAPI::kDirectX12)
        {
            LOG_ERROR("CommandBuffer::RecordNativeCallback is only supported by the DirectX 12 backend");
            return;
        }
        _impl->RecordNativeCallback(std::move(callback));
    }
    void CommandBuffer::Clear()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
#if AILU_ENABLE_FRAME_DEBUGGER
        _capture_pass_metadata = {};
#endif
        _impl->Clear();
        _impl->CaptureFrameContext();
    }
    void CommandBuffer::ClearRenderTarget(Color color, f32 depth, u8 stencil)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ClearRenderTarget(color, depth, stencil);
    }
    void CommandBuffer::ClearRenderTarget(Color c)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ClearRenderTarget(c);
    }
    void CommandBuffer::ClearRenderTarget(f32 depth, u8 stencil)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ClearRenderTarget(depth, stencil);
    }
    void CommandBuffer::ClearRenderTarget(Color *colors, u16 num, f32 depth, u8 stencil)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ClearRenderTarget(colors, num, depth, stencil);
    }
    void CommandBuffer::ClearRenderTarget(Color *colors, u16 num)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ClearRenderTarget(colors, num);
    }

    void CommandBuffer::SetRenderTarget(RenderTexture *color, RenderTexture *depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, depth);
    }
    void CommandBuffer::SetRenderTarget(RenderTexture *color, u16 index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, index);
    }
    void CommandBuffer::SetRenderTarget(RenderTexture *color, RenderTexture *depth, u16 color_index, u16 depth_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, depth, color_index, depth_index);
    }
    void CommandBuffer::SetRenderTargets(const Vector<RenderTexture *> &colors, RenderTexture *depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargets(colors, depth);
    }
    void CommandBuffer::SetRenderTargets(const Vector<RTHandle> &colors, RTHandle depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargets(colors, depth);
    }
    void CommandBuffer::SetRenderTarget(RTHandle color, RTHandle depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, depth);
    }
    void CommandBuffer::SetRenderTarget(RTHandle color, u16 index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, index);
    }
    void CommandBuffer::SetRenderTargets(const Vector<RDG::RGHandle> &colors, RDG::RGHandle depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargets(colors, depth);
    }
    void CommandBuffer::SetRenderTarget(RDG::RGHandle color, RDG::RGHandle depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, depth);
    }
    void CommandBuffer::SetRenderTargetReadOnlyDepth(RDG::RGHandle color, RDG::RGHandle depth)
    {
        _impl->SetRenderTargetReadOnlyDepth(color, depth);
    }
    void CommandBuffer::SetRenderTarget(RDG::RGHandle color, u16 index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTarget(color, index);
    }
    void CommandBuffer::DrawIndexed(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index, u32 index_start, u32 index_num)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawIndexed(vb, ib, per_obj_cb, mat, pass_index, index_start, index_num);
    }
    void CommandBuffer::DrawInstanced(VertexBuffer *vb, ConstantBuffer *per_obj_cb, Material *mat, u16 pass_index, u16 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawInstanced(vb, per_obj_cb, mat, pass_index, instance_count);
    }
    void CommandBuffer::DrawIndexedInstanced(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb,
                                             Material *mat, u16 pass_index, u32 instance_count, u32 start_instance,
                                             u32 index_start, u32 index_num)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawIndexedInstanced(vb, ib, per_obj_cb, mat, pass_index, instance_count, start_instance, index_start,
                                    index_num);
    }
    void CommandBuffer::DrawIndexedIndirect(VertexBuffer *vb, IndexBuffer *ib, ConstantBuffer *per_obj_cb, Material *mat,
                                           u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset,
                                           u32 max_command_count, GPUBuffer *count_buffer, u32 count_offset)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawIndexedIndirect(vb, ib, per_obj_cb, mat, pass_index, arg_buffer, arg_offset, max_command_count,
                                   count_buffer, count_offset);
    }
    void CommandBuffer::SetViewport(Rect viewport)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetViewport(viewport);
    }
    void CommandBuffer::SetScissorRect(Rect rect, u16 index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetScissorRect(rect, index);
    }
    void CommandBuffer::SetStencilReference(u8 reference)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->_stencil_reference = reference;
    }


    RTHandle CommandBuffer::GetTempRT(u16 width, u16 height, String name, ERenderTargetFormat format, bool mipmap_chain, bool linear, bool random_access)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        return _impl->GetTempRT(width, height, name, format, mipmap_chain, linear, random_access);
    }
    void CommandBuffer::ReleaseTempRT(RTHandle handle)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ReleaseTempRT(handle);
    }
    void CommandBuffer::Blit(RTHandle src, RTHandle dst, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, mat, pass_index);
    }
    void CommandBuffer::Blit(Texture *src, RenderTexture *dst, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, mat, pass_index);
    }
    void CommandBuffer::Blit(Texture *src, RenderTexture *dst, u16 src_view_index, u16 dst_view_index, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, src_view_index, dst_view_index, mat, pass_index);
    }
    void CommandBuffer::Blit(RTHandle src, RenderTexture *dst, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, mat, pass_index);
    }
    void CommandBuffer::Blit(Texture *src, RTHandle dst, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, mat, pass_index);
    }
    void CommandBuffer::Blit(const RDG::RGHandle &src, const RDG::RGHandle &dst, Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Blit(src, dst, mat, pass_index);
    }
    void CommandBuffer::DrawFullScreenQuad(Material *mat, u16 pass_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawFullScreenQuad(mat, pass_index);
    }
    void CommandBuffer::SetGlobalBuffer(const String &name, void *data, u64 data_size)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalBuffer(name, data, data_size);
    };
    void CommandBuffer::SetGlobalBuffer(const String &name, ConstantBuffer *buffer)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalBuffer(name, buffer);
    }
    void CommandBuffer::SetGlobalBuffer(const String &name, GPUBuffer *buffer)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalBuffer(name, buffer);
    }

    void CommandBuffer::SetGlobalTexture(const String &name, Texture *tex)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalTexture(name, tex);
    }
    void CommandBuffer::SetGlobalTexture(const String &name, Texture *tex, u16 view_index)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalTexture(name, tex, view_index);
    }
    void CommandBuffer::SetGlobalTexture(const String &name, RTHandle handle)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetGlobalTexture(name, handle);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_matrix, u16 sub_mesh, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh, material, world_matrix, sub_mesh, instance_count);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh, material, per_obj_cb, instance_count);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh,material,per_obj_cb,sub_mesh,instance_count);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, ConstantBuffer *per_obj_cb, u16 sub_mesh, u16 pass_index, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh,material,per_obj_cb,sub_mesh,pass_index,instance_count);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, const Matrix4x4f &world_mat, u16 sub_mesh, u16 pass_index, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh,material,world_mat,sub_mesh,pass_index,instance_count);
    }
    void CommandBuffer::DrawMesh(Mesh *mesh, Material *material, const CBufferPerObjectData &per_obj_data, u16 sub_mesh, u16 pass_index, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawMesh(mesh,material,per_obj_data,sub_mesh,pass_index,instance_count);
    }
    void CommandBuffer::DrawSceneMesh(VertexBuffer *vb, IndexBuffer *ib, Material *material, u16 submesh_index, u16 pass_index,
                                      const CBufferPrimitiveDrawData &draw_data, u32 instance_count,
                                      u32 variant_override_hash)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawSceneMesh(vb, ib, material, submesh_index, pass_index, draw_data, instance_count,
                             variant_override_hash);
    }
    


    void CommandBuffer::DrawProceduralIndirect(Material *material, u16 pass_index, GPUBuffer *arg_buffer, u32 arg_offset)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawProceduralIndirect(material, pass_index, arg_buffer, arg_offset);
    }

    void CommandBuffer::DrawProcedural(Material *material, u16 pass_index, u32 vertex_count, u32 instance_count)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DrawProcedural(material, pass_index, vertex_count, instance_count);
    }

    void CommandBuffer::Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Dispatch(cs, kernel, thread_group_x, thread_group_y);
    }
    void CommandBuffer::Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel, u16 thread_group_x, u16 thread_group_y, u16 thread_group_z)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Dispatch(cs, kernel, thread_group_x, thread_group_y, thread_group_z);
    }
    void CommandBuffer::Dispatch(ComputeShader *cs, ComputeShaderKernelId kernel,GPUBuffer* arg_buffer,u16 arg_offset)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->Dispatch(cs, kernel, arg_buffer, arg_offset);
    }
    void CommandBuffer::BeginProfiler(const String &name)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->BeginProfiler(name);
    }
    void CommandBuffer::EndProfiler()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->EndProfiler();
    }
    void CommandBuffer::CopyCounterValue(GPUBuffer* src,GPUBuffer* dst,u32 dst_offset)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->CopyCounterValue(src, dst, dst_offset);
    }
    void CommandBuffer::SetRenderTargetLoadAction(RenderTexture *tex, ELoadStoreAction action)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargetLoadAction(tex, action);
    }
    void CommandBuffer::SetRenderTargetLoadAction(RTHandle handle, ELoadStoreAction action)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargetLoadAction(handle, action);
    }
    void CommandBuffer::SetRenderTargetLoadAction(RDG::RGHandle handle, ELoadStoreAction action)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->SetRenderTargetLoadAction(handle, action);
    }
    void CommandBuffer::RequireState(GpuResource *res, EResourceState state, u32 sub_res)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->RequireState(res, state, sub_res);
    }
    void CommandBuffer::RequireAccess(GpuResource *res, const RHI::ResourceAccessDesc &access)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->RequireAccess(res, access);
    }

    void CommandBuffer::UavBarrier(GpuResource *res)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->UavBarrier(res);
    }

    void CommandBuffer::BuildAS(RayTracingScene* scene,bool is_update)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->BuildAS(scene, is_update);
    }

    void CommandBuffer::BuildAS(RayTracingGeometry* geometry,bool is_update)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->BuildAS(geometry, is_update);
    }

    void CommandBuffer::DispatchRays(RayTracingShader *shader, RayTracingScene *scene, u16 width, u16 height, u16 depth)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DispatchRays(shader, scene, width, height, depth);
    }

    void CommandBuffer::ReadbackBuffer(GPUBuffer *buffer, bool is_counter, u32 size, ReadbackCallback callback)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->ReadbackBuffer(buffer, is_counter, size, callback);
    }

    bool CommandBuffer::ReadbackTextureInternal(Texture *texture, const ImageCaptureTextureDesc &texture_desc,
                                                 ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id,
                                                 u32 capture_index, u64 engine_frame_index,
                                                 ImageCaptureReadbackCallback callback)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        return _impl->ReadbackTextureInternal(texture, texture_desc, session_id, readback_id, capture_index,
                                              engine_frame_index, std::move(callback));
    }

    void CommandBuffer::DestroyGpuResource(GpuResource *resource)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->DestroyGpuResource(resource);
    }

    Vector<GfxCommand *> CommandBuffer::TakeCommands()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        // Subsequent frontend recording is allowed; it owns a new packet list, independent of the queued group.
        _impl->_last_scene_draw = nullptr;
        _impl->_last_scene_material = nullptr;
        _impl->_geometry_binding_cache.Invalidate();
        return std::exchange(_impl->_commands, {});
    }

    Ref<FrameAllocator> CommandBuffer::TakeSnapshotAllocator()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        auto allocator = std::exchange(_impl->_standalone_allocator, {});
        if (allocator)
            _impl->_frame_context._frame_allocator = nullptr;
        return allocator;
    }

    Vector<RTHandle> CommandBuffer::TakeReleasedTempRTs()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        return _impl->TakeReleasedTempRTs();
    }

    Vector<Ref<GpuResource>> CommandBuffer::TakeResourceOwners()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        // Named binding authoring owners survive TakeCommands; each later group pins its still-bound exact resources again.
        _impl->RetainBindingAuthoringOwners();
        _impl->_resource_owner_ids.Clear();
        return std::exchange(_impl->_resource_owners, {});
    }

    void CommandBuffer::AddDrawSubmissionStats(const CommandRenderingStatesData &stats)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        _impl->_rendering_states_data.Accumulate(stats);
    }

    CommandRenderingStatesData CommandBuffer::TakeRenderingStatesData()
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        auto data = _impl->_rendering_states_data;
        _impl->_rendering_states_data.Reset();
        return data;
    }

    const Vector<GfxCommand *> &CommandBuffer::GetCommands() const
    {
        return _impl->_commands;
    }

    void CommandBuffer::ProcessCommandsForImmediateRecording(GraphicsContext &context, RHICommandBuffer *recording)
    {
        [[maybe_unused]] auto mutation_scope = _impl->GuardMutation();
        for (auto *command: _impl->_commands) context.ProcessGpuCommand(command, recording);
    }

    #pragma endregion 

    void RHICommandBufferPool::Init()
    {
        s_pRHICommandBufferPool = AL_NEW_TAG(EMemoryTag::kRenderer, RHICommandBufferPool);
        for (int i = 0; i < kInitialPoolSize; i++)
        {
            Ref<RHICommandBuffer> cmd = nullptr;
            if (RendererAPI::GetAPI() == RendererAPI::ERenderAPI::kDirectX12)
            {
                try
                {
                    cmd = MakeRef<RHI::DX12::D3DCommandBuffer>("noname",ECommandBufferType::kCommandBufTypeDirect);
                }
                catch (...)
                {
                    GraphicsContext::Get().ReportDeviceRemoval("Initial command buffer creation failed; see native operation/HRESULT marker");
                    throw;
                }
            }
            else
            {
                AL_ASSERT(true);
            }
            s_pRHICommandBufferPool->_cmd_buffers.emplace_back(true, cmd);
        }
    }
    void RHICommandBufferPool::Shutdown()
    {
        AL_DELETE(s_pRHICommandBufferPool);
    }
    Ref<RHICommandBuffer> RHICommandBufferPool::Get(const String &name, ECommandBufferType type)
    {
        auto &pool = *s_pRHICommandBufferPool;
        auto &context = GraphicsContext::Get();
        for (;;)
        {
            // Never turn a lost-device completion sentinel into another native allocator/list creation.
            if (context.GetFenceValueGPU() == std::numeric_limits<u64>::max())
            {
                context.ReportDeviceRemoval("Command pool acquire observed device-removal fence sentinel");
                throw std::runtime_error("GPU device removal is not command buffer completion");
            }
            Ref<RHICommandBuffer> cmd_buf;
            u64 wait_fence = 0u;
            {
                std::unique_lock<std::mutex> lock(pool._mutex);
                for (auto &entry : pool._cmd_buffers)
                {
                    auto &[available, candidate] = entry;
                    if (available && candidate->GetCommandBufferType() == type && candidate->IsReady())
                    {
                        available = false;
                        cmd_buf = candidate;
                        break;
                    }
                }

                // IsReady queries can observe a later device loss. Recheck before either growing or waiting.
                const u64 completed_fence = !cmd_buf ? context.GetFenceValueGPU() : 0u;
                if (!cmd_buf && completed_fence == std::numeric_limits<u64>::max())
                {
                    lock.unlock();
                    context.ReportDeviceRemoval("Command pool growth/wait observed device-removal fence sentinel");
                    throw std::runtime_error("GPU device removal is not command buffer completion");
                }
                if (!cmd_buf && pool._cmd_buffers.size() < pool.kMaximumPoolSize)
                {
                    const char *diagnostics = std::getenv("AILU_DX12_UPLOAD_DIAGNOSTICS");
                    if (diagnostics != nullptr && std::string_view(diagnostics) == "1")
                    {
                        size_t matching = 0u, available_count = 0u, ready = 0u, pending = 0u, checked_out = 0u, unstamped = 0u;
                        u64 oldest_pending = std::numeric_limits<u64>::max();
                        for (const auto &[available, candidate] : pool._cmd_buffers)
                        {
                            if (candidate->GetCommandBufferType() != type)
                                continue;
                            ++matching;
                            if (!available)
                            {
                                ++checked_out;
                                continue;
                            }
                            ++available_count;
                            const u64 candidate_fence = candidate->GetCompletionFenceValue();
                            if (candidate->IsReady())
                                ++ready;
                            else if (candidate_fence != 0u && candidate_fence > completed_fence)
                            {
                                ++pending;
                                oldest_pending = std::min(oldest_pending, candidate_fence);
                            }
                            else
                                ++unstamped;
                        }
                        const auto budget = context.QueryDxgiVideoMemoryStats();
                        LOG_INFO("[RHICommandPoolGrow] owner='{}' type={} pool_size={} pool_cap={} matching={} available={} ready={} "
                                 "pending={} checked_out={} unstamped={} completed_fence={} cpu_fence={} oldest_pending={} "
                                 "dxgi_available={} local_usage={} local_budget={} nonlocal_usage={} nonlocal_budget={}",
                                 name, static_cast<u32>(type), pool._cmd_buffers.size(), pool.kMaximumPoolSize, matching, available_count,
                                 ready, pending, checked_out, unstamped, completed_fence, context.GetFenceValueCPU(),
                                 oldest_pending == std::numeric_limits<u64>::max() ? 0u : oldest_pending, budget._available,
                                 budget._local_current_usage_bytes, budget._local_budget_bytes,
                                 budget._non_local_current_usage_bytes, budget._non_local_budget_bytes);
                    }
                    if (context.GetFenceValueGPU() == std::numeric_limits<u64>::max())
                    {
                        lock.unlock();
                        context.ReportDeviceRemoval("Command pool pre-create observed device-removal fence sentinel");
                        throw std::runtime_error("GPU device removal is not command buffer completion");
                    }
                    try
                    {
                        if (RendererAPI::GetAPI() == RendererAPI::ERenderAPI::kDirectX12)
                            cmd_buf = MakeRef<RHI::DX12::D3DCommandBuffer>(name, type);
                        else
                            AL_ASSERT(true);
                    }
                    catch (...)
                    {
                        lock.unlock();
                        context.ReportDeviceRemoval("Command pool native creation failed; see native operation/HRESULT marker");
                        throw;
                    }
                    pool._cmd_buffers.emplace_back(false, cmd_buf);
                }
                else if (!cmd_buf)
                {
                    u64 oldest_fence = std::numeric_limits<u64>::max();
                    size_t oldest_index = pool._cmd_buffers.size();
                    for (size_t index = 0u; index < pool._cmd_buffers.size(); ++index)
                    {
                        auto &[available, candidate] = pool._cmd_buffers[index];
                        if (!available || candidate->GetCommandBufferType() != type)
                            continue;
                        const u64 candidate_fence = candidate->GetCompletionFenceValue();
                        if (candidate_fence > completed_fence && candidate_fence < oldest_fence)
                        {
                            oldest_fence = candidate_fence;
                            oldest_index = index;
                        }
                    }
                    if (oldest_index == pool._cmd_buffers.size())
                    {
                        throw std::runtime_error(
                            "RHI command buffer pool is at capacity with no safely waitable submitted buffer");
                    }

                    auto &[available, candidate] = pool._cmd_buffers[oldest_index];
                    available = false;
                    cmd_buf = candidate;
                    wait_fence = oldest_fence;
                }
            }

            if (wait_fence != 0u)
            {
                try
                {
                    GraphicsContext::Get().WaitForFence(wait_fence);
                }
                catch (...)
                {
                    std::lock_guard<std::mutex> lock(pool._mutex);
                    for (auto &[available, candidate] : pool._cmd_buffers)
                        if (candidate == cmd_buf)
                        {
                            available = true;
                            break;
                        }
                    throw;
                }
                if (!cmd_buf->IsReady())
                    throw std::runtime_error("RHI command buffer fence wait returned before the buffer became ready");
            }

            cmd_buf->Name(name);
            cmd_buf->Clear();
            return cmd_buf;
        }
    }
    void RHICommandBufferPool::Release(Ref<RHICommandBuffer> &cmd)
    {
        if (!cmd)
            return;
        auto &pool = *s_pRHICommandBufferPool;
        {
            std::unique_lock<std::mutex> lock(pool._mutex);
            const auto found = std::find_if(pool._cmd_buffers.begin(), pool._cmd_buffers.end(), [&cmd](const auto &entry)
            {
                return std::get<1>(entry) == cmd;
            });
            if (found == pool._cmd_buffers.end())
                return;
            std::get<0>(*found) = false;
        }
        // If cancellation fails, leave the list unavailable so it cannot be recorded again.
        cmd->CancelRecording();
        {
            std::lock_guard<std::mutex> lock(pool._mutex);
            for (auto &[available, candidate] : pool._cmd_buffers)
                if (candidate == cmd)
                {
                    available = true;
                    break;
            }
        }
    }

    void RHICommandBufferPool::ReleaseCompletedTrackedResources()
    {
        auto &pool = *s_pRHICommandBufferPool;
        Vector<Ref<RHICommandBuffer>> ready_buffers;
        {
            std::lock_guard lock(pool._mutex);
            for (auto &[available, cmd_buf] : pool._cmd_buffers)
            {
                if (available && cmd_buf->IsReady())
                    ready_buffers.emplace_back(cmd_buf);
            }
        }

        // NewFrame and queue submission can collect concurrently. Snapshotting candidates must not reserve every free list
        // and make another recorder mistake temporary retirement for a genuinely exhausted pool.
        for (const auto &cmd_buf : ready_buffers)
        {
            bool claimed = false;
            {
                std::lock_guard lock(pool._mutex);
                for (auto &[available, candidate] : pool._cmd_buffers)
                {
                    if (candidate == cmd_buf)
                    {
                        // Another recorder/collector may have used this candidate since the snapshot.
                        if (available && candidate->IsReady())
                        {
                            available = false;
                            claimed = true;
                        }
                        break;
                    }
                }
            }
            if (!claimed)
                continue;
            // No pool lock spans owner destruction. A failed cleanup pins only this claimed list, as before.
            cmd_buf->ReleaseTrackedResources();
            {
                std::lock_guard lock(pool._mutex);
                for (auto &[available, candidate] : pool._cmd_buffers)
                {
                    if (candidate == cmd_buf)
                    {
                        available = true;
                        break;
                    }
                }
            }
        }
    }
}// namespace Ailu
