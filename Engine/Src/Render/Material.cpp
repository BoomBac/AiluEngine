#include "Render/DrawSubmissionRegistry.h"
#include <limits>
#include <algorithm>
#include <set>
#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#include "Render/RenderTexturePool.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/Buffer.h"
#include "Render/Texture.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Render/GraphicsContext.h"
#include "Render/LegacySampler.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/FrameAllocator.h"
#include "Render/FrameResource.h"
#include "Render/RenderingStates.h"
#include "pch.h"
#include <iosfwd>
#include <cstdlib>
#include <stdexcept>

namespace Ailu::Render
{
    Material::PropertyBlock::~PropertyBlock()
    {
        if (_data)
        {
            AL_FREE(_data);
        }
    }

    ShaderPropertyId Material::SurfacePropertyId()
    {
        return ShaderPropertyRegistry::Get().Intern("_surface");
    }

    void Material::SetTextureGuid(const String &name, const Guid &guid)
    {
        const auto previous = _texture_guids.find(name);
        if (previous == _texture_guids.end() || previous->second != guid)
            ValidateAssetBinding(guid);
        _texture_guids[name] = guid;
        UpdateTextureHandle(ShaderPropertyRegistry::Get().Intern(name), guid);
    }

    CpuPayloadUsage Material::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Persistent pass blocks and cached values; excludes binding/STL metadata, references and frame/upload pools");
        for (const auto &block : _property_blocks)
        {
            if (block._data == nullptr) continue;
            usage.AddBytes(block._size, block._size);
        }
        for (const auto &[property_id, value] : _property_values)
        {
            usage.AddVector(value._data);
        }
        return usage;
    }

    Material::Material(Shader *shader, String name) : Material(shader, std::move(name), true) {}

    Material::Material(Shader *shader, String name, bool acquire_residency) : _p_shader(shader)
    {
        //AL_ASSERT(s_total_material_num < RenderConstants::kMaxMaterialDataCount);
        _name = name;
        _shader_ref = shader != nullptr ? std::static_pointer_cast<Shader>(shader->SharedFromThis()) : nullptr;
        _active_shader_ref = _shader_ref;
        _p_active_shader = _p_shader;
        const Guid shader_guid = AssetSystem::Get().GetAssetGuid(_p_shader);
        if (!shader_guid.IsEmpty())
        {
            _shader_guid = shader_guid;
            UpdateShaderHandle(acquire_residency);
        }
        else
        {
            _shader_guid = Guid::EmptyGuid();
            _shader_handle = {};
            _shader_pin.Reset();
            _shader_pin_guid = Guid::EmptyGuid();
        }
        if (_p_active_shader != nullptr)
        {
            Construct(true);
            _p_active_shader->AddMaterialRef(this);
        }
        CaptureRegistryLifetime();
        ++s_total_material_num;
    }

    Material &Material::operator=(const Material &other)
    {
        if (this == &other)
            return *this;
        Material copy(other);
        return *this = std::move(copy);
    }

    Material &Material::operator=(Material &&other) noexcept
    {
        if (this == &other)
            return *this;
        MoveAssetResidency(other);
        _asset_registry_lifetime = std::move(other._asset_registry_lifetime);
        _resolved_publication_epoch = other._resolved_publication_epoch;
        if (_p_active_shader != nullptr)
            _p_active_shader->RemoveMaterialRef(this);
        _name = other._name;
        _shader_ref = std::move(other._shader_ref);
        _active_shader_ref = std::move(other._active_shader_ref);
        _p_shader = other._p_shader;
        _p_active_shader = other._p_active_shader;
        if (_p_active_shader != nullptr)
        {
            _p_active_shader->RemoveMaterialRef(&other);
            _p_active_shader->AddMaterialRef(this);
        }
        _shader_guid = other._shader_guid;
        _shader_handle = other._shader_handle;
        _shader_pin = std::move(other._shader_pin);
        _shader_pin_guid = other._shader_pin_guid;
        _texture_guids = std::move(other._texture_guids);
        _texture_handles_by_id = std::move(other._texture_handles_by_id);
        _texture_pins = std::move(other._texture_pins);
        _texture_pin_guids = std::move(other._texture_pin_guids);
        _standard_pass_index = other._standard_pass_index;
        _render_queue = other._render_queue;
        _mat_cbuf_per_pass_size = other._mat_cbuf_per_pass_size;
        _pass_variants = std::move(other._pass_variants);
        _all_keywords = std::move(other._all_keywords);
        _property_values = std::move(other._property_values);
        _properties = std::move(other._properties);
        _prop_views = std::move(other._prop_views);
        _property_blocks = std::move(other._property_blocks);
        _binding_cache.clear();
        _draw_submission_cache.clear();
        _shadow_variant_cache.clear();
        for (auto &cache : _frame_property_block_cache)
            cache = {};
        _texture_sampling = std::move(other._texture_sampling);
        _bind_textures_by_id = std::move(other._bind_textures_by_id);
        _bind_buffers_by_id = std::move(other._bind_buffers_by_id);
        _common_uint_property = std::move(other._common_uint_property);
        _common_uint_cache.clear();
        _common_uint_cache_dirty = true;
        _common_float_property = std::move(other._common_float_property);
        _common_vector_property = std::move(other._common_vector_property);
        _cull_mode = other._cull_mode;
        _surface = other._surface;
        _material_id = other._material_id;
        _sampler_mask_offset = other._sampler_mask_offset;
        _material_id_offset = other._material_id_offset;
        _sampler_mask = other._sampler_mask;
        _is_standard_lit = other._is_standard_lit;
        _has_standard_texture_bindings = other._has_standard_texture_bindings;
        _property_data_version = other._property_data_version;
        _resource_binding_version = other._resource_binding_version;
        _draw_state_version = other._draw_state_version;
        _asset_reference_version.store(other._asset_reference_version.load(std::memory_order_relaxed), std::memory_order_relaxed);
        _resolved_asset_reference_version = other._resolved_asset_reference_version;
        other._p_shader = nullptr;
        other._p_active_shader = nullptr;
        return *this;
    }

    Material::Material(const Material &other) : Material(other._p_shader, other._name, false)
    {
        CopyAssetResidency(other);
        if (_p_active_shader != other._p_active_shader)
        {
            if (_p_active_shader != nullptr)
                _p_active_shader->RemoveMaterialRef(this);
            _active_shader_ref = other._active_shader_ref;
            _p_active_shader = other._p_active_shader;
            if (_p_active_shader != nullptr)
                _p_active_shader->AddMaterialRef(this);
        }
        _shader_ref = other._shader_ref;
        _active_shader_ref = other._active_shader_ref;
        _shader_guid = other._shader_guid;
        _shader_handle = other._shader_handle;
        _shader_pin = other._shader_pin;
        _shader_pin_guid = other._shader_pin_guid;
        _texture_guids = other._texture_guids;
        _texture_handles_by_id = other._texture_handles_by_id;
        _texture_pins = other._texture_pins;
        _texture_pin_guids = other._texture_pin_guids;
        _standard_pass_index = other._standard_pass_index;
        _render_queue = other._render_queue;
        _mat_cbuf_per_pass_size = other._mat_cbuf_per_pass_size;
        _all_keywords = other._all_keywords;
        _property_values = other._property_values;
        _common_uint_property = other._common_uint_property;
        _common_uint_cache.clear();
        _common_uint_cache_dirty = true;
        _common_float_property = other._common_float_property;
        _common_vector_property = other._common_vector_property;
        _cull_mode = other._cull_mode;
        _surface = other._surface;
        _material_id = other._material_id;
        _sampler_mask_offset = other._sampler_mask_offset;
        _material_id_offset = other._material_id_offset;
        _sampler_mask = other._sampler_mask;
        _is_standard_lit = other._is_standard_lit;
        _has_standard_texture_bindings = other._has_standard_texture_bindings;
        _texture_sampling = other._texture_sampling;
        _bind_textures_by_id = other._bind_textures_by_id;
        _bind_buffers_by_id = other._bind_buffers_by_id;

        _properties.clear();
        _property_blocks.clear();
        Construct(false);
        _standard_pass_index = other._standard_pass_index;
        _render_queue = other._render_queue;
        _property_data_version = other._property_data_version;
        _resource_binding_version = other._resource_binding_version;
        _draw_state_version = other._draw_state_version;
    }
    Material::Material(Material &&other)
    {
        _name = std::move(other._name);
        _shader_ref = std::move(other._shader_ref);
        _active_shader_ref = std::move(other._active_shader_ref);
        _p_shader = other._p_shader;
        _p_active_shader = other._p_active_shader;
        if (_p_active_shader != nullptr)
        {
            _p_active_shader->RemoveMaterialRef(&other);
            _p_active_shader->AddMaterialRef(this);
        }
        _shader_guid = other._shader_guid;
        _shader_handle = other._shader_handle;
        _shader_pin = std::move(other._shader_pin);
        _shader_pin_guid = other._shader_pin_guid;
        _texture_guids = std::move(other._texture_guids);
        _texture_handles_by_id = std::move(other._texture_handles_by_id);
        _texture_pins = std::move(other._texture_pins);
        _texture_pin_guids = std::move(other._texture_pin_guids);
        _standard_pass_index = other._standard_pass_index;
        _render_queue = other._render_queue;
        _mat_cbuf_per_pass_size = other._mat_cbuf_per_pass_size;
        _pass_variants = std::move(other._pass_variants);
        _all_keywords = std::move(other._all_keywords);
        _property_values = std::move(other._property_values);
        _properties = std::move(other._properties);
        _prop_views = std::move(other._prop_views);
        _property_blocks = std::move(other._property_blocks);
        ResetMaterialCaches();
        _texture_sampling = std::move(other._texture_sampling);
        _bind_textures_by_id = std::move(other._bind_textures_by_id);
        _bind_buffers_by_id = std::move(other._bind_buffers_by_id);
        _common_uint_property = std::move(other._common_uint_property);
        _common_uint_cache.clear();
        _common_uint_cache_dirty = true;
        _common_float_property = std::move(other._common_float_property);
        _common_vector_property = std::move(other._common_vector_property);
        _cull_mode = other._cull_mode;
        _surface = other._surface;
        _material_id = other._material_id;
        _sampler_mask_offset = other._sampler_mask_offset;
        _material_id_offset = other._material_id_offset;
        _sampler_mask = other._sampler_mask;
        _is_standard_lit = other._is_standard_lit;
        _has_standard_texture_bindings = other._has_standard_texture_bindings;
        _property_data_version = other._property_data_version;
        _resource_binding_version = other._resource_binding_version;
        _draw_state_version = other._draw_state_version;
        MoveAssetResidency(other);
        _asset_registry_lifetime = std::move(other._asset_registry_lifetime);
        _resolved_publication_epoch = other._resolved_publication_epoch;
        _asset_reference_version.store(other._asset_reference_version.load(std::memory_order_relaxed),
                                       std::memory_order_relaxed);
        _resolved_asset_reference_version = other._resolved_asset_reference_version;
        other._p_shader = nullptr;
        other._p_active_shader = nullptr;
        ++s_total_material_num;
    }

    Material::~Material()
    {
#if defined(_DEBUG)
        if (std::getenv("AILU_MATERIAL_LIFETIME_DIAGNOSTICS") != nullptr)
            LOG_INFO("MaterialLifetime destroy name={} object={}", _name, static_cast<void*>(this));
#endif
        if (_p_active_shader != nullptr)
            _p_active_shader->RemoveMaterialRef(this);
        --s_total_material_num;
    }

    void Material::ValidateAssetBinding(const Guid &guid, const Object *exact) const
    {
        if (guid.IsEmpty() && exact == nullptr)
            return;
        auto *resources = AssetSystem::TryGet();
        if (resources && resources->Database().IsOwnerThread())
            resources->ValidateResidencyBinding(*this, guid, exact);
    }

    void Material::CaptureRegistryLifetime()
    {
        _asset_registry_lifetime = AssetSystem::Get().GetAssetRegistry().GetLifetime();
    }

    void Material::UpdateShaderHandle(bool acquire_residency)
    {
        CaptureRegistryLifetime();
        MarkAssetReferencesDirty();
        auto &resources = AssetSystem::Get();
        const bool same_identity = _shader_pin_guid == _shader_guid;
        if (_shader_guid.IsEmpty())
        {
            _shader_handle = {};
            _shader_pin.Reset();
            _shader_pin_guid = Guid::EmptyGuid();
            return;
        }
        if (acquire_residency && (!same_identity || !_shader_pin))
        {
            // New persistent binding demand is owner-only. Recording workers only copy existing demand or use exact draw snapshots.
            if (!resources.Database().IsOwnerThread())
            {
                // A transient worker-created material owns this exact Shader; it cannot create or follow a new persistent demand.
                _shader_pin.Reset();
                _shader_pin_guid = Guid::EmptyGuid();
                _shader_handle = {};
                return;
            }
            _shader_pin = resources.PinAsset(_shader_guid, EAssetPinReason::kDependency);
            _shader_pin_guid = _shader_guid;
        }
        if (!same_identity || !_shader_handle.IsValid())
            _shader_handle = resources.GetHandle<Shader>(_shader_guid);
    }

    void Material::UpdateTextureHandle(ShaderPropertyId property_id, const Guid &guid, bool mark_changed)
    {
        CaptureRegistryLifetime();
        if (mark_changed)
            MarkAssetReferencesDirty();
        if (guid.IsEmpty())
        {
            _texture_handles_by_id.erase(property_id);
            _texture_pins.erase(property_id);
            _texture_pin_guids.erase(property_id);
            return;
        }
        auto &resources = AssetSystem::Get();
        const auto previous = _texture_pin_guids.find(property_id);
        const bool same_identity = previous != _texture_pin_guids.end() && previous->second == guid;
        if (!same_identity || !_texture_pins.contains(property_id) || !_texture_pins.at(property_id))
        {
            if (!resources.Database().IsOwnerThread())
            {
                // Transient render/UI binding: its exact Ref and command snapshot own this version, with no new worker pin or IO.
                _texture_handles_by_id.erase(property_id);
                _texture_pins.erase(property_id);
                _texture_pin_guids.erase(property_id);
                return;
            }
            _texture_pins[property_id] = resources.PinAsset(guid, EAssetPinReason::kDependency);
            _texture_pin_guids[property_id] = guid;
        }
        if (!same_identity || !_texture_handles_by_id.contains(property_id) || !_texture_handles_by_id.at(property_id).IsValid())
            _texture_handles_by_id[property_id] = resources.GetHandle<Texture>(guid);
    }

    Material::AssetSnapshot Material::CaptureAssetSnapshots() const
    {
        AssetSnapshot snapshot;
        auto *resources = AssetSystem::TryGet();
        if (resources == nullptr)
        {
            return snapshot;
        }
        Vector<AssetHandleBase> handles;
        handles.reserve(1u + _texture_handles_by_id.size());
        handles.emplace_back(_shader_handle);
        for (const auto &[property_id, handle] : _texture_handles_by_id)
        {
            handles.emplace_back(handle);
        }
        const auto resolved = resources->GetAssetRegistry().ResolveGroup(handles);
        snapshot._shader = std::dynamic_pointer_cast<Shader>(resolved.front()._object);
        snapshot._shader_revision = resolved.front()._state._revision;
        size_t index = 1u;
        for (const auto &[property_id, handle] : _texture_handles_by_id)
        {
            const auto &entry = resolved[index++];
            Ref<Texture> texture = std::dynamic_pointer_cast<Texture>(entry._object);
            if (texture != nullptr)
            {
                snapshot._texture_revisions[property_id] = entry._state._revision;
                snapshot._textures[property_id] = std::move(texture);
            }
        }
        return snapshot;
    }

    void Material::RefreshAssetReferencesImpl(u32 version, u64 epoch)
    {
        AssetSnapshot snapshot = CaptureAssetSnapshots();
        if (snapshot._shader != nullptr && snapshot._shader.get() != _p_shader)
            ChangeShader(snapshot._shader.get());

        for (const auto &[property_id, texture]: snapshot._textures)
        {
            auto bound_texture = _bind_textures_by_id.find(property_id);
            if (bound_texture == _bind_textures_by_id.end() || bound_texture->second != texture)
                SetTexture(property_id, texture.get());
        }
        // 在标记“已解析”版本之前重新读取：解析期间新发布的资产保持待处理状态，
        // 由下一次 RefreshAssetReferences 处理，不会被这次解析吞掉。
        const u32 latest_version = _asset_reference_version.load(std::memory_order_relaxed);
        _resolved_asset_reference_version = latest_version == version ? version : version + 1u;
        _resolved_publication_epoch = epoch;
    }

    void Material::ApplyResolvedResource(BindState &state, const ResolvedResourceBinding &binding,
                                         GpuResource *resource, u16 priority)
    {
        const bool null_buffer = resource == nullptr &&
            (binding._resource_type == EBindResDescType::kBuffer || binding._resource_type == EBindResDescType::kRWBuffer);
        if (resource == nullptr && !null_buffer)
            return;
        if (resource != nullptr && !IsShaderResourceTypeCompatible(resource, binding._resource_type))
            throw std::invalid_argument("Material resource type does not match shader reflection");
        // 优先级数字越小越优先（Global < Cmd < Local）
        if (state._bind_res_priority[binding._bind_slot] > priority)
            return;
        state._bind_res[binding._bind_slot] = resource;
        state._bind_res_type[binding._bind_slot] = binding._resource_type;
        state._bind_res_priority[binding._bind_slot] = priority;
        if (null_buffer) state._bind_addi_info[binding._bind_slot] = {};
        state._max_bind_slot = std::max<u16>(state._max_bind_slot, binding._bind_slot);
    }

    void Material::ApplyGlobalBindings(BindingCacheEntry &cache, const ShaderGlobalResourceSnapshot &global_resources)
    {
        auto &state = cache._state;
        for (const auto &resolved_binding : cache._global_res_bindings)
        {
            // 只有该槽位仍由全局层占有时才回退，避免清掉材质本地/命令级覆盖
            if (state._bind_res_priority[resolved_binding._bind_slot] <= PipelineResource::kPriorityGlobal)
            {
                state._bind_res[resolved_binding._bind_slot] = nullptr;
                state._bind_res_type[resolved_binding._bind_slot] = EBindResDescType::kUnknown;
                state._bind_res_priority[resolved_binding._bind_slot] = 0u;
                state._bind_addi_info[resolved_binding._bind_slot] = {};
            }
            const auto it = global_resources._resources.find(resolved_binding._property_id);
            if (it != global_resources._resources.end())
                ApplyResolvedResource(state, resolved_binding, it->second._resource, PipelineResource::kPriorityGlobal);
        }
    }

    MaterialDrawState Material::CaptureDrawState(u16 pass_index, u32 frame_slot, u64 frame_count, FrameAllocator &allocator,
                                                 const ShaderGlobalResourceSnapshot &global_resources,
                                                 const Vector<ResolvedCommandBinding> *command_resources,
                                                 CommandRenderingStatesData *statistics,
                                                 u32 variant_override_hash, u64 slot_epoch, bool persistent_upload,
                                                 const ResolvedCommandBinding *direct_per_obj_override)
    {
        if (_p_active_shader == nullptr || pass_index >= _pass_variants.size())
            return {};
        AL_ASSERT(pass_index < _pass_variants.size());
        const auto variant_hash = variant_override_hash == UINT32_MAX
            ? _pass_variants[pass_index]._variant_hash : variant_override_hash;
        const ShaderBindingLayout *binding_layout = _p_active_shader->GetBindingLayout(pass_index, variant_hash);
        const u32 layout_version = binding_layout == nullptr ? 0u : binding_layout->Version();
        // 同一 Material + pass 只保留一份 binding 缓存：pass 的 active variant 由
        // _pass_variants[pass_index]._variant_hash 唯一确定。缓存中的材质/全局绑定状态不含任何
        // command 级覆盖，每次 Draw 只读取它的副本再合并本 draw 的 command_resources。
        // 该缓存由 render 线程独占（RenderGraph::Execute 串行录制）；若后续引入并行录制，
        // 需要为每个 entry 加锁或改为 per-recording-thread 缓存。
        if (_binding_cache.size() != _pass_variants.size())
            _binding_cache.resize(_pass_variants.size());
        BindingCacheEntry &cache = _binding_cache[pass_index];
        const auto &global_res_registry = global_resources;
        const bool global_layout_changed = !cache._valid || cache._global_res_layout_version != global_res_registry._layout_version;
        const bool global_binding_changed = !cache._valid || cache._global_res_binding_version != global_res_registry._binding_version;

        u32 material_binding_invalid_reasons = 0u;
        if (cache._resource_binding_version != _resource_binding_version)
            material_binding_invalid_reasons |= 1u << 0u;
        if (cache._layout_version != layout_version)
            material_binding_invalid_reasons |= 1u << 1u;
        if (cache._variant_hash != variant_hash)
            material_binding_invalid_reasons |= 1u << 2u;
        if (global_layout_changed)
            material_binding_invalid_reasons |= 1u << 3u;
        if (global_binding_changed)
            material_binding_invalid_reasons |= 1u << 4u;
        // 需要重新解析材质本地资源/全局表的完整重建条件；仅有 global binding version
        // 变化时只更新缓存的全局资源指针，不重复做 property -> slot 解析。
        const bool needs_full_rebuild = !cache._valid || (material_binding_invalid_reasons & ~(1u << 4u)) != 0u;
        const bool cache_hit = cache._valid && material_binding_invalid_reasons == 0u;

        if (cache_hit)
        {
            if (statistics != nullptr) ++statistics->MaterialBindingCacheHitCount;
        }
        else if (!needs_full_rebuild)
        {
            if (statistics != nullptr) ++statistics->MaterialBindingGlobalUpdateCount;
            ApplyGlobalBindings(cache, global_res_registry);
        }
        else
        {
            if (statistics != nullptr) ++statistics->MaterialBindingResolveCount;
            auto resolve_resource = [&](ShaderPropertyId property_id, ResolvedResourceBinding &out_binding)
            {
                if (binding_layout == nullptr)
                    return false;
                const auto *layout_binding = binding_layout->Find(property_id);
                if (layout_binding == nullptr || layout_binding->_bind_slot < 0 || layout_binding->_bind_slot >= 32)
                    return false;
                out_binding._property_id = property_id;
                out_binding._bind_slot = static_cast<u8>(layout_binding->_bind_slot);
                out_binding._resource_type = layout_binding->_resource_type;
                return true;
            };
            auto &state = cache._state;
            state._pass_index = pass_index;
            state._max_bind_slot = 0u;
            state._variant_hash = variant_hash;
            state._bind_res.fill(nullptr);
            state._bind_res_type.fill(EBindResDescType::kUnknown);
            state._bind_res_priority.fill(0u);
            for (const auto &[property_id, texture] : _bind_textures_by_id)
            {
                ResolvedResourceBinding resolved_binding;
                if (resolve_resource(property_id, resolved_binding))
                    ApplyResolvedResource(state, resolved_binding, texture.get(), PipelineResource::kPriorityLocal);
            }
            for (const auto &[property_id, buffer] : _bind_buffers_by_id)
            {
                ResolvedResourceBinding resolved_binding;
                if (resolve_resource(property_id, resolved_binding))
                    ApplyResolvedResource(state, resolved_binding, buffer, PipelineResource::kPriorityLocal);
            }
            if (global_layout_changed || cache._layout_version != layout_version || cache._variant_hash != variant_hash ||
                cache._global_res_bindings.empty())
            {
                cache._global_res_bindings.clear();
                for (const auto &it : global_res_registry._resources)
                {
                    ResolvedResourceBinding resolved_binding;
                    // 全局表可能含有超出绑定槽范围的条目；旧实现同样不会让它生效，
                    // 但写入 state 会越界，因此这里必须挡掉。
                    if (!resolve_resource(it.first, resolved_binding))
                        continue;
                    if (resolved_binding._bind_slot >= 32u)
                        continue;
                    cache._global_res_bindings.emplace_back(resolved_binding);
                }
            }
            ApplyGlobalBindings(cache, global_res_registry);
            const auto &pass_variant = _p_active_shader->_passes[pass_index]._variants.at(variant_hash);
            cache._cbuf_bind_slot = pass_variant._per_mat_buf_bind_slot;
            cache._valid = true;
        }

        cache._resource_binding_version = _resource_binding_version;
        cache._layout_version = layout_version;
        cache._variant_hash = variant_hash;
        cache._global_res_layout_version = global_res_registry._layout_version;
        cache._global_res_binding_version = global_res_registry._binding_version;

        // Command overrides belong to this draw; reference the cached state without copying its 32-slot arrays.
        const BindState &state = cache._state;
        Array<const ResolvedCommandBinding *, 32u> command_overrides{};
        u16 max_bind_slot = state._max_bind_slot;
        const auto apply_command_override = [&](const ResolvedCommandBinding &resolved)
        {
            if (!resolved._is_ok || resolved._binding._resource == nullptr)
                return;
            const u16 slot = static_cast<u16>(resolved._bind_slot);
            if (slot >= 32u) throw std::invalid_argument("Material command binding slot exceeds snapshot capacity");
            const auto declaration_type = static_cast<EBindResDescType>(resolved._layout_type);
            const bool raw_constant_buffer = resolved._binding._resource_type == EBindResDescType::kConstBufferRaw;
            if ((raw_constant_buffer && declaration_type != EBindResDescType::kConstBuffer) ||
                (!raw_constant_buffer && !IsShaderResourceTypeCompatible(resolved._binding._resource, declaration_type)))
                throw std::invalid_argument("Material command resource type does not match shader reflection");
            if (state._bind_res_priority[slot] > PipelineResource::kPriorityCmd)
                return;
            if ((command_overrides[slot] != nullptr || state._bind_res[slot] != nullptr) && statistics != nullptr)
                ++statistics->PipelineResourceOverrideCount;
            command_overrides[slot] = &resolved;
            max_bind_slot = std::max<u16>(max_bind_slot, slot);
        };
        if (command_resources != nullptr && !command_resources->empty())
        {
            for (const auto &resolved: *command_resources)
                apply_command_override(resolved);
        }
        if (direct_per_obj_override != nullptr)
            apply_command_override(*direct_per_obj_override);

        const bool is_ready = state._is_ready || _p_active_shader->GetVariantState(pass_index, variant_hash) == EShaderVariantState::kReady;
        // 材质属性块走已有的帧缓存：同材质 + 同 pass + 同帧 + 属性版本未变化时
        // 复用 CPU block 与 GPU 上传，不再每个 Draw 重新分配并 memcpy。
        // has_mat_slot 语义与修复前保持一致：只由 shader 的 per-material cbuffer 槽位决定，
        // 材质块始终最后写入 snapshot（与 command cbuffer 的先后顺序不变）。
        const bool has_mat_slot = cache._cbuf_bind_slot >= 0;
        const PropertyBlockView block = has_mat_slot
            ? GetPropertyBlockForFrame(pass_index, frame_slot, frame_count, allocator, true, statistics, variant_hash, slot_epoch, persistent_upload)
            : PropertyBlockView{};
        const bool has_material_block = has_mat_slot && block._size > 0u && block._gpu_handle != 0u;

        u16 entry_count = 0u;
        for (u16 slot = 0u; slot <= max_bind_slot; ++slot)
        {
            // 必须与下面的写入循环使用完全相同的判定条件，否则 entries 容量会算少并越界写。
            if (command_overrides[slot] != nullptr || state._bind_res[slot] != nullptr ||
                state._bind_res_type[slot] == EBindResDescType::kBuffer || state._bind_res_type[slot] == EBindResDescType::kRWBuffer)
                ++entry_count;
        }
        u16 cbuf_entry_count = 0u;
        if (command_resources != nullptr && !command_resources->empty())
        {
            for (const auto &resolved: *command_resources)
            {
                if (!resolved._is_ok || !resolved._is_cbuffer || !resolved._has_gpu_handle)
                    continue;
                ++cbuf_entry_count;
            }
        }

        MaterialDrawState draw_state;
        draw_state._shader = _p_active_shader->TypedHandle<ShaderTag>();
        draw_state._pass_index = pass_index;
        draw_state._variant_hash = variant_hash;
        draw_state._is_ready = is_ready;
        const RasterizerState &shader_raster_state = _p_active_shader->PipelineRasterizerState(pass_index);
        const u64 base_raster_hash = shader_raster_state.Hash();
        if (cache._cached_raster_state_hash == 0u || cache._cached_raster_shader_id != _p_active_shader->ID() ||
            cache._cached_base_raster_hash != base_raster_hash || cache._cached_cull_mode != _cull_mode)
        {
            u64 resolved_raster_hash = base_raster_hash;
            if (resolved_raster_hash == 0u || shader_raster_state._cull_mode != _cull_mode)
            {
                RasterizerState raster_state = shader_raster_state;
                raster_state._cull_mode = _cull_mode;
                resolved_raster_hash = RasterizerState::_s_hash_obj.GenHash(raster_state);
            }
            cache._cached_raster_state_hash = resolved_raster_hash;
            cache._cached_base_raster_hash = base_raster_hash;
            cache._cached_raster_shader_id = _p_active_shader->ID();
            cache._cached_cull_mode = _cull_mode;
        }
        draw_state._raster_state_hash = cache._cached_raster_state_hash;
        draw_state._stencil_ref = _p_active_shader->PipelineDepthStencilState(pass_index)._stencil_ref_value;
        draw_state._material_version = PropertyVersion();
        draw_state._material_binding_invalid_reasons = material_binding_invalid_reasons;
        draw_state._material_binding_result = cache_hit ? 0u : (needs_full_rebuild ? 2u : 1u);
        draw_state._binding_layout_version = layout_version;
        draw_state._global_layout_version = global_res_registry._layout_version;
        draw_state._global_binding_version = global_res_registry._binding_version;
        draw_state._cull_mode = _cull_mode;

        auto *entries = allocator.Allocate<PipelineBindingSnapshotEntry>(entry_count + cbuf_entry_count + (has_material_block ? 1u : 0u));
        draw_state._bindings._entries = entries;
        draw_state._bindings._entry_count = static_cast<u16>(entry_count + cbuf_entry_count + (has_material_block ? 1u : 0u));
        u16 entry_index = 0u;
        for (u16 slot = 0u; slot <= max_bind_slot; ++slot)
        {
            const auto *override_binding = command_overrides[slot];
            GpuResource *res = override_binding != nullptr ? override_binding->_binding._resource : state._bind_res[slot];
            const bool null_buffer = res == nullptr &&
                (state._bind_res_type[slot] == EBindResDescType::kBuffer || state._bind_res_type[slot] == EBindResDescType::kRWBuffer);
            if (res == nullptr && !null_buffer)
                continue;
            auto &binding = entries[entry_index++];
            binding = {};
            // Only raw frame-upload CBVs override the declared type; ordinary resources follow reflection.
            const auto res_type = override_binding == nullptr ? state._bind_res_type[slot] :
                override_binding->_binding._resource_type == EBindResDescType::kConstBufferRaw ? EBindResDescType::kConstBufferRaw :
                static_cast<EBindResDescType>(override_binding->_layout_type);
            AL_ASSERT_MSG(res_type != EBindResDescType::kUnknown, "Unknown resource type");
            if (res != nullptr)
            {
                draw_state._is_ready &= res->IsReady();
                binding._resource = res->Handle();
                if (const auto *data_version = res->CurrentBufferDataVersion()) binding._data_version = *data_version;
                if (override_binding != nullptr && res_type == EBindResDescType::kConstBufferRaw)
                    binding._data_version = override_binding->_binding._data_version;
                draw_state._bindings._has_persistent_uploads |= binding._data_version._persistent_upload;
            }
            binding._resource_type = res_type;
            binding._slot = slot;
            binding._priority = override_binding != nullptr ? PipelineResource::kPriorityCmd : state._bind_res_priority[slot];
            binding._addi_info = override_binding != nullptr ? override_binding->_binding._addi_info : state._bind_addi_info[slot];
            draw_state._bindings._max_slot = slot;
            draw_state._bindings._binding_mask |= 1u << slot;
        }
        // 录制阶段通过SetGlobalBuffer设置的命名const buffer也烘焙进snapshot，
        // 使RHI draw路径无需再遍历_allocations，只回放_bindings即可
        if (command_resources != nullptr && !command_resources->empty())
        {
            for (const auto &resolved: *command_resources)
            {
                if (!resolved._is_ok || !resolved._is_cbuffer || !resolved._has_gpu_handle)
                    continue;
                const u16 slot = static_cast<u16>(resolved._bind_slot);
                auto &cbuf_binding = entries[entry_index++];
                cbuf_binding = {};
                cbuf_binding._resource = resolved._binding._resource != nullptr ? resolved._binding._resource->Handle() : GpuResourceHandle{};
                cbuf_binding._resource_type = resolved._binding._resource_type;
                cbuf_binding._slot = slot;
                cbuf_binding._priority = PipelineResource::kPriorityCmd;
                cbuf_binding._addi_info = resolved._binding._addi_info;
                cbuf_binding._data_version = resolved._binding._data_version;
                draw_state._bindings._has_persistent_uploads |= cbuf_binding._data_version._persistent_upload;
                draw_state._bindings._max_slot = std::max(draw_state._bindings._max_slot, slot);
                draw_state._bindings._binding_mask |= 1u << slot;
            }
        }
        // 将材质属性块(raw cbuffer)烘焙进snapshot，RHI draw路径只回放snapshot即可，
        // 无需在D3DContext再单独上传/绑定per-material cbuffer
        if (has_material_block)
        {
            const u16 mat_slot = static_cast<u16>(cache._cbuf_bind_slot);
            auto &mat_binding = entries[entry_index++];
            mat_binding = {};
            mat_binding._resource = block._upload_buffer != nullptr ? block._upload_buffer->Handle() : GpuResourceHandle{};
            mat_binding._resource_type = EBindResDescType::kConstBufferRaw;
            mat_binding._slot = mat_slot;
            mat_binding._priority = PipelineResource::kPriorityCmd;
            mat_binding._addi_info = {};
            mat_binding._addi_info._gpu_handle = block._gpu_handle;
            mat_binding._data_version._upload = block._upload;
            mat_binding._data_version._size = block._upload._size;
            mat_binding._data_version._persistent_upload = block._upload_owner != nullptr;
            draw_state._bindings._has_persistent_uploads |= mat_binding._data_version._persistent_upload;
            draw_state._bindings._max_slot = std::max(draw_state._bindings._max_slot, mat_slot);
            draw_state._bindings._binding_mask |= 1u << mat_slot;
        }
        return draw_state;
    }

    void Material::ChangeShader(Shader *shader)
    {
        if (_p_shader == shader && _p_active_shader == shader)
            return;
        const Guid shader_guid = AssetSystem::Get().GetAssetGuid(shader);
        ValidateAssetBinding(shader_guid, shader);
        Ref<Shader> shader_ref = shader != nullptr ? std::static_pointer_cast<Shader>(shader->SharedFromThis()) : nullptr;
        Shader *old_active_shader = _p_active_shader;
        if (old_active_shader != nullptr)
            old_active_shader->RemoveMaterialRef(this);
        _shader_ref = shader_ref;
        _active_shader_ref = std::move(shader_ref);
        _p_shader = shader;
        _p_active_shader = shader;
        if (!shader_guid.IsEmpty())
        {
            if (_shader_guid.IsEmpty() || _shader_handle.ReadState()._guid != shader_guid)
                _shader_guid = shader_guid;
            UpdateShaderHandle();
        }
        else
        {
            _shader_guid = Guid::EmptyGuid();
            _shader_handle = {};
            _shader_pin.Reset();
            _shader_pin_guid = Guid::EmptyGuid();
        }
        if (_p_active_shader != nullptr)
            _p_active_shader->AddMaterialRef(this);
        if (_p_shader != nullptr)
            Construct(false);
        ResetMaterialCaches();
    }

    void Material::SetActiveShader(Shader *shader)
    {
        if (_p_active_shader == shader)
            return;
        Ref<Shader> shader_ref = shader != nullptr ? std::static_pointer_cast<Shader>(shader->SharedFromThis()) : nullptr;
        if (_p_active_shader != nullptr)
            _p_active_shader->RemoveMaterialRef(this);
        _active_shader_ref = std::move(shader_ref);
        _p_active_shader = shader;
        if (_p_active_shader != nullptr)
        {
            _p_active_shader->AddMaterialRef(this);
            Construct(false);
        }
        else
        {
            _pass_variants.clear();
            _property_blocks.clear();
            _properties.clear();
            _prop_views.clear();
        }
        ResetMaterialCaches();
    }

    bool Material::IsReadyForDraw(u16 pass_index) const
    {
        if (_p_active_shader == nullptr || pass_index >= _pass_variants.size())
            return false;
        return _p_active_shader->GetVariantState(pass_index, _pass_variants[pass_index]._variant_hash) == EShaderVariantState::kReady;
    }

    void Material::SetFloat(const String &name, const float &f)
    {
        SetFloat(ShaderPropertyRegistry::Get().Intern(name), f);
    }

    void Material::SetFloat(ShaderPropertyId property_id, const float &f)
    {
        if (_p_active_shader == nullptr)
            return;
        const size_t pass_count = std::min({_p_active_shader->_passes.size(), _pass_variants.size(),
                                            _property_blocks.size()});
        bool is_changed = false;
        for (u16 pass_index = 0u; pass_index < pass_count; ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferFloat)
            {
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &f, sizeof(f)) != 0)
                {
                    memcpy(dst, &f, sizeof(f));
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            SyncPropertyValue(property_id);
            MarkPropertyDataDirty();
            _on_property_changed_router.Invoke(property_id);
        }
    }

    void Material::SetInt(const String &name, i32 value)
    {
        if (name == kCullModeKey)
            SetCullMode(static_cast<ECullMode>(value));
        _common_uint_property[name] = value;
        _common_uint_cache_dirty = true;
        SetInt(ShaderPropertyRegistry::Get().Intern(name), value);
    }

    void Material::SetInt(ShaderPropertyId property_id, i32 value)
    {
        bool is_changed = false;
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding == nullptr)
                continue;
            if (binding->_resource_type & EBindResDescType::kCBufferInt)
            {
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &value, sizeof(value)) != 0)
                {
                    memcpy(dst, &value, sizeof(value));
                    is_changed = true;
                }
            }
            else if (binding->_resource_type & EBindResDescType::kCBufferUInt)
            {
                const u32 tmp = static_cast<u32>(value);
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &tmp, sizeof(tmp)) != 0)
                {
                    memcpy(dst, &tmp, sizeof(tmp));
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            SyncPropertyValue(property_id);
            MarkPropertyDataDirty();
            _on_property_changed_router.Invoke(property_id);
        }
    }

    void Material::SetVector(const String &name, const Vector4f &vector)
    {
        SetVector(ShaderPropertyRegistry::Get().Intern(name), vector);
    }

    void Material::SetVector(ShaderPropertyId property_id, const Vector4f &vector)
    {
        if (_p_active_shader == nullptr)
            return;
        const size_t pass_count = std::min({_p_active_shader->_passes.size(), _pass_variants.size(),
                                            _property_blocks.size()});
        bool is_changed = false;
        for (u16 pass_index = 0u; pass_index < pass_count; ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferFloats)
            {
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &vector, binding->_buffer_size) != 0)
                {
                    memcpy(dst, &vector, binding->_buffer_size);
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            SyncPropertyValue(property_id);
            MarkPropertyDataDirty();
            _on_property_changed_router.Invoke(property_id);
        }
    }

    void Material::SetVector(const String &name, const Vector4Int &vector)
    {
        SetVector(ShaderPropertyRegistry::Get().Intern(name), vector);
    }


    void Material::SetMatrix(const String &name, const Matrix4x4f &matrix)
    {
        SetMatrix(ShaderPropertyRegistry::Get().Intern(name), matrix);
    }

    void Material::SetMatrix(ShaderPropertyId property_id, const Matrix4x4f &matrix)
    {
        bool is_changed = false;
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferMatrix)
            {
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &matrix, sizeof(matrix)) != 0)
                {
                    memcpy(dst, &matrix, sizeof(matrix));
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            SyncPropertyValue(property_id);
            MarkPropertyDataDirty();
            _on_property_changed_router.Invoke(property_id);
        }
    }

    float Material::GetFloat(const String &name)
    {
        return GetFloat(ShaderPropertyRegistry::Get().Intern(name));
    }

    float Material::GetFloat(ShaderPropertyId property_id)
    {
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferFloat)
                return *reinterpret_cast<float *>(_property_blocks[pass_index]._data + binding->_buffer_offset);
        }
        return 0.0f;
    }

    Vector3f Material::GetPathTracerSigmaA()
    {
        const Vector3f attenuation_color = GetVector("_AttenuationColor").xyz;
        const float attenuation_distance = GetFloat("_AttenuationDistance");
        if (attenuation_distance <= 0.0f)
            return Vector3f::kZero;

        const Vector3f color(std::clamp(attenuation_color.x, 1e-6f, 1.0f),
                             std::clamp(attenuation_color.y, 1e-6f, 1.0f),
                             std::clamp(attenuation_color.z, 1e-6f, 1.0f));
        return Vector3f(-std::log(color.x), -std::log(color.y), -std::log(color.z)) / attenuation_distance;
    }
    void Material::SetCullMode(ECullMode mode)
    {
        const ECullMode previous = _cull_mode;
        _common_uint_property[kCullModeKey] = (u32) mode;
        _common_uint_cache_dirty = true;
        _cull_mode = mode;
        if (previous != mode)
            MarkResourceBindingsDirty();
    }
    ECullMode Material::GetCullMode() const
    {
        return _cull_mode;
    };

    ShaderVariantHash Material::ActiveVariantHash(u16 pass_index) const
    {
        AL_ASSERT(pass_index < _pass_variants.size());
        return _pass_variants[pass_index]._variant_hash;
    }
    std::set<String> Material::ActiveKeywords(u16 pass_index) const
    {
        AL_ASSERT(pass_index < _pass_variants.size());
        return _pass_variants[pass_index]._keywords;
    };

    Material::DrawSubmissionStateIds Material::GetDrawSubmissionStateIds(
        const DrawPipelineStateKey &pipeline_key, const MaterialStateKey &material_key) const
    {
        if (!_draw_submission_cache.empty()
            && _draw_submission_cache.front()._material_key._draw_state_version != _draw_state_version)
            _draw_submission_cache.clear();
        for (const auto &entry : _draw_submission_cache)
        {
            if (entry._pipeline_key == pipeline_key && entry._material_key == material_key)
                return {entry._pipeline_state_id, entry._material_state_id, true};
        }

        DrawSubmissionCacheEntry entry{};
        entry._pipeline_key = pipeline_key;
        entry._material_key = material_key;
        entry._pipeline_state_id = DrawSubmissionRegistry::Get().InternPipeline(pipeline_key);
        entry._material_state_id = DrawSubmissionRegistry::Get().InternMaterial(material_key);
        _draw_submission_cache.emplace_back(entry);
        return {entry._pipeline_state_id, entry._material_state_id, false};
    }

    ShaderVariantHash Material::GetShadowVariantHash(u16 pass_index, bool point_shadow, bool force_alpha_test) const
    {
        Shader *shader = _p_active_shader;
        if (shader == nullptr || pass_index >= _pass_variants.size())
            return 0u;

        const ShaderVariantHash active_variant_hash = _pass_variants[pass_index]._variant_hash;
        const ObjectId shader_id = shader->ID();
        if (!_shadow_variant_cache.empty()
            && (_shadow_variant_cache.front()._draw_state_version != _draw_state_version
                || _shadow_variant_cache.front()._shader_id != shader_id))
            _shadow_variant_cache.clear();
        for (const auto &entry : _shadow_variant_cache)
        {
            if (entry._shader_id == shader_id && entry._draw_state_version == _draw_state_version
                && entry._active_variant_hash == active_variant_hash && entry._pass_index == pass_index
                && entry._point_shadow == point_shadow && entry._force_alpha_test == force_alpha_test)
                return entry._variant_hash;
        }

        auto keywords = ActiveKeywords(pass_index);
        if (point_shadow)
            keywords.insert("CAST_POINT_SHADOW");
        else
            keywords.erase("CAST_POINT_SHADOW");
        if (force_alpha_test)
            keywords.insert("ALPHA_TEST");
        const ShaderVariantHash variant_hash = shader->ConstructVariantHash(pass_index, keywords);
        _shadow_variant_cache.emplace_back(ShadowVariantCacheEntry{shader_id, _draw_state_version,
            active_variant_hash, variant_hash, pass_index, point_shadow, force_alpha_test});
        return variant_hash;
    }

    u32 Material::GetUint(const String &name)
    {
        const auto value = GetUint(ShaderPropertyRegistry::Get().Intern(name));
        if (value != static_cast<u32>(-1))
            return value;
        if (_common_uint_property.contains(name))
        {
            return _common_uint_property[name];
        }
        return -1;
    }

    u32 Material::GetUint(ShaderPropertyId property_id)
    {
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferUInt)
                return *reinterpret_cast<u32 *>(_property_blocks[pass_index]._data + binding->_buffer_offset);
        }
        return static_cast<u32>(-1);
    }

    Vector4f Material::GetTextureUVTransform(ETextureUsage usage) const
    {
        const auto &name = StandardMaterialProperty::GetInfoByUsage(usage)._uv_name;
        const auto property = _properties.find(name);
        if (property != _properties.end() && property->second._type == EShaderPropertyType::kVector && property->second._value_ptr != nullptr)
            return *static_cast<const Vector4f *>(property->second._value_ptr);
        return Vector4f(1.0f, 1.0f, 0.0f, 0.0f);
    }

    Vector4f Material::GetVector(const String &name)
    {
        return GetVector(ShaderPropertyRegistry::Get().Intern(name));
    }

    Vector4f Material::GetVector(ShaderPropertyId property_id)
    {
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding != nullptr && binding->_resource_type & EBindResDescType::kCBufferFloats)
                return *reinterpret_cast<Vector4f *>(_property_blocks[pass_index]._data + binding->_buffer_offset);
        }
        return Vector4f::kZero;
    }

    void Material::SetTexture(const String &name, Texture *texture)
    {
        SetTexture(ShaderPropertyRegistry::Get().Intern(name), texture);
    }

    void Material::SetTexture(ShaderPropertyId property_id, Texture *texture)
    {
        if (auto it = _bind_textures_by_id.find(property_id); it != _bind_textures_by_id.end() && it->second.get() == texture)
            return;
        Ref<Texture> texture_ref = texture == nullptr ? nullptr : std::dynamic_pointer_cast<Texture>(texture->SharedFromThis());
        if (texture != nullptr && !texture_ref)
        {
            throw std::invalid_argument("Material texture binding requires an owned texture snapshot");
        }
        Guid texture_guid = AssetSystem::Get().GetAssetGuid(texture);
        if (const auto previous = _texture_pin_guids.find(property_id);
            previous != _texture_pin_guids.end() && _texture_handles_by_id.contains(property_id) &&
            _texture_handles_by_id.at(property_id).ReadState()._guid == texture_guid)
            texture_guid = previous->second;
        ValidateAssetBinding(texture_guid, texture);
        _bind_textures_by_id[property_id] = std::move(texture_ref);
        UpdateTextureHandle(property_id, texture_guid, false);
        const auto &name = ShaderPropertyRegistry::Get().GetName(property_id);
        if (!name.empty())
        {
            if (_properties.find(name) != _properties.end())
                _properties[name]._value_ptr = reinterpret_cast<void *>(texture);
        }
        _texture_guids[name] = AssetSystem::Get().GetAssetGuid(texture);
        if (_has_standard_texture_bindings)
        {
            if (name == StandardMaterialProperty::kAlbedo._tex_name)
                MarkTextureUsed({ETextureUsage::kAlbedo}, texture != nullptr);
            else if (name == StandardMaterialProperty::kEmission._tex_name)
                MarkTextureUsed({ETextureUsage::kEmission}, texture != nullptr);
            else if (name == StandardMaterialProperty::kRoughness._tex_name)
                MarkTextureUsed({ETextureUsage::kRoughness}, texture != nullptr);
            else if (name == StandardMaterialProperty::kMetallic._tex_name)
                MarkTextureUsed({ETextureUsage::kMetallic}, texture != nullptr);
            else if (name == StandardMaterialProperty::kSpecular._tex_name)
                MarkTextureUsed({ETextureUsage::kSpecular}, texture != nullptr);
            else if (name == StandardMaterialProperty::kNormal._tex_name)
                MarkTextureUsed({ETextureUsage::kNormal}, texture != nullptr);
        }
        MarkResourceBindingsDirty();
        _on_property_changed_router.Invoke(property_id);
    }

    void Material::SetVector(ShaderPropertyId property_id, const Vector4Int &vector)
    {
        bool is_changed = false;
        for (u16 pass_index = 0u; pass_index < _p_active_shader->_passes.size(); ++pass_index)
        {
            const auto *layout = _p_active_shader->GetBindingLayout(pass_index, _pass_variants[pass_index]._variant_hash);
            const auto *binding = layout == nullptr ? nullptr : layout->Find(property_id);
            if (binding == nullptr)
                continue;
            if (binding->_resource_type & EBindResDescType::kCBufferUInts)
            {
                Vector4UInt vector_uint = {(u32) vector.x, (u32) vector.y, (u32) vector.z, (u32) vector.w};
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &vector_uint, binding->_buffer_size) != 0)
                {
                    memcpy(dst, &vector_uint, binding->_buffer_size);
                    is_changed = true;
                }
            }
            else if (binding->_resource_type & EBindResDescType::kCBufferInts)
            {
                u8 *dst = _property_blocks[pass_index]._data + binding->_buffer_offset;
                if (memcmp(dst, &vector, binding->_buffer_size) != 0)
                {
                    memcpy(dst, &vector, binding->_buffer_size);
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            SyncPropertyValue(property_id);
            MarkPropertyDataDirty();
            _on_property_changed_router.Invoke(property_id);
        }
    }

    void Material::SetTexture(const String &name, const String &texture_path)
    {
        auto texture = AssetSystem::Get().GetHandle<Texture2D>(texture_path).ResolveMutableSnapshot().get();
        if (texture == nullptr)
        {
            LOG_ERROR("Cann't find texture: {} when set material {} texture{}!", texture_path, _name, name);
            return;
        }
        SetTexture(name, texture);
    }

    void Material::SetTexture(const String &name, RTHandle texture)
    {
        auto raw_texture = g_pRenderTexturePool->Get(texture);
        SetTexture(name, raw_texture);
    }

    void Material::SetBuffer(const String& name,GPUBuffer* buffer)
    {
        SetBuffer(ShaderPropertyRegistry::Get().Intern(name), buffer);
    }

    void Material::SetBuffer(ShaderPropertyId property_id, GPUBuffer *buffer)
    {
        if (auto it = _bind_buffers_by_id.find(property_id); it != _bind_buffers_by_id.end() && it->second == buffer)
            return;
        _bind_buffers_by_id[property_id] = buffer;
        MarkResourceBindingsDirty();
        _on_property_changed_router.Invoke(property_id);
    }

    ShaderVariantHash Material::GetMotionVectorVariantHash(u16 pass_index, const VertexBuffer *vertex_buffer) const
    {
        if (_p_active_shader == nullptr || vertex_buffer == nullptr || pass_index >= _pass_variants.size())
            return 0u;
        const auto &elements = vertex_buffer->GetLayout().GetBufferDesc();
        const bool deform = std::any_of(elements.begin(), elements.end(), [](const auto &element)
        {
            return element._semantic == EVertexSemantic::kTexcoord1 && element.Type == EShaderDateType::kFloat3;
        });
        const auto &pass = _pass_variants[pass_index];
        auto &cached = pass._motion_variants[deform ? 1u : 0u];
        if (cached._valid && cached._active_hash == pass._variant_hash)
            return cached._hash;
        auto keywords = pass._keywords;
        if (deform)
            keywords.insert("CPU_DEFORM");
        else
            keywords.erase("CPU_DEFORM");
        const auto hash = _p_active_shader->ConstructVariantHash(pass_index, keywords);
        cached = {pass._variant_hash, hash, true};
        return hash;
    }

    void Material::EnableKeyword(const String &keyword)
    {
        if (_p_active_shader == nullptr)
            return;
        if (_all_keywords.contains(keyword))
            return;
        for (u16 pass_index = 0u; pass_index < _pass_variants.size(); ++pass_index)
        {
            if (_p_active_shader->IsKeywordValid(pass_index, keyword))
            {
                auto group_kws = _p_active_shader->KeywordsSameGroup(pass_index, keyword);
                for (auto &kw: group_kws)
                {
                    _pass_variants[pass_index]._keywords.erase(kw);
                    _all_keywords.erase(kw);
                }
                _pass_variants[pass_index]._keywords.insert(keyword);
                _pass_variants[pass_index]._variant_hash = _p_active_shader->ConstructVariantHash(pass_index, _pass_variants[pass_index]._keywords);
                _all_keywords.insert(keyword);
                UpdateBindTexture(pass_index, _pass_variants[pass_index]._variant_hash);
            }
        }
        MarkResourceBindingsDirty();
    }

    void Material::DisableKeyword(const String &keyword)
    {
        if (_p_active_shader == nullptr)
            return;
        if (!_all_keywords.contains(keyword))
            return;
        for (u16 pass_index = 0u; pass_index < _pass_variants.size(); ++pass_index)
        {
            if (_p_active_shader->IsKeywordValid(pass_index, keyword))
            {
                if (_pass_variants[pass_index]._keywords.contains(keyword))
                {
                    _pass_variants[pass_index]._keywords.erase(keyword);
                    _pass_variants[pass_index]._variant_hash = _p_active_shader->ConstructVariantHash(pass_index, _pass_variants[pass_index]._keywords);
                    UpdateBindTexture(pass_index, _pass_variants[pass_index]._variant_hash);
                }
            }
            _all_keywords.erase(keyword);
        }
        MarkResourceBindingsDirty();
    }

    void Material::RemoveTexture(const String &name)
    {
        SetTexture(name, static_cast<Texture *>(nullptr));
    }

    List<std::tuple<String, float>> Material::GetAllFloatValue() const
    {
        u16 pass_index = 0;
        Map<String, f32> value_map{};
        for (auto &pass: _pass_variants)
        {
            for (auto &[name, bind_info]: _p_active_shader->GetBindResInfo(pass_index, _pass_variants[pass_index]._variant_hash))
            {
                if (!ShaderBindResourceInfo::s_reversed_res_name.contains(name) && bind_info._res_type & EBindResDescType::kCBufferFloat && ShaderBindResourceInfo::GetVariableSize(bind_info) == 4 && bind_info._bind_flag == ShaderBindResourceInfo::kBindFlagPerMaterial)
                {
                    if (!value_map.contains((name)))
                        value_map[name] = *reinterpret_cast<f32 *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                }
            }
            ++pass_index;
        }
        List<std::tuple<String, float>> ret{};
        for (auto &it: value_map)
        {
            ret.emplace_back(std::make_tuple(it.first, it.second));
        }
        return ret;
    }

    List<std::tuple<String, Vector4f>> Material::GetAllVectorValue() const
    {
        u16 pass_index = 0;
        Map<String, Vector4f> value_map{};
        for (auto &pass: _pass_variants)
        {
            for (auto &[name, bind_info]: _p_active_shader->GetBindResInfo(pass_index, _pass_variants[pass_index]._variant_hash))
            {
                if (!ShaderBindResourceInfo::s_reversed_res_name.contains(name) && bind_info._res_type & EBindResDescType::kCBufferFloats && (ShaderBindResourceInfo::GetVariableSize(bind_info) == 16 || ShaderBindResourceInfo::GetVariableSize(bind_info) == 12) && bind_info._bind_flag == ShaderBindResourceInfo::kBindFlagPerMaterial)
                {
                    bool three_dim = ShaderBindResourceInfo::GetVariableSize(bind_info) == 12;
                    Vector4f buf{};
                    if (three_dim)
                    {
                        auto value = *reinterpret_cast<Vector3f *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                        buf = Vector4f(value.x, value.y, value.z, 1.0f);
                    }
                    else
                    {
                        buf = *reinterpret_cast<Vector4f *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                    }
                    if (!value_map.contains((name)))
                        value_map[name] = buf;
                }
            }
            ++pass_index;
        }
        List<std::tuple<String, Vector4f>> ret{};
        for (auto &it: value_map)
        {
            ret.emplace_back(std::make_tuple(it.first, it.second));
        }
        return ret;
    }
    List<std::tuple<String, Vector4Int>> Material::GetAllIntVectorValue() const
    {
        u16 pass_index = 0;
        Map<String, Vector4Int> value_map{};
        for (auto &pass: _pass_variants)
        {
            for (auto &[name, bind_info]: _p_active_shader->GetBindResInfo(pass_index, _pass_variants[pass_index]._variant_hash))
            {
                if (!ShaderBindResourceInfo::s_reversed_res_name.contains(name) &&
                    ShaderBindResourceInfo::GetVariableSize(bind_info) == 16 && bind_info._bind_flag == ShaderBindResourceInfo::kBindFlagPerMaterial)
                {
                    if (!value_map.contains((name)))
                    {
                        Vector4Int v;
                        if (bind_info._res_type & EBindResDescType::kCBufferUInts)
                        {
                            auto value = *reinterpret_cast<Vector4UInt *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                            v.x = (i32) value.x;
                            v.y = (i32) value.y;
                            v.z = (i32) value.z;
                            v.w = (i32) value.w;
                            value_map[name] = v;
                        }
                        else if (bind_info._res_type & EBindResDescType::kCBufferInts)
                        {
                            v = *reinterpret_cast<Vector4Int *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                            value_map[name] = v;
                        }
                    }
                }
            }
            ++pass_index;
        }
        List<std::tuple<String, Vector4Int>> ret{};
        for (auto &it: value_map)
        {
            ret.emplace_back(std::make_tuple(it.first, it.second));
        }
        return ret;
    }

    List<std::tuple<String, u32>> Material::GetAllUintValue() const
    {
        Map<String, u32> value_map{};
        const auto is_sampler_runtime_property = [](const String &name)
        {
            return name == "_TextureViewMipBiasMask" || name.ends_with("TexSamplerIndex");
        };
        u16 pass_index = 0;
        for (auto &pass: _pass_variants)
        {
            for (auto &[name, bind_info]: _p_active_shader->GetBindResInfo(pass_index, _pass_variants[pass_index]._variant_hash))
            {
                if (!is_sampler_runtime_property(name) && !ShaderBindResourceInfo::s_reversed_res_name.contains(name) && bind_info._res_type & EBindResDescType::kCBufferUInt && bind_info._bind_flag == ShaderBindResourceInfo::kBindFlagPerMaterial)
                {
                    if (!value_map.contains((name)))
                        value_map[name] = *reinterpret_cast<u32 *>(_property_blocks[pass_index]._data + ShaderBindResourceInfo::GetVariableOffset(bind_info));
                }
            }
            ++pass_index;
        }
        List<std::tuple<String, u32>> ret{};
        for (auto &prop: _common_uint_property)
        {
            if (!is_sampler_runtime_property(prop.first) && !value_map.contains(prop.first))
                value_map[prop.first] = prop.second;
        }
        for (auto &it: value_map)
        {
            ret.emplace_back(std::make_tuple(it.first, it.second));
        }
        return ret;
    }

    void Material::Construct(bool first_time)
    {
        if (_p_active_shader == nullptr)
            return;
        if (_p_active_shader->PassCount() == 0)
        {
            LOG_ERROR("Material {} construction skipped: shader={} has no valid passes", _name, _p_active_shader->Name());
            return;
        }

        Map<ShaderPropertyId, CachedPropertyValue> cached_values = _property_values;
        if (!first_time && !_properties.empty())
        {
            for (const auto &[name, property] : _properties)
            {
                if (property._value_ptr == nullptr || property._type == EShaderPropertyType::kTexture2D)
                    continue;
                u32 value_size = 0u;
                switch (property._type)
                {
                    case EShaderPropertyType::kBool:
                    case EShaderPropertyType::kEnum:
                    case EShaderPropertyType::kFloat:
                    case EShaderPropertyType::kRange:
                        value_size = sizeof(f32);
                        break;
                    case EShaderPropertyType::kColor:
                    case EShaderPropertyType::kVector:
                        value_size = sizeof(Vector4f);
                        break;
                    default:
                        break;
                }
                if (value_size == 0u)
                    continue;
                auto &cached = cached_values[property._property_id]._data;
                cached.resize(value_size);
                memcpy(cached.data(), property._value_ptr, value_size);
            }
        }

        if (first_time || !_common_uint_property.contains(kCullModeKey))
            _common_uint_property[kCullModeKey] = static_cast<u32>(_p_active_shader->GetCullMode());
        _cull_mode = static_cast<ECullMode>(_common_uint_property.at(kCullModeKey));
        ConstructKeywords(_p_active_shader);
        u16 pass_count = _p_active_shader->PassCount();
        //u16 cur_shader_cbuf_size = 0; //每个passcbuffer大小一致。
        Vector<u64> cbuf_size_per_passes(pass_count);
        _prop_views.clear();
        _properties.clear();
        _mat_cbuf_per_pass_size.clear();
        _mat_cbuf_per_pass_size.resize(pass_count);
        _property_blocks.clear();
        _property_blocks.resize(pass_count);
        for (int i = 0; i < pass_count; i++)
        {
            for (auto &bind_info: _p_active_shader->GetBindResInfo(i, _pass_variants[i]._variant_hash))
            {
                if (bind_info.second._res_type == EBindResDescType::kTexture2D)
                {
                }
                else if (bind_info.second._res_type & EBindResDescType::kCBufferAttribute && bind_info.second._bind_flag & ShaderBindResourceInfo::kBindFlagPerMaterial)
                {
                    const u32 reflected_size = bind_info.second._p_root_cbuf != nullptr
                        ? bind_info.second._p_root_cbuf->_cbuf_size : bind_info.second._cbuf_size;
                    const u32 variable_end = ShaderBindResourceInfo::GetVariableOffset(bind_info.second) +
                                             ShaderBindResourceInfo::GetVariableSize(bind_info.second);
                    cbuf_size_per_passes[i] = std::max<u64>(cbuf_size_per_passes[i],
                                                            reflected_size != 0u ? reflected_size : variable_end);
                }
            }
        }
        for (int i = 0; i < pass_count; i++)
        {
            //处理cbuffer
            if (cbuf_size_per_passes[i] == 0)
                cbuf_size_per_passes[i] = 256;
            cbuf_size_per_passes[i] = AlignTo(cbuf_size_per_passes[i], 256u);
            if (cbuf_size_per_passes[i] > std::numeric_limits<u16>::max())
            {
                AL_ASSERT(cbuf_size_per_passes[i] <= std::numeric_limits<u16>::max());
                return;
            }
            _mat_cbuf_per_pass_size[i] = static_cast<u16>(cbuf_size_per_passes[i]);
            _property_blocks[i]._size = cbuf_size_per_passes[i];
            _property_blocks[i]._data = AL_ALLOC_TAG(EMemoryTag::kRenderer, u8, cbuf_size_per_passes[i]);
#if defined(_DEBUG)
            if (std::getenv("AILU_MATERIAL_LIFETIME_DIAGNOSTICS") != nullptr)
                LOG_INFO("MaterialLifetime block name={} object={} pass={} data={}", _name, static_cast<void*>(this), i,
                         static_cast<void*>(_property_blocks[i]._data));
#endif
            memset(_property_blocks[i]._data, 0, cbuf_size_per_passes[i]);
            //处理纹理和属性
            auto &bind_info = _p_active_shader->GetBindResInfo(i, _pass_variants[i]._variant_hash);
            for (auto &prop_info: _p_active_shader->GetShaderPropertyInfos(i))
            {
                ShaderPropertyInfo cur_prop = prop_info;
                if (prop_info._type == EShaderPropertyType::kTexture2D)
                {
                    if (auto it = _bind_textures_by_id.find(prop_info._property_id); it != _bind_textures_by_id.end())
                        cur_prop._value_ptr = it->second.get();
                }
                else if (auto it = bind_info.find(prop_info._value_name); it != bind_info.end())
                {
                    const auto &binding = it->second;
                    u8 *dst = _property_blocks[i]._data + ShaderBindResourceInfo::GetVariableOffset(binding);
                    const u32 value_size = std::min<u32>(ShaderBindResourceInfo::GetVariableSize(binding), sizeof(Vector4f));
                    if (auto cached = cached_values.find(prop_info._property_id); cached != cached_values.end())
                        memcpy(dst, cached->second._data.data(), std::min<u32>(value_size, cached->second._data.size()));
                    else if (prop_info._type == EShaderPropertyType::kFloat || prop_info._type == EShaderPropertyType::kRange)
                        memcpy(dst, &prop_info._default_value.z, std::min<u32>(value_size, sizeof(f32)));
                    else if (prop_info._type == EShaderPropertyType::kColor || prop_info._type == EShaderPropertyType::kVector)
                        memcpy(dst, &prop_info._default_value, value_size);
                    cur_prop._value_ptr = dst;
                }
                else if (prop_info._type == EShaderPropertyType::kFloat || prop_info._type == EShaderPropertyType::kRange)
                {
                    auto &value = _common_float_property[prop_info._value_name];
                    if (auto cached = cached_values.find(prop_info._property_id); cached != cached_values.end())
                        memcpy(&value, cached->second._data.data(), sizeof(value));
                    else
                        value = prop_info._default_value.z;
                    cur_prop._value_ptr = &value;
                }
                else if (prop_info._type == EShaderPropertyType::kColor || prop_info._type == EShaderPropertyType::kVector)
                {
                    auto &value = _common_vector_property[prop_info._value_name];
                    if (auto cached = cached_values.find(prop_info._property_id); cached != cached_values.end())
                        memcpy(&value, cached->second._data.data(), sizeof(value));
                    else
                        value = prop_info._default_value;
                    cur_prop._value_ptr = &value;
                }
                else if (prop_info._type == EShaderPropertyType::kBool || prop_info._type == EShaderPropertyType::kEnum)
                {
                    auto &value = _common_uint_property[prop_info._value_name];
                    if (auto cached = cached_values.find(prop_info._property_id); cached != cached_values.end())
                        memcpy(&value, cached->second._data.data(), sizeof(value));
                    else
                        value = static_cast<u32>(prop_info._default_value.z);
                    cur_prop._value_ptr = &value;
                }
                _properties.insert(std::make_pair(prop_info._value_name, cur_prop));
            }
        }
        _render_queue = _p_active_shader->RenderQueue(0);
        for (auto &it: _properties)
        {
            _prop_views.emplace_back(&it.second);
        }
        _property_values.clear();
        for (const auto &[name, property] : _properties)
        {
            if (property._value_ptr == nullptr || property._type == EShaderPropertyType::kTexture2D)
                continue;
            u32 value_size = 0u;
            switch (property._type)
            {
                case EShaderPropertyType::kBool:
                case EShaderPropertyType::kEnum:
                case EShaderPropertyType::kFloat:
                case EShaderPropertyType::kRange:
                    value_size = sizeof(f32);
                    break;
                case EShaderPropertyType::kColor:
                case EShaderPropertyType::kVector:
                    value_size = sizeof(Vector4f);
                    break;
                default:
                    break;
            }
            if (value_size == 0u)
                continue;
            auto &cached = _property_values[property._property_id]._data;
            cached.resize(value_size);
            memcpy(cached.data(), property._value_ptr, value_size);
        }
        ResolveStandardMaterialLayout();
        ResetMaterialCaches();
    }

    void Material::ConstructKeywords(Shader *shader)
    {
        _pass_variants.clear();
        for (u16 i = 0; i < shader->_passes.size(); i++)
        {
            auto &new_shader_pass = shader->_passes[i];
            ShaderVariantHash new_variant_hash;
            std::set<String> active_kws;
            new_variant_hash = shader->ConstructVariantHash(i, _all_keywords, active_kws);
            PassVariantInfo info;
            info._pass_name = new_shader_pass._name;
            info._keywords = std::move(active_kws);
            info._variant_hash = new_variant_hash;
            _pass_variants.emplace_back(info);
        }
    }

    void Material::UpdateBindTexture(u16 pass_index, ShaderVariantHash new_hash)
    {
        //auto &bind_infos = _p_active_shader->_passes[pass_index]._variants[_pass_variants[pass_index]._variant_hash]._bind_res_infos;
        //for (auto it = _bind_textures.begin(); it != _bind_textures.end(); it++)
        //{
        //    auto shader_bind_info_it = bind_infos.find(it->first);
        //    if (shader_bind_info_it != bind_infos.end())
        //    {
        //        u8 new_slot = shader_bind_info_it->second._bind_slot;
        //        it->second = std::make_pair(new_slot, texture);
        //    }
        //}
    }
    ShaderPropertyInfo *Material::GetShaderProperty(const String &name)
    {
        if (_properties.contains(name))
        {
            return &_properties[name];
        }
        return nullptr;
    }

    ShaderPropertyInfo *Material::GetShaderProperty(ShaderPropertyId property_id)
    {
        return GetShaderProperty(ShaderPropertyRegistry::Get().GetName(property_id));
    }

    void Material::SetTextureSamplingSettings(ShaderPropertyId property_id, const TextureSamplingSettings &settings)
    {
        _texture_sampling[property_id] = settings;
        MarkPropertyDataDirty();
    }

    TextureSamplingSettings Material::GetTextureSamplingSettings(ShaderPropertyId property_id) const
    {
        const auto it = _texture_sampling.find(property_id);
        return it == _texture_sampling.end() ? TextureSamplingSettings{} : it->second;
    }

    SamplerDesc Material::GetTextureSamplerDesc(ShaderPropertyId property_id) const
    {
        const auto settings = GetTextureSamplingSettings(property_id);
        if (settings._override_sampler) return settings._sampler_desc;
        const auto it = _bind_textures_by_id.find(property_id);
        return it != _bind_textures_by_id.end() && it->second != nullptr ? it->second->GetSamplerDesc() : SamplerDesc{};
    }

    u32 Material::GetTextureSamplerIndex(ShaderPropertyId property_id) const
    {
        auto &context = GraphicsContext::Get();
        return context.GetSamplerIndex(context.GetOrCreateSampler(ToRhiSamplerDesc(GetTextureSamplerDesc(property_id))));
    }

    void Material::SetSamplerOverride(ShaderPropertyId property_id, const SamplerDesc &desc)
    {
        auto settings = GetTextureSamplingSettings(property_id);
        settings._override_sampler = true;
        settings._sampler_desc = desc;
        SetTextureSamplingSettings(property_id, settings);
    }

    void Material::ClearSamplerOverride(ShaderPropertyId property_id)
    {
        auto settings = GetTextureSamplingSettings(property_id);
        settings._override_sampler = false;
        SetTextureSamplingSettings(property_id, settings);
    }

    void Material::ResetMaterialCaches()
    {
        _binding_cache.clear();
        _draw_submission_cache.clear();
        _shadow_variant_cache.clear();
        for (auto &cache : _frame_property_block_cache)
            cache = {};
        _common_uint_cache.clear();
        _common_uint_cache_dirty = true;
    }

    void Material::SyncPropertyValue(ShaderPropertyId property_id)
    {
        const String &name = ShaderPropertyRegistry::Get().GetName(property_id);
        auto property = _properties.find(name);
        if (property == _properties.end() || property->second._value_ptr == nullptr
            || property->second._type == EShaderPropertyType::kTexture2D)
            return;
        u32 value_size = 0u;
        switch (property->second._type)
        {
            case EShaderPropertyType::kBool:
            case EShaderPropertyType::kEnum:
            case EShaderPropertyType::kFloat:
            case EShaderPropertyType::kRange:
                value_size = sizeof(f32);
                break;
            case EShaderPropertyType::kColor:
            case EShaderPropertyType::kVector:
                value_size = sizeof(Vector4f);
                break;
            default:
                break;
        }
        if (value_size == 0u)
            return;
        auto &cached = _property_values[property_id]._data;
        cached.resize(value_size);
        memcpy(cached.data(), property->second._value_ptr, value_size);
    }

    Material::PropertyBlockView Material::GetPropertyBlockForFrame(u16 pass_index, u32 frame_slot, u64 frame_count,
                                                                    FrameAllocator &allocator, bool upload_to_gpu,
                                                                    CommandRenderingStatesData *statistics, u32 variant_override_hash,
                                                                    u64 slot_epoch, bool persistent_upload)
    {
        const u32 variant_hash = variant_override_hash == UINT32_MAX
            ? _pass_variants[pass_index]._variant_hash : variant_override_hash;
        const auto *layout = _p_active_shader->GetBindingLayout(pass_index, variant_hash);
        const u32 layout_version = layout == nullptr ? 0u : layout->Version();
        AL_ASSERT(pass_index < _property_blocks.size());
        AL_ASSERT(frame_slot < _frame_property_block_cache.size());
        auto &frame_cache = _frame_property_block_cache[frame_slot];
        if (frame_cache.size() != _property_blocks.size())
            frame_cache.resize(_property_blocks.size());
        auto &cache = frame_cache[pass_index];
        // Legacy callers without a ticket, and standalone preview packets, cannot borrow a closed frame upload slot.
        persistent_upload = persistent_upload || slot_epoch == 0u;
        u64 sampler_revision = 0u;
        for (const auto &[property_id, texture] : _bind_textures_by_id)
            if (texture != nullptr) sampler_revision = sampler_revision * 1099511628211ull + texture->SamplerRevision() + static_cast<u64>(texture->ID()) * 16777619ull;
        // upload_to_gpu 时要求缓存里已经有可用的GPU地址：先以 upload_to_gpu=false 调用过
        // 的 block 只有CPU副本，不能当成命中复用（T3 的情况A）。
        if (!persistent_upload && cache._slot_epoch == slot_epoch &&
            cache._sampler_revision == sampler_revision && cache._variant_hash == variant_hash && cache._layout_version == layout_version
            && cache._property_data_version == _property_data_version && cache._frame_count == frame_count
            && cache._block._data != nullptr && !(upload_to_gpu && cache._block._gpu_handle == 0u))
        {
            // 帧内块缓存命中，复用已上传的GPU handle，无需重复上传
            if (upload_to_gpu && cache._block._size > 0u && cache._block._gpu_handle != 0u)
                if (statistics != nullptr) ++statistics->MaterialCBufferCacheHitCount;
            return cache._block;
        }
        auto &block = _property_blocks[pass_index];
        cache._block = {};
        cache._block._data = allocator.Allocate<u8>(block._size);
        cache._block._size = block._size;
        memcpy(cache._block._data, block._data, block._size);
        // A newly ready variant can expose constants absent from the previous variant. Resolve values by property ID.
        if (layout != nullptr)
        {
            auto copy_value = [&](ShaderPropertyId property_id, const void *value, u32 size)
            {
                const auto *binding = layout->Find(property_id);
                if (binding == nullptr || binding->_buffer_size == 0u ||
                    binding->_buffer_offset + binding->_buffer_size > block._size)
                    return;
                memcpy(cache._block._data + binding->_buffer_offset, value, std::min(size, binding->_buffer_size));
            };
            for (const auto &[property_id, value] : _property_values)
                copy_value(property_id, value._data.data(), static_cast<u32>(value._data.size()));
            if (_common_uint_cache_dirty)
            {
                _common_uint_cache.clear();
                _common_uint_cache.reserve(_common_uint_property.size());
                for (const auto &[name, value] : _common_uint_property)
                    _common_uint_cache.push_back({ShaderPropertyRegistry::Get().Intern(name), value});
                _common_uint_cache_dirty = false;
            }
            for (const auto &entry : _common_uint_cache)
                copy_value(entry._property_id, &entry._value, sizeof(entry._value));
            // Reflected snow-only slot: leave the six StandardLit slots and masks unchanged.
            static const ShaderPropertyId s_snow_sampler = ShaderPropertyRegistry::Get().Intern("_SnowCrystalTexSamplerIndex");
            if (layout->Find(s_snow_sampler) != nullptr)
            {
                static const ShaderPropertyId s_snow_texture = ShaderPropertyRegistry::Get().Intern("_SnowCrystalTex");
                const u32 sampler_index = GetTextureSamplerIndex(s_snow_texture);
                copy_value(s_snow_sampler, &sampler_index, sizeof(sampler_index));
            }

            if (_has_standard_texture_bindings)
            {
                if (_is_standard_lit)
                {
                    // Standard Lit derives these GPU values; serialized authoring values must not overwrite them.
                    const u32 material_id = _material_id == EMaterialID::kChecker ? static_cast<u32>(_material_id) : 0u;
                    static const ShaderPropertyId s_material_id_prop = ShaderPropertyRegistry::Get().Intern("_MaterialID");
                    copy_value(s_material_id_prop, &material_id, sizeof(material_id));
                }
                static const ShaderPropertyId s_sampler_mask_prop = ShaderPropertyRegistry::Get().Intern("_SamplerMask");
                copy_value(s_sampler_mask_prop, &_sampler_mask, sizeof(_sampler_mask));
                struct SamplerPropertyIds { ShaderPropertyId _texture; ShaderPropertyId _index; };
                static const SamplerPropertyIds s_sampler_properties[]{
                    {ShaderPropertyRegistry::Get().Intern("_AlbedoTex"), ShaderPropertyRegistry::Get().Intern("_AlbedoTexSamplerIndex")},
                    {ShaderPropertyRegistry::Get().Intern("_NormalTex"), ShaderPropertyRegistry::Get().Intern("_NormalTexSamplerIndex")},
                    {ShaderPropertyRegistry::Get().Intern("_RoughnessTex"), ShaderPropertyRegistry::Get().Intern("_RoughnessTexSamplerIndex")},
                    {ShaderPropertyRegistry::Get().Intern("_MetallicTex"), ShaderPropertyRegistry::Get().Intern("_MetallicTexSamplerIndex")},
                    {ShaderPropertyRegistry::Get().Intern("_SpecularTex"), ShaderPropertyRegistry::Get().Intern("_SpecularTexSamplerIndex")},
                    {ShaderPropertyRegistry::Get().Intern("_EmissionTex"), ShaderPropertyRegistry::Get().Intern("_EmissionTexSamplerIndex")}};
                static const ShaderPropertyId s_view_bias_mask = ShaderPropertyRegistry::Get().Intern("_TextureViewMipBiasMask");
                if (cache._sampler_indices_revision != sampler_revision ||
                    cache._sampler_indices_property_version != _property_data_version)
                {
                    u32 view_bias_mask = 0u;
                    for (u32 i = 0; i < 6u; ++i)
                    {
                        const auto &ids = s_sampler_properties[i];
                        cache._sampler_indices[i] = GetTextureSamplerIndex(ids._texture);
                        if (GetTextureSamplingSettings(ids._texture)._apply_view_mip_bias) view_bias_mask |= 1u << i;
                    }
                    cache._view_bias_mask = view_bias_mask;
                    cache._sampler_indices_revision = sampler_revision;
                    cache._sampler_indices_property_version = _property_data_version;
                    if (statistics != nullptr) statistics->MaterialSamplerIndexResolveCount += 6u;
                }
                else if (statistics != nullptr)
                {
                    ++statistics->MaterialSamplerIndexCacheHitCount;
                }
                for (u32 i = 0; i < 6u; ++i)
                    copy_value(s_sampler_properties[i]._index, &cache._sampler_indices[i], sizeof(u32));
                copy_value(s_view_bias_mask, &cache._view_bias_mask, sizeof(cache._view_bias_mask));
                // Full authoring values preserve tiny and zero scales; the derived mask makes legacy zero GPU blocks identity.
                for (const auto usage : {ETextureUsage::kAlbedo, ETextureUsage::kNormal, ETextureUsage::kRoughness,
                                        ETextureUsage::kMetallic, ETextureUsage::kSpecular, ETextureUsage::kEmission})
                {
                    const auto property_id = ShaderPropertyRegistry::Get().Intern(StandardMaterialProperty::GetInfoByUsage(usage)._uv_name);
                    const Vector4f transform = GetTextureUVTransform(usage);
                    copy_value(property_id, &transform, sizeof(transform));
                }
                static const ShaderPropertyId s_uv_mask = ShaderPropertyRegistry::Get().Intern("_TextureUVTransformMask");
                constexpr u32 kUVMask = 0x3fu;
                copy_value(s_uv_mask, &kUVMask, sizeof(kUVMask));
            }
        }
        if (upload_to_gpu && block._size > 0u)
        {
            // 直接烘焙进binding snapshot，RHI draw路径无需再单独上传/绑定per-material cbuffer
            FrameUploadAllocation upload;
            if (persistent_upload)
            {
                upload = AllocPersistentUpload(block._size, 256u, cache._block._upload_owner, std::format("{}_standalone_material", Name()));
            }
            else
            {
                upload = FrameResourceManager::Get().AllocFrameUpload(FrameTicket{frame_count, frame_slot, slot_epoch}, block._size, 256u);
            }
            if (upload._cpu_ptr != nullptr)
                memcpy(upload._cpu_ptr, cache._block._data, block._size);
            cache._block._upload = upload;
            cache._block._upload_buffer = upload._owner;
            cache._block._gpu_handle = upload._gpu_handle;
            if (statistics != nullptr)
            {
                ++statistics->MaterialCBufferUploadCount;
                statistics->MaterialCBufferUploadBytes += block._size;
            }
        }
        cache._sampler_revision = sampler_revision;
        cache._variant_hash = variant_hash;
        cache._layout_version = layout_version;
        cache._property_data_version = _property_data_version;
        cache._frame_count = frame_count;
        cache._slot_epoch = slot_epoch;
        return cache._block;
    }

    //-------------------------------------------Standard Lit capability--------------------------------------------------------
    static void MarkTextureUsedHelper(u32 &mask, const ETextureUsage &usage, const bool &b_use)
    {
        switch (usage)
        {
            case ETextureUsage::kAlbedo:
                mask = b_use ? mask | StandardMaterialProperty::kAlbedo._mask_flag : mask & (~StandardMaterialProperty::kAlbedo._mask_flag);
                break;
            case ETextureUsage::kNormal:
                mask = b_use ? mask | StandardMaterialProperty::kNormal._mask_flag : mask & (~StandardMaterialProperty::kNormal._mask_flag);
                break;
            case ETextureUsage::kEmission:
                mask = b_use ? mask | StandardMaterialProperty::kEmission._mask_flag : mask & (~StandardMaterialProperty::kEmission._mask_flag);
                break;
            case ETextureUsage::kRoughness:
                mask = b_use ? mask | StandardMaterialProperty::kRoughness._mask_flag : mask & (~StandardMaterialProperty::kRoughness._mask_flag);
                break;
            case ETextureUsage::kMetallic:
                mask = b_use ? mask | StandardMaterialProperty::kMetallic._mask_flag : mask & (~StandardMaterialProperty::kMetallic._mask_flag);
                break;
            case ETextureUsage::kSpecular:
            {
                const u32 flag = StandardMaterialProperty::kSpecular._mask_flag;
                mask = b_use ? mask | flag : mask & ~flag;
                break;
            }
            default:
                break;
        }
    }
    Ref<Material> Material::CreateInstance() const
    {
        return MakeRef<Material>(*this);
    }

    Ref<Material> Material::CreateStandard(String name)
    {
        auto mat = MakeRef<Material>(Shader::s_p_defered_standart_lit.lock().get(), std::move(name));
        mat->SetVector(StandardMaterialProperty::kAlbedo._value_name, Colors::kWhite);
        mat->SetFloat(StandardMaterialProperty::kRoughness._value_name, 1.0f);
        mat->SetFloat(StandardMaterialProperty::kMetallic._value_name, 0.0f);
        return mat;
    }
    bool Material::IsStandardLit() const
    {
        return _is_standard_lit;
    }
    void Material::ResolveStandardMaterialLayout()
    {
        _sampler_mask_offset = 0u;
        _material_id_offset = 0u;
        _standard_pass_index = static_cast<u16>(-1);
        // 通过 shader identity 识别标准 Lit，与旧 is_standard_mat 判定保持一致
        auto standard_lit_shader = Shader::s_p_defered_standart_lit.lock().get();
        const bool is_deferred_standard_lit = _p_shader == standard_lit_shader
            || (_p_shader != nullptr && _p_shader->Name() == "defered_standard_lit");
        const bool is_forward_standard_lit = _p_active_shader != nullptr
            && _p_active_shader->Name() == "forward_standard_lit";
        const bool is_foliage_lit = _p_active_shader != nullptr
            && _p_active_shader->Name() == "foliage_lit";
        _is_standard_lit = is_deferred_standard_lit || is_forward_standard_lit;
        _has_standard_texture_bindings = _is_standard_lit || is_foliage_lit;
        if (!_has_standard_texture_bindings)
            return;
        //只有首个支持默认着色的pass承载 _SamplerMask / _MaterialID
        for (i16 i = 0; i < _p_active_shader->PassCount(); i++)
        {
            auto &cur_variant_bind_infos = _p_active_shader->GetBindResInfo(i, _pass_variants[i]._variant_hash);
            auto it = cur_variant_bind_infos.find("_SamplerMask");
            if (it != cur_variant_bind_infos.end())
            {
                _sampler_mask_offset = ShaderBindResourceInfo::GetVariableOffset(it->second);
                _standard_pass_index = i;
            }
            if (_is_standard_lit)
            {
                it = cur_variant_bind_infos.find("_MaterialID");
                if (it != cur_variant_bind_infos.end())
                {
                    _material_id_offset = ShaderBindResourceInfo::GetVariableOffset(it->second);
                }
            }
            if (_standard_pass_index != static_cast<u16>(-1))
                break;
        }
        if (_common_uint_property.contains("_MaterialID"))
            _material_id = (EMaterialID) _common_uint_property["_MaterialID"];
        if (_common_uint_property.contains("_surface"))
            _surface = (ESurfaceType) _common_uint_property["_surface"];
        if (_standard_pass_index != static_cast<u16>(-1))
        {
            auto *property_block = _property_blocks[_standard_pass_index]._data;
            memcpy(property_block + _sampler_mask_offset, &_sampler_mask, sizeof(_sampler_mask));
            if (_is_standard_lit)
            {
                u32 material_id = _material_id == EMaterialID::kChecker ? static_cast<u32>(_material_id) : 0u;
                memcpy(property_block + _material_id_offset, &material_id, sizeof(material_id));
            }
        }
    }
    void Material::MarkTextureUsed(std::initializer_list<ETextureUsage> usages, bool b_use)
    {
        // 根据shader中MaterialBuf计算offset，可能会有变动
        if (!_has_standard_texture_bindings || _standard_pass_index == static_cast<u16>(-1))
            return;
        const u32 old_sampler_mask = _sampler_mask;
        //*sampler_mask = 0;
        for (auto &usage: usages)
        {
            MarkTextureUsedHelper(_sampler_mask, usage, b_use);
        }
        if (_sampler_mask != old_sampler_mask)
        {
            memcpy(_property_blocks[_standard_pass_index]._data + _sampler_mask_offset, &_sampler_mask, sizeof(_sampler_mask));
            MarkPropertyDataDirty();
        }
    }

    bool Material::IsTextureUsed(ETextureUsage use_info) const
    {
        if (!_has_standard_texture_bindings || _standard_pass_index == static_cast<u16>(-1))
            return false;
        u32 sampler_mask = _sampler_mask;
        switch (use_info)
        {
            case ETextureUsage::kAlbedo:
                return sampler_mask & StandardMaterialProperty::kAlbedo._mask_flag;
            case ETextureUsage::kNormal:
                return sampler_mask & StandardMaterialProperty::kNormal._mask_flag;
            case ETextureUsage::kEmission:
                return sampler_mask & StandardMaterialProperty::kEmission._mask_flag;
            case ETextureUsage::kRoughness:
                return sampler_mask & StandardMaterialProperty::kRoughness._mask_flag;
            case ETextureUsage::kMetallic:
                return sampler_mask & StandardMaterialProperty::kMetallic._mask_flag;
            case ETextureUsage::kSpecular:
                return sampler_mask & StandardMaterialProperty::kSpecular._mask_flag;
            default:
                break;
        }
        return false;
    }
    EMaterialID Material::MaterialID() const
    {
        return _material_id;
    }
    void Material::MaterialID(EMaterialID value)
    {
        if (!_is_standard_lit)
        {
            LOG_WARNING("Material {} is not standard lit, MaterialID ignored!", _name);
            return;
        }
        if (_material_id == value)
            return;
        _material_id = value;
        _common_uint_property["_MaterialID"] = (u32) _material_id;
        _common_uint_cache_dirty = true;
        if (_standard_pass_index != static_cast<u16>(-1))
        {
            u32 id = _material_id == EMaterialID::kChecker ? static_cast<u32>(_material_id) : 0u;
            memcpy(_property_blocks[_standard_pass_index]._data + _material_id_offset, &id, sizeof(u32));
        }
        SyncPropertyValue(ShaderPropertyRegistry::Get().Intern("_MaterialID"));
        MarkPropertyDataDirty();
    }
    ESurfaceType Material::SurfaceType() const
    {
        return _surface;
    }
    void Material::SurfaceType(ESurfaceType value)
    {
        if (!_is_standard_lit)
        {
            LOG_WARNING("Material {} is not standard lit, SurfaceType ignored!", _name);
            return;
        }
        if (_surface == value)
            return;
        Shader *new_active_shader = _p_shader;
        if (value == ESurfaceType::kTransparent)
            new_active_shader = AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/forwardlit.alasset").ResolveMutableSnapshot().get();
        if (new_active_shader == nullptr)
        {
            LOG_ERROR("Material {} cannot switch surface: forwardlit shader is unavailable!", _name);
            return;
        }

        Shader *old_active_shader = _p_active_shader;
        if (old_active_shader != new_active_shader)
        {
            Ref<Shader> shader_ref = std::static_pointer_cast<Shader>(new_active_shader->SharedFromThis());
            if (old_active_shader != nullptr)
                old_active_shader->RemoveMaterialRef(this);
            _active_shader_ref = std::move(shader_ref);
            _p_active_shader = new_active_shader;
            _p_active_shader->AddMaterialRef(this);
        }
        if (value == ESurfaceType::kAlphaTest)
            _all_keywords.insert("ALPHA_TEST");
        else
            _all_keywords.erase("ALPHA_TEST");
        _surface = value;
        _common_uint_property[kSurfaceKey] = static_cast<u32>(_surface);
        _common_uint_cache_dirty = true;
        Construct(false);
        if (value == ESurfaceType::kOpaque)
            _render_queue = Shader::kRenderQueueOpaque;
        else if (value == ESurfaceType::kTransparent)
            _render_queue = Shader::kRenderQueueTransparent;
        else if (value == ESurfaceType::kAlphaTest)
            _render_queue = Shader::kRenderQueueAlphaTest;
        MarkResourceBindingsDirty();
        _on_property_changed_router.Invoke(SurfacePropertyId());
    }
    void Material::SetTexture(ETextureUsage usage, Texture *tex)
    {
        if (!_is_standard_lit)
            return;
        MarkTextureUsed({usage}, tex != nullptr);
        const auto &info = StandardMaterialProperty::GetInfoByUsage(usage);
        SetTexture(info._tex_name, tex);
    }
    const Texture *Material::MainTex(ETextureUsage usage) const
    {
        if (!_is_standard_lit)
            return nullptr;
        const auto &info = StandardMaterialProperty::GetInfoByUsage(usage);
        auto it = _properties.find(info._tex_name);
        if (it == _properties.end())
            return nullptr;
        const auto &prop = it->second;
        if (prop._type != EShaderPropertyType::kTexture2D || prop._value_ptr == nullptr)
            return nullptr;
        return reinterpret_cast<const Texture *>(prop._value_ptr);
    }
    const ShaderPropertyInfo *Material::MainProperty(ETextureUsage usage) const
    {
        if (!_is_standard_lit)
            return nullptr;
        const auto &info = StandardMaterialProperty::GetInfoByUsage(usage);
        auto it = _properties.find(info._value_name);
        if (it == _properties.end())
            return nullptr;
        return &it->second;
    }
    //-------------------------------------------Standard Lit capability--------------------------------------------------------
}// namespace Ailu
