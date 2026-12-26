#include "Framework/Common/Log.h"
#include "Render/RenderingData.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h"
#include "Framework/Common/Hash.hpp"
#include "Render/GraphicsContext.h"
#include "Render/CommandBuffer.h"
#include "Render/Camera.h"
#include "Render/FrameResource.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "Render/RenderingStates.h"
#include <chrono>
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/FrameDebugger/FrameCaptureTypes.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/CapturedTextureCapture.h"
#endif

#include "Framework/Common/FileManager.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <atomic>
#include <limits>



namespace Ailu
{
    namespace Render::RDG
    {
        namespace
        {
            thread_local RenderGraph *s_executing_graph = nullptr;
            thread_local RenderPass *s_executing_pass = nullptr;
            std::atomic<u64> s_next_execution_id{0u};

            bool HasUsage(EResourceUsage usage, EResourceUsage flag)
            {
                return static_cast<u32>(usage & flag) != 0u;
            }

            bool EstimateTextureBytes(const RHI::TextureDesc &desc, u64 &bytes)
            {
                bytes = 0u;
                if (RHI::ValidateTextureDesc(desc) != nullptr)
                    return false;
                auto extent = desc._extent;
                const u64 multiplier = static_cast<u64>(desc._array_layers) * desc._sample_count;
                for (u32 mip = 0u; mip < desc._mip_levels; ++mip)
                {
                    RHI::FormatFootprint footprint;
                    if (RHI::CalculateFormatFootprint(desc._format, extent._width, extent._height, extent._depth, footprint) !=
                        RHI::EFormatStatus::kSuccess || footprint._total_bytes > (std::numeric_limits<u64>::max() - bytes) / multiplier)
                        return false;
                    bytes += footprint._total_bytes * multiplier;
                    extent._width = std::max(1u, extent._width / 2u);
                    extent._height = std::max(1u, extent._height / 2u);
                    extent._depth = std::max(1u, extent._depth / 2u);
                }
                return true;
            }

            bool TryUsageToResourceState(EResourceUsage usage, EResourceState &out_state, String &out_error)
            {
                constexpr u32 k_write_mask = static_cast<u32>(EResourceUsage::kWriteUAV) |
                                              static_cast<u32>(EResourceUsage::kWriteRTV) |
                                              static_cast<u32>(EResourceUsage::kDSV) |
                                              static_cast<u32>(EResourceUsage::kCopyDst) |
                                              static_cast<u32>(EResourceUsage::kAccelStructWrite);
                constexpr u32 k_read_mask = static_cast<u32>(EResourceUsage::kReadSRV) |
                                             static_cast<u32>(EResourceUsage::kCopySrc) |
                                             static_cast<u32>(EResourceUsage::kIndirectArgument) |
                                             static_cast<u32>(EResourceUsage::kVertexBuffer) |
                                             static_cast<u32>(EResourceUsage::kReadDSV);
                constexpr u32 k_known_mask = k_write_mask | k_read_mask |
                                              static_cast<u32>(EResourceUsage::kAccelStructRead);

                const u32 usage_bits = static_cast<u32>(usage);
                const u32 write_bits = usage_bits & k_write_mask;
                if (usage_bits == 0u)
                {
                    out_error = "access usage is kNone";
                    return false;
                }
                if ((usage_bits & ~k_known_mask) != 0u)
                {
                    out_error = std::format("access usage contains unknown bits 0x{:X}", usage_bits & ~k_known_mask);
                    return false;
                }
                if (write_bits != 0u && (write_bits & (write_bits - 1u)) != 0u)
                {
                    out_error = "multiple write usages cannot be combined";
                    return false;
                }
                if (write_bits != 0u && (usage_bits & ~write_bits) != 0u)
                {
                    out_error = "a write usage cannot be combined with another usage";
                    return false;
                }
                if (HasUsage(usage, EResourceUsage::kAccelStructRead) && usage_bits !=
                    static_cast<u32>(EResourceUsage::kAccelStructRead))
                {
                    out_error = "AccelStructRead cannot be combined with another usage";
                    return false;
                }

                if (HasUsage(usage, EResourceUsage::kWriteUAV))
                    out_state = EResourceState::kUnorderedAccess;
                else if (HasUsage(usage, EResourceUsage::kWriteRTV))
                    out_state = EResourceState::kRenderTarget;
                else if (HasUsage(usage, EResourceUsage::kDSV))
                    out_state = EResourceState::kDepthWrite;
                else if (HasUsage(usage, EResourceUsage::kCopyDst))
                    out_state = EResourceState::kCopyDest;
                else if (HasUsage(usage, EResourceUsage::kAccelStructWrite) ||
                         HasUsage(usage, EResourceUsage::kAccelStructRead))
                    out_state = EResourceState::kRaytracingAccelerationStructure;
                else
                {
                    u32 state_bits = 0u;
                    if (HasUsage(usage, EResourceUsage::kReadDSV))
                        state_bits |= static_cast<u32>(EResourceState::kDepthRead);
                    if (HasUsage(usage, EResourceUsage::kReadSRV))
                        state_bits |= static_cast<u32>(EResourceState::kAllShaderResource);
                    if (HasUsage(usage, EResourceUsage::kCopySrc))
                        state_bits |= static_cast<u32>(EResourceState::kCopySource);
                    if (HasUsage(usage, EResourceUsage::kIndirectArgument))
                        state_bits |= static_cast<u32>(EResourceState::kIndirectArgument);
                    if (HasUsage(usage, EResourceUsage::kVertexBuffer))
                        state_bits |= static_cast<u32>(EResourceState::kVertexAndConstantBuffer);
                    out_state = static_cast<EResourceState>(state_bits);
                }
                return true;
            }
        }

        void RenderGraphBuilder::Read(RGHandle handle, ResourceAccess accessor)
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

        RGHandle RenderGraphBuilder::Write(RGHandle handle, ResourceAccess accessor)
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

        RGHandle RenderGraphBuilder::WriteAfter(RGHandle handle, ResourceAccess accessor)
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

        void RenderGraphBuilder::Read(RGHandle handle, EResourceUsage usage)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            Read(handle, accessor);
        }

        void RenderGraphBuilder::ReadRange(RGHandle handle, EResourceUsage usage, u32 mip_level, u32 mip_count, u32 array_slice, u32 array_slice_count)
        {
            Read(handle, ResourceAccess::MipRange(usage, mip_level, mip_count, array_slice, array_slice_count));
        }

        RGHandle RenderGraphBuilder::Write(RGHandle handle, EResourceUsage usage)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            return Write(handle, accessor);
        }

        RGHandle RenderGraphBuilder::WriteAfter(RGHandle handle, EResourceUsage usage)
        {
            ResourceAccess accessor;
            accessor._usage = usage;
            return WriteAfter(handle, accessor);
        }

        RGHandle RenderGraphBuilder::WriteRange(RGHandle handle, EResourceUsage usage, u32 mip_level, u32 mip_count,
                                          u32 array_slice, u32 array_slice_count)
        {
            return Write(handle, ResourceAccess::MipRange(usage, mip_level, mip_count, array_slice, array_slice_count));
        }

        RGHandle RenderGraphBuilder::AllocTexture(const TextureDesc &desc, const String &name)
        {
            return _graph->CreateResource(desc, name);
        }

        RGHandle RenderGraphBuilder::AllocBuffer(const BufferDesc &desc, const String &name)
        {
            return _graph->CreateResource(desc, name);
        }

        RGHandle RenderGraphBuilder::AllocTexture(const TextureCreateDesc &desc, const String &name)
        { return _graph->CreateResource(desc, name); }

        RGHandle RenderGraphBuilder::AllocBuffer(const BufferCreateDesc &desc, const String &name)
        { return _graph->CreateResource(desc, name); }

        RGHandle RenderGraphBuilder::ReadGlobalTexture(ShaderPropertyId property_id, EResourceUsage usage)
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

        RenderGraph::RenderGraph()
        {
        }

        RenderGraph::~RenderGraph()
        {
        }

        void RenderGraph::AddVertexBufferReads(const Vector<RGHandle> &handles)
        {
            for (RenderPass *pass : _passes)
            {
                if (pass == nullptr || pass->_type != EPassType::kGraphics)
                    continue;
                for (const RGHandle handle : handles)
                {
                    if (!handle.IsValid() || std::find(pass->_input_handles.begin(), pass->_input_handles.end(), handle) !=
                                                        pass->_input_handles.end())
                        continue;
                    ResourceAccess access;
                    access._usage = EResourceUsage::kVertexBuffer;
                    if (auto *node = GetResourceNode(handle); node != nullptr && handle._version < node->_versions.size())
                        node->_versions[handle._version]._consumers.emplace_back(pass);
                    pass->_input_handles.emplace_back(handle);
                    pass->_input_access_records.emplace_back(ResourceAccessRecord{handle, access});
                }
            }
            _is_compiled = false;
        }

        bool RenderGraph::ContainsResource(const GpuResource *resource) const
        {
            if (resource == nullptr)
                return false;
            const auto contains_resource = [resource](const auto &resources)
            {
                for (const auto &[id, node]: resources)
                {
                    if (node.GetResource() == resource)
                        return true;
                }
                return false;
            };
            return contains_resource(_transient_resources) || contains_resource(_external_resources);
        }

        bool RenderGraph::ValidatePersistentGlobalResource(const GpuResource *resource, StringView api_name)
        {
            if (s_executing_graph == nullptr || resource == nullptr || !s_executing_graph->ContainsResource(resource))
                return true;

            LOG_ERROR("RenderGraph resource cannot escape through persistent global registry: api={}, pass={}, resource={}, "
                      "resource_ptr={}", api_name, s_executing_pass != nullptr ? s_executing_pass->_name : String("unknown"),
                      resource->Name(), static_cast<const void *>(resource));
            AL_ASSERT(false);
            return false;
        }

        bool RenderGraph::PublishGlobalTexture(ShaderPropertyId property_id, RGHandle handle, RenderPass *producer)
        {
            auto *node = GetResourceNode(handle);
            if (node == nullptr || producer == nullptr ||
                std::find(producer->_output_handles.begin(), producer->_output_handles.end(), handle) == producer->_output_handles.end())
            {
                LOG_ERROR("RenderGraph::PublishGlobalTexture: property={} must be published from a pass output", property_id);
                return false;
            }
            _global_textures[property_id] = {handle, producer};
            return true;
        }

        RGHandle RenderGraph::ReadGlobalTexture(ShaderPropertyId property_id) const
        {
            if (const auto it = _global_textures.find(property_id); it != _global_textures.end())
                return it->second._handle;
            return {};
        }

        void RenderGraph::EndFrame()
        {
            _global_textures.clear();
            for (auto *pass: _passes)
            {
                pass->SetCallback({});
                _pass_pool.Release(pass);
            }
            _boundary_texture_observers.clear();
            _passes.clear();
            _external_resources.clear();
            _imported_resource_handles.clear();
            _transient_tex_handles.clear();
            _transient_buffer_handles.clear();
            for (auto& it: _transient_resources)
            {
                auto& [id, node] = it;
                ReleaseTransientResource(node);
            }
            _transient_resources.clear();
            _sorted_passes.clear();
            _compiled_passes.clear();
            _is_compiled = false;
        };

        void RenderGraph::ResetResourceNodeVersions(ResourceNode &node)
        {
            if (node._handle_ptr == nullptr)
                return;

            node._handle_ptr->_version = 0u;
            node._versions.clear();
            node._versions.emplace_back();
            node._versions[0]._handle = *node._handle_ptr;
            node._versions[0]._producer = nullptr;
            node._first_write = -1;
            node._last_read = -1;
        }

        void RenderGraph::ReleaseTransientResource(ResourceNode &node)
        {
            if (!node._is_allocated)
                return;

            auto &res_mgr = FrameResourceManager::Get();
            if (node._is_tex)
                res_mgr.FreeTexture(node._pool_tex_handle);
            else
                res_mgr.FreeBuffer(node._pool_buffer_handle);
            node._is_allocated = false;
        }

        RGHandle RenderGraph::CreateResource(TextureDesc desc, const RelativeExtentDesc &relative, u32 viewport_width, u32 viewport_height, const String &name)
        {
            if (const auto *error = ResolveRelativeExtent(relative, viewport_width, viewport_height, desc._width, desc._height))
                throw std::invalid_argument(error);
            // The legacy wrapper stores u16 extents. Reject before narrowing or recording an invalid graph node.
            desc._fixed_size = true;
            return CreateResource(MakeTextureCreateDesc(desc), name);
        }

        RGHandle RenderGraph::CreateResource(const TextureDesc &desc, const String &name)
        {
            return CreateResource(MakeTextureCreateDesc(desc), name);
        }

        RGHandle RenderGraph::CreateResource(const TextureCreateDesc &desc, const String &name)
        {
            if (const auto *error = ValidateTextureCreateDesc(desc)) throw std::invalid_argument(error);
            std::lock_guard lock(_mutex);
            ResourceNode node(desc,name);
            node.TextureRequest()._key = NormalizeTexturePoolKey(desc._key);
            node._pool_tex_handle = {};
            if (auto it = _transient_tex_handles.find(name); it != _transient_tex_handles.end())
            {
                auto &existing = _transient_resources[it->second._id];
                if (!TextureCreateDescEqual(desc, existing.TextureRequest()))
                {
                    LOG_WARNING("RenderGraph::CreateResource: same name {} but different texture desc,replace the old one", name);
                    ReleaseTransientResource(existing);
                    auto *handle_ptr = existing._handle_ptr;
                    existing = node;
                    existing._handle_ptr = handle_ptr;
                    ResetResourceNodeVersions(existing);
                }
                return it->second;
            }
            auto handle = RGHandle(s_next_handle_id++);
            _transient_tex_handles[name] = handle;
            node._handle_ptr = &_transient_tex_handles[name];
            ResetResourceNodeVersions(node);
            _transient_resources[handle._id] = node;
            return handle;
        }

        RGHandle RenderGraph::CreateResource(const BufferDesc &desc, const String &name)
        {
            return CreateResource(MakeBufferCreateDesc(desc), name);
        }

        RGHandle RenderGraph::CreateResource(const BufferCreateDesc &desc, const String &name)
        {
            if (const auto *error = ValidateBufferCreateDesc(desc)) throw std::invalid_argument(error);
            std::lock_guard lock(_mutex);
            ResourceNode node(desc, name);
            node._pool_buffer_handle = {};
            if (auto it = _transient_buffer_handles.find(name); it != _transient_buffer_handles.end())
            {
                auto &existing = _transient_resources[it->second._id];
                if (!BufferCreateDescEqual{}(desc, existing.BufferRequest()))
                {
                    LOG_WARNING("RenderGraph::CreateResource: same name {} but different texture desc,replace the old one", name);
                    ReleaseTransientResource(existing);
                    auto *handle_ptr = existing._handle_ptr;
                    existing = node;
                    existing._handle_ptr = handle_ptr;
                    ResetResourceNodeVersions(existing);
                }
                return it->second;
            }
            auto handle = RGHandle(s_next_handle_id++);
            _transient_buffer_handles[name] = handle;
            node._handle_ptr = &_transient_buffer_handles[name];
            ResetResourceNodeVersions(node);
            _transient_resources[handle._id] = node;
            return handle;
        }


        RGHandle *RenderGraph::FindHandlePtr(RGHandle handle)
        {
            if (auto it = _transient_resources.find(handle._id); it != _transient_resources.end())
            {
                return it->second._handle_ptr;
            }
            if (auto it = _external_resources.find(handle._id); it != _external_resources.end())
            {
                return it->second._handle_ptr;
            }
            return nullptr;
        }

        void RenderGraph::CreatePhysicalResources(RGHandle handle)
        {
            if (auto node = GetResourceNode(handle); node != nullptr)
            {
                if (node->_is_transient)
                {
                    if (node->_is_tex)
                        CreatePhysicsTexture(handle);
                    else
                        CreatePhysicsBuffer(handle);
                }
            }
            else
                AL_ASSERT(false);
        }

        Texture *RenderGraph::CreatePhysicsTexture(RGHandle handle)
        {
            if (auto it = _transient_resources.find(handle._id); it != _transient_resources.end())
            {
                auto& node = it->second;
                if (!node._is_allocated)
                {
                    node._pool_tex_handle = FrameResourceManager::Get().AllocTexture(node.TextureRequest());
                    if (node._pool_tex_handle._res == nullptr)
                    {
                        LOG_ERROR("RenderGraph::CreatePhysicsTexture: failed to allocate resource {}", node._name);
                        return nullptr;
                    }
                    node._pool_tex_handle._res->Name(node._name);
                    node._is_allocated = true;
                }
                return node._pool_tex_handle._res;
            }
            AL_ASSERT(false);
            return nullptr;
        }

        GPUBuffer *RenderGraph::CreatePhysicsBuffer(RGHandle handle)
        {
            if (auto it = _transient_resources.find(handle._id); it != _transient_resources.end())
            {
                auto &node = it->second;
                if (!node._is_allocated)
                {
                    node._pool_buffer_handle = FrameResourceManager::Get().AllocBuffer(node.BufferRequest());
                    if (node._pool_buffer_handle._res == nullptr)
                    {
                        LOG_ERROR("RenderGraph::CreatePhysicsBuffer: failed to allocate resource {}", node._name);
                        return nullptr;
                    }
                    node._pool_buffer_handle._res->Name(node._name);
                    node._is_allocated = true;
                }
                return node._pool_buffer_handle._res;
            }
            AL_ASSERT(false);
            return nullptr;
        }

        bool RenderGraph::PrepareResources()
        {
            PROFILE_BLOCK_CPU("RenderGraph::PrepareResources")
            bool is_valid = true;
            const auto prepare_handle = [&](RGHandle handle)
            {
                CreatePhysicalResources(handle);
                auto *node = GetResourceNode(handle);
                if (node == nullptr || node->GetResource() == nullptr)
                {
                    LOG_ERROR("RenderGraph::PrepareResources: unresolved resource {}.{}", handle._id, handle._version);
                    is_valid = false;
                }
            };

            for (const auto &compiled_pass: _compiled_passes)
            {
                if (compiled_pass._pass == nullptr)
                    continue;
                for (const auto &record: compiled_pass._pass->_input_access_records)
                    prepare_handle(record._handle);
                for (const auto &record: compiled_pass._pass->_output_access_records)
                    prepare_handle(record._handle);
            }
            return is_valid;
        }


        RGHandle RenderGraph::Import(GpuResource *external)
        {
            if (external == nullptr)
                return RGHandle(0u);
            const auto res_type = external->GetResourceType();
            if (res_type == EGpuResType::kConstBuffer || res_type == EGpuResType::kGraphicsPSO)
            {
                AL_ASSERT_MSG(false, "RenderGraph::Import: Unsupported resource type!");
                return RGHandle(0u);
            }
            const bool is_tex = res_type == EGpuResType::kTexture || res_type == EGpuResType::kRenderTexture;
            std::lock_guard lock(_mutex);
            if (auto it = _imported_resource_handles.find(external); it != _imported_resource_handles.end())
                return it->second;

            const RGHandle handle(s_next_handle_id++);
            const auto update_external_metadata = [&](ResourceNode &node)
            {
                node._extern_raw_res = external;
                node._is_tex = is_tex;
                node._is_render_output = res_type == EGpuResType::kRenderTexture;
                node._is_external = true;
                node._is_transient = false;
                node._mip_count = 1u;
                node._array_slice_count = 1u;
                node._is_depth_resource = false;
                if (!is_tex) node._creation = BufferCreateDesc{};

                if (auto *texture = dynamic_cast<Texture *>(external); texture != nullptr)
                {
                    const auto physical = texture->GetPhysicalTextureDesc();
                    if (const auto *error = RHI::ValidateTextureDesc(physical)) throw std::invalid_argument(error);
                    node._mip_count = physical._mip_levels;
                    // W slices of a 3D mip are not array subresources.
                    node._array_slice_count = physical._array_layers;
                    node._is_depth_resource = RHI::HasAnyFlags(RHI::GetFormatInfo(physical._format)._aspects, RHI::EFormatAspect::kDepth);
                    TextureCreateDesc request;
                    request._key = texture->GetTexturePoolKey();
                    request._key._resource = physical;
                    request._key = NormalizeTexturePoolKey(request._key);
                    request._lease._is_readable = texture->Readble();
                    request._lease._is_srgb = texture->sRGB();
                    if (const auto *target = dynamic_cast<const RenderTexture *>(texture))
                        request._lease._attachment = target->GetAttachmentDesc();
                    node._creation = request;
                    node._is_render_output = RHI::HasAnyFlags(physical._usage,
                        RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment);
                }
            };
            ResourceNode node(external->Name());
            update_external_metadata(node);
            // Validate/convert metadata before publishing a handle; exceptions must not leave an import without its resource node.
            auto [imported_it, inserted] = _imported_resource_handles.emplace(external, handle);
            if (!inserted)
                return imported_it->second;
            node._handle_ptr = &imported_it->second;
            ResetResourceNodeVersions(node);
            _external_resources[handle._id] = node;
            return imported_it->second;
        }

        GpuResource* RenderGraph::Export(RGHandle handle)
        {
            auto *node = GetResourceNode(handle);
            if (node == nullptr || handle._version >= node->_versions.size())
                return nullptr;
            node->_is_exported = true;
            if (node->_is_transient)
                CreatePhysicalResources(handle);
            return node->GetResource();
        }

        RGHandle RenderGraph::GetTexture(const String &name)
        {
            if (auto iter = _transient_tex_handles.find(name); iter != _transient_tex_handles.end())
                return iter->second;
            return RGHandle(0u);
        }

        RGHandle RenderGraph::GetBuffer(const String &name)
        {
            if (auto iter = _transient_buffer_handles.find(name); iter != _transient_buffer_handles.end())
                return iter->second;
            return RGHandle(0u);
        }

        void RenderGraph::AddPass(const String &name, PassDesc desc, SetupFunction setup_func, ExecuteFunction executor)
        {
            RenderPass *pass = _pass_pool.Alloc();
            pass->_name = name;
            pass->_type = desc._type;
            pass->_is_debugger_internal = desc._is_debugger_internal;
            RenderGraphBuilder builder(*this, *pass);
            setup_func(builder);
            builder.SetCallback(executor);
            _passes.push_back(pass);
            _is_compiled = false;
        }

        bool RenderGraph::ValidateResourceAccesses()
        {
            bool is_valid = true;

            const auto get_texture_subresource_counts = [](const ResourceNode &node, u32 &out_mip_count,
                                                            u32 &out_slice_count)
            {
                out_mip_count = node._is_tex ? node._mip_count : 1u;
                out_slice_count = node._is_tex ? node._array_slice_count : 1u;
            };

            const auto ranges_overlap = [](const ResourceAccess &lhs, const ResourceAccess &rhs)
            {
                if (lhs._all_sub_resources || rhs._all_sub_resources)
                    return true;

                const u64 lhs_mip_end = static_cast<u64>(lhs._mip_level) + lhs._mip_count;
                const u64 rhs_mip_end = static_cast<u64>(rhs._mip_level) + rhs._mip_count;
                const u64 lhs_slice_end = static_cast<u64>(lhs._array_slice) + lhs._array_slice_count;
                const u64 rhs_slice_end = static_cast<u64>(rhs._array_slice) + rhs._array_slice_count;
                return lhs._mip_level < rhs_mip_end && rhs._mip_level < lhs_mip_end &&
                       lhs._array_slice < rhs_slice_end && rhs._array_slice < lhs_slice_end;
            };

            String state_error;
            const auto validate_access = [&](const RenderPass *pass, RGHandle handle, const ResourceAccess &access,
                                             bool is_input) -> ResourceNode *
            {
                auto *node = GetResourceNode(handle);
                if (node == nullptr)
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, resource {}.{} does not exist", pass->_name,
                              handle._id, handle._version);
                    is_valid = false;
                    return nullptr;
                }
                if (handle._version >= node->_versions.size())
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, resource {}.{} has an invalid version", pass->_name,
                              node->_name, handle._version);
                    is_valid = false;
                    return node;
                }

                EResourceState state = EResourceState::kCommon;
                state_error.clear();
                if (!TryUsageToResourceState(access._usage, state, state_error))
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, resource={}, version={}, usage={}, {}",
                              pass->_name, node->_name, handle._version, static_cast<u32>(access._usage), state_error);
                    is_valid = false;
                    return node;
                }

                if (node->_is_transient && is_input && handle._version == 0u &&
                    node->_versions[handle._version]._producer == nullptr)
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, resource={} is read before its first write",
                              pass->_name, node->_name);
                    is_valid = false;
                }

                if (!node->_is_tex)
                {
                    if (HasUsage(access._usage, EResourceUsage::kReadDSV))
                    {
                        LOG_ERROR("RenderGraph validation failed: pass={}, buffer={} cannot be a depth attachment", pass->_name, node->_name);
                        is_valid = false;
                    }
                    if (!access._all_sub_resources)
                    {
                        LOG_ERROR("RenderGraph validation failed: pass={}, buffer={} cannot use a subresource range",
                                  pass->_name, node->_name);
                        is_valid = false;
                    }
                    if (node->_is_transient)
                    {
                        const auto &desc = node->BufferRequest();
                        if (HasUsage(access._usage, EResourceUsage::kReadSRV) &&
                            !RHI::HasAnyFlags(desc._resource._usage, RHI::EBufferUsage::kShaderResource))
                        {
                            LOG_ERROR("RenderGraph validation failed: pass={}, buffer={} has no SRV", pass->_name, node->_name);
                            is_valid = false;
                        }
                        if (HasUsage(access._usage, EResourceUsage::kWriteUAV) &&
                            !RHI::HasAnyFlags(desc._resource._usage, RHI::EBufferUsage::kStorage))
                        {
                            LOG_ERROR("RenderGraph validation failed: pass={}, buffer={} has no UAV capability",
                                      pass->_name, node->_name);
                            is_valid = false;
                        }
                    }
                    return node;
                }

                u32 mip_count = 1u;
                u32 slice_count = 1u;
                get_texture_subresource_counts(*node, mip_count, slice_count);
                if (!access._all_sub_resources &&
                    (access._mip_count == 0u || access._array_slice_count == 0u || access._mip_level >= mip_count ||
                     access._array_slice >= slice_count || access._mip_count > mip_count - access._mip_level ||
                     access._array_slice_count > slice_count - access._array_slice))
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, texture={} has an invalid subresource range "
                              "mip={} count={} slice={} count={}",
                              pass->_name, node->_name, access._mip_level, access._mip_count, access._array_slice,
                              access._array_slice_count);
                    is_valid = false;
                }

                if (node->_is_transient)
                {
                    const auto &desc = node->TextureRequest()._key._resource;
                    if (HasUsage(access._usage, EResourceUsage::kWriteRTV) && !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kColorAttachment))
                    {
                        LOG_ERROR("RenderGraph validation failed: pass={}, texture={} is not a color target",
                                  pass->_name, node->_name);
                        is_valid = false;
                    }
                    if ((HasUsage(access._usage, EResourceUsage::kDSV) || HasUsage(access._usage, EResourceUsage::kReadDSV)) &&
                        !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kDepthStencilAttachment))
                    {
                        LOG_ERROR("RenderGraph validation failed: pass={}, texture={} is not a depth target",
                                  pass->_name, node->_name);
                        is_valid = false;
                    }
                    if (HasUsage(access._usage, EResourceUsage::kWriteUAV) && !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kStorage))
                    {
                        LOG_ERROR("RenderGraph validation failed: pass={}, texture={} has no UAV capability",
                                  pass->_name, node->_name);
                        is_valid = false;
                    }
                }
                return node;
            };

            const auto validate_access_pair = [&](const RenderPass *pass, const ResourceAccessRecord &lhs,
                                                  const ResourceAccessRecord &rhs)
            {
                // Versions share one physical allocation; overlapping incompatible states are illegal even across logical versions.
                if (lhs._handle._id != rhs._handle._id ||
                    !ranges_overlap(lhs._access, rhs._access))
                    return;

                auto *node = GetResourceNode(lhs._handle);
                const EResourceUsage combined_usage = lhs._access._usage | rhs._access._usage;
                EResourceState state = EResourceState::kCommon;
                state_error.clear();
                if (!TryUsageToResourceState(combined_usage, state, state_error))
                {
                    LOG_ERROR("RenderGraph validation failed: pass={}, resource={}, version={}, combined usage={}, {}",
                              pass->_name, node != nullptr ? node->_name : String("unknown"), lhs._handle._version,
                              static_cast<u32>(combined_usage), state_error);
                    is_valid = false;
                }
            };

            for (const auto *pass: _passes)
            {
                for (const auto &record: pass->_input_access_records)
                    validate_access(pass, record._handle, record._access, true);
                for (const auto &record: pass->_output_access_records)
                    validate_access(pass, record._handle, record._access, false);

                for (size_t lhs_index = 0u; lhs_index < pass->_input_access_records.size(); ++lhs_index)
                {
                    for (size_t rhs_index = lhs_index + 1u; rhs_index < pass->_input_access_records.size(); ++rhs_index)
                        validate_access_pair(pass, pass->_input_access_records[lhs_index],
                                             pass->_input_access_records[rhs_index]);
                }
                for (size_t lhs_index = 0u; lhs_index < pass->_output_access_records.size(); ++lhs_index)
                {
                    for (size_t rhs_index = lhs_index + 1u; rhs_index < pass->_output_access_records.size(); ++rhs_index)
                        validate_access_pair(pass, pass->_output_access_records[lhs_index],
                                             pass->_output_access_records[rhs_index]);
                }
                for (const auto &input_record: pass->_input_access_records)
                {
                    for (const auto &output_record: pass->_output_access_records)
                        validate_access_pair(pass, input_record, output_record);
                }
            }
            return is_valid;
        }

        bool RenderGraph::CompileResourceUsages()
        {
            PROFILE_BLOCK_CPU("RenderGraph::CompileResourceUsages")
            _compiled_passes.clear();
            _compiled_passes.reserve(_sorted_passes.size());
            bool is_valid = true;

            const auto compile_access = [&](CompiledRenderPass &compiled_pass, RGHandle handle, const ResourceAccess &access)
            {
                auto *node = GetResourceNode(handle);
                if (node == nullptr)
                {
                    LOG_ERROR("RenderGraph::CompileResourceUsages: missing resource {}.{}", handle._id, handle._version);
                    is_valid = false;
                    return;
                }

                EResourceState required_state = EResourceState::kCommon;
                String state_error;
                if (!TryUsageToResourceState(access._usage, required_state, state_error))
                {
                    LOG_ERROR("RenderGraph::CompileResourceUsages: invalid usage in pass={}, resource={}, version={}, {}",
                              compiled_pass._pass ? compiled_pass._pass->_name : String("unknown"), node->_name,
                              handle._version, state_error);
                    is_valid = false;
                    return;
                }

                if (access._all_sub_resources || !node->_is_tex)
                {
                    compiled_pass._resource_usages.push_back({handle, required_state, kTotalSubRes});
                    return;
                }

                const u32 mip_count = std::max<u32>(1u, access._mip_count);
                const u32 slice_count = std::max<u32>(1u, access._array_slice_count);
                const auto format = node->TextureRequest()._key._resource._format;
                // This compatibility range addresses both depth/stencil aspects, but only the declared mips and layers.
                const u32 plane_count = RHI::HasAnyFlags(RHI::GetFormatInfo(format)._aspects, RHI::EFormatAspect::kStencil) ? 2u : 1u;
                for (u32 plane = 0; plane < plane_count; ++plane)
                {
                    for (u32 slice = 0u; slice < slice_count; ++slice)
                    {
                        const u32 array_slice = access._array_slice + slice;
                        for (u32 mip = 0u; mip < mip_count; ++mip)
                        {
                            const u32 mip_level = access._mip_level + mip;
                            const u32 subresource = plane * node->_array_slice_count * node->_mip_count + array_slice * node->_mip_count + mip_level;
                            compiled_pass._resource_usages.push_back({handle, required_state, subresource});
                        }
                    }
                }
            };

            for (u32 pass_index = 0u; pass_index < _sorted_passes.size(); ++pass_index)
            {
                auto *pass = _sorted_passes[pass_index];
                auto &compiled_pass = _compiled_passes.emplace_back();
                compiled_pass._pass = pass;
                compiled_pass._submission_index = pass_index;
                const size_t access_count = pass->_input_access_records.size() + pass->_output_access_records.size();
                compiled_pass._resource_usages.reserve(access_count);

                for (const auto &record: pass->_input_access_records)
                    compile_access(compiled_pass, record._handle, record._access);
                for (const auto &record: pass->_output_access_records)
                    compile_access(compiled_pass, record._handle, record._access);
            }

            HashMap<u32, u32> transient_last_usage_passes;
            HashMap<u32, RGHandle> transient_last_usage_handles;
            for (u32 pass_index = 0u; pass_index < _compiled_passes.size(); ++pass_index)
            {
                for (const auto &usage: _compiled_passes[pass_index]._resource_usages)
                {
                    const auto *node = GetResourceNode(usage._handle);
                    if (node == nullptr || !node->_is_transient)
                        continue;
                    transient_last_usage_passes[usage._handle._id] = pass_index;
                    transient_last_usage_handles[usage._handle._id] = usage._handle;
                }
            }
            for (const auto &[resource_id, pass_index]: transient_last_usage_passes)
            {
                _compiled_passes[pass_index]._final_resource_usages.push_back(
                    {transient_last_usage_handles.at(resource_id), EResourceState::kCommon, kTotalSubRes});
            }

            if (!is_valid)
            {
                _compiled_passes.clear();
                return false;
            }

            return true;
        }

        bool RenderGraph::Compile()
        {
            PROFILE_BLOCK_CPU("RenderGraph::Compile")

            _compile_stats = {};
            _compile_stats._pass_count = static_cast<u32>(_passes.size());
            const auto count_resources = [&](const auto &resources)
            {
                _compile_stats._resource_count += static_cast<u32>(resources.size());
                for (const auto &[id, node]: resources)
                    _compile_stats._resource_version_count += static_cast<u32>(node._versions.size());
            };
            count_resources(_transient_resources);
            count_resources(_external_resources);

            _sorted_passes.clear();

            if (!ValidateResourceAccesses())
                return false;

            const u32 pass_count = static_cast<u32>(_passes.size());
            _sorted_passes.reserve(pass_count);
            for (u32 i = 0u; i < pass_count; ++i)
            {
                if (_passes[i] != nullptr)
                    _passes[i]->_compile_index = i;
            }

            ScratchScope scratch(GetThreadScratchAllocator());
            ScratchVector<ScratchVector<u32>> pass_dependencies(pass_count, scratch.Resource());
            ScratchVector<u32> in_degrees(pass_count, 0u, scratch.Resource());
            const u32 bitset_words_per_row = (pass_count + 63u) / 64u;
            ScratchVector<u64> edge_seen(static_cast<size_t>(pass_count) * bitset_words_per_row, 0ull, scratch.Resource());

            {
                PROFILE_BLOCK_CPU("RenderGraph::BuildDependency")
                const auto build_dependencies = [&](auto &resources)
                {
                    for (auto& [id, node] : resources)
                    {
                        for (auto& ver : node._versions)
                        {
                            if (!ver._producer)
                                continue;
                            const u32 producer_idx = ver._producer->_compile_index;
                            if (producer_idx >= pass_count || _passes[producer_idx] != ver._producer)
                                continue;

                            for (auto* consumer : ver._consumers)
                            {
                                if (consumer == nullptr || consumer == ver._producer)
                                    continue;
                                const u32 consumer_idx = consumer->_compile_index;
                                if (consumer_idx >= pass_count || _passes[consumer_idx] != consumer)
                                    continue;

                                const size_t word_index = static_cast<size_t>(producer_idx) * bitset_words_per_row + (consumer_idx >> 6u);
                                const u64 bit_mask = 1ull << (consumer_idx & 63u);
                                if ((edge_seen[word_index] & bit_mask) == 0ull)
                                {
                                    edge_seen[word_index] |= bit_mask;
                                    pass_dependencies[producer_idx].push_back(consumer_idx);
                                    in_degrees[consumer_idx]++;
                                    _compile_stats._dependency_edge_count++;
                                }
                            }
                        }
                    }
                };

                build_dependencies(_transient_resources);
                build_dependencies(_external_resources);
            }

            {
                PROFILE_BLOCK_CPU("RenderGraph::TopologicalSort")
                // 拓扑排序
                ScratchVector<u32> queue(scratch.Resource());
                queue.reserve(pass_count);

                for (u32 i = 0u; i < pass_count; ++i)
                {
                    if (_passes[i] != nullptr && in_degrees[i] == 0u)
                        queue.push_back(i);
                }

                for (size_t head = 0u; head < queue.size(); ++head)
                {
                    const u32 p = queue[head];
                    _sorted_passes.push_back(_passes[p]);

                    for (const u32 dep : pass_dependencies[p])
                    {
                        if (--in_degrees[dep] == 0u)
                            queue.push_back(dep);
                    }
                }
            }

            if (_sorted_passes.size() != _passes.size())
            {
                LOG_ERROR("RenderGraph::Compile: cycle detected!");
                return false;
            }
            _compile_stats._compiled_pass_count = static_cast<u32>(_sorted_passes.size());

            {
                PROFILE_BLOCK_CPU("RenderGraph::AnalyzeResourceLifetime")
                // Recompilation must not retain endpoints from the previous compiled order. Both reads and writes
                // occupy storage; imported read-only and transient write-only versions have valid inclusive intervals.
                const auto reset_lifetimes = [](auto &resources)
                {
                    for (auto &[id, node] : resources)
                        for (auto &version : node._versions)
                            version._first_use = version._last_use = -1;
                };
                reset_lifetimes(_external_resources);
                reset_lifetimes(_transient_resources);
                for (i32 i = 0; i < (i32)_sorted_passes.size(); ++i)
                {
                    auto* pass = _sorted_passes[i];
                    const auto touch = [this, i](RGHandle handle)
                    {
                        auto *node = GetResourceNode(handle);
                        auto &ver = node->_versions[handle._version];
                        if (ver._first_use == -1)
                            ver._first_use = i;
                        ver._last_use = i;
                    };
                    for (const auto &handle : pass->_input_handles)
                        touch(handle);
                    for (const auto &handle : pass->_output_handles)
                        touch(handle);
                }
            }
            if (!CompileResourceUsages())
                return false;
            for (const auto &compiled_pass: _compiled_passes)
                _compile_stats._usage_count += static_cast<u32>(compiled_pass._resource_usages.size());
            if (_is_debug)
            {
                _debug_passes.clear();
                LOG_INFO("sorted_passes: ")
                for (const RenderPass *pass: _sorted_passes)
                {
                    LOG_INFO("pass: {}", pass->_name);
                    auto debug_pass = *pass;
                    debug_pass.SetCallback({});
                    _debug_passes.push_back(std::move(debug_pass));
                }
                _is_debug = false;
                ExportToFile(L"render_graph.dot");
                ExportTimelineToFile(L"render_graph_timeline.dot");
            }

            _is_compiled = true;
            return true;
        }

        bool RenderGraph::Execute(GraphicsContext& context, const RenderPassContext &data)
        {
            SubmissionTraceScope graph_trace(data._frame._frame_index, ESubmissionTracePhase::kGraph);
            const u64 execution_id = s_next_execution_id.fetch_add(1u, std::memory_order_relaxed) + 1u;
#if AILU_ENABLE_FRAME_DEBUGGER
            auto *capture_session = FrameDebugger::FrameCaptureService::ActiveSession();
            Ref<const RenderGraphDebugSnapshot> capture_snapshot;
#endif
            const auto make_debug_snapshot = [&data, execution_id]()
            {
                RenderGraphDebugSnapshot snapshot;
                snapshot._frame_index = data._frame._frame_index;
                snapshot._source_camera_id = data._view._source_camera_id;
                snapshot._request_sequence = data._view._request_sequence;
                snapshot._scene_identity = data._view._scene_identity;
                snapshot._array_slice = data._view._array_slice;
                snapshot._camera_runtime_id = data._view._camera != nullptr ? data._view._camera->RuntimeId() : 0u;
                snapshot._view_id = data._view._view_id != 0u ? data._view._view_id : snapshot._camera_runtime_id;
                snapshot._camera_name = data._view._camera != nullptr ? data._view._camera->Name() : String("Unknown camera");
                if (data._view._camera != nullptr)
                {
                    snapshot._camera_near = data._view._camera->Near();
                    snapshot._camera_far = data._view._camera->Far();
                    snapshot._camera_is_perspective = data._view._camera->Type() == ECameraType::kPerspective;
                    snapshot._depth_linearization_available = std::isfinite(snapshot._camera_near) &&
                        std::isfinite(snapshot._camera_far) && snapshot._camera_near > 0.0f &&
                        snapshot._camera_far > snapshot._camera_near;
                }
                snapshot._execution_id = execution_id;
                return snapshot;
            };
            const auto publish_debug_snapshot = [&](RenderGraphDebugSnapshot snapshot)
            {
#if AILU_ENABLE_FRAME_DEBUGGER
                if (capture_session != nullptr)
                  {
                    capture_snapshot = capture_session->CaptureGraphSnapshot(snapshot);
                      if (capture_snapshot)
                          FrameDebugger::CapturedTextureCapture::PrepareGraph(*capture_session, *capture_snapshot);
                  }
#endif
                std::lock_guard lock(_debug_snapshot_mutex);
                std::erase_if(_debug_snapshots, [&snapshot](const auto &entry)
                {
                    return entry._frame_index + 1u < snapshot._frame_index;
                });
                const auto current = std::find_if(_debug_snapshots.begin(), _debug_snapshots.end(),
                    [&snapshot](const auto &entry)
                    {
                        return entry._view_id == snapshot._view_id;
                    });
                if (current == _debug_snapshots.end())
                    _debug_snapshots.emplace_back(std::move(snapshot));
                else
                    *current = std::move(snapshot);
            };

            if (!_is_compiled && !Compile())
            {
                auto snapshot = make_debug_snapshot();
                snapshot._execution_status = "RenderGraph compilation failed";
                publish_debug_snapshot(std::move(snapshot));
                return false;
            }
            if (!PrepareResources())
            {
                auto snapshot = make_debug_snapshot();
                snapshot._execution_status = "RenderGraph resource preparation failed";
                publish_debug_snapshot(std::move(snapshot));
                return false;
            }

            const u64 camera_runtime_id = data._view._camera != nullptr ? data._view._camera->RuntimeId() : 0u;
            const u64 view_id = data._view._view_id != 0u ? data._view._view_id : camera_runtime_id;
            const bool lifetime_debug = _lifetime_debug_enabled.load(std::memory_order_relaxed);
            bool collect_debug_snapshot = _debug_enabled.load(std::memory_order_relaxed) || lifetime_debug;
#if AILU_ENABLE_FRAME_DEBUGGER
            collect_debug_snapshot = collect_debug_snapshot || (capture_session != nullptr);
#endif
            if (collect_debug_snapshot)
            {
                RenderGraphDebugSnapshot debug_snapshot = make_debug_snapshot();
                bool collect_lifetimes = lifetime_debug;
#if AILU_ENABLE_FRAME_DEBUGGER
                collect_lifetimes = collect_lifetimes || capture_session != nullptr;
#endif
                if (collect_lifetimes)
                    debug_snapshot._resources = GetCompiledResourceSnapshots();
                debug_snapshot._textures.reserve(_external_resources.size() + _transient_resources.size());
                const auto collect_textures = [&debug_snapshot](const auto &resources)
                {
                    for (const auto &[id, node]: resources)
                    {
                        if (!node._is_tex || node._versions.empty())
                            continue;
                        RenderGraphTextureSnapshot texture_snapshot;
                        texture_snapshot._handle = node._versions.back()._handle;
                        texture_snapshot._name = node._name;
                        texture_snapshot._volume_alpha_interpretation = node._volume_alpha_interpretation;
                        texture_snapshot._is_imported = node._is_external;
                        texture_snapshot._is_transient = node._is_transient;
                        texture_snapshot._is_allocated = node._is_external ? node._extern_raw_res != nullptr : node._is_allocated;
                        if (auto *texture = static_cast<Texture *>(node.GetResource()); texture != nullptr)
                        {
                            texture_snapshot._physical_desc = texture->GetPhysicalTextureDesc();
                            texture_snapshot._has_physical_desc = true;
                        }
                        else
                        {
                            texture_snapshot._physical_desc = node.TextureRequest()._key._resource;
                            texture_snapshot._has_physical_desc = true;
                        }
                        debug_snapshot._textures.emplace_back(std::move(texture_snapshot));
                    }
                };
                collect_textures(_external_resources);
                collect_textures(_transient_resources);
                ScratchScope snapshot_scratch(GetThreadScratchAllocator());
                ScratchHashMap<StringView, u32> pass_name_ordinals(snapshot_scratch.Resource());
                debug_snapshot._passes.reserve(_compiled_passes.size());
                for (u32 pass_index = 0u; pass_index < _compiled_passes.size(); ++pass_index)
                {
                    const auto &compiled_pass = _compiled_passes[pass_index];
                    if (compiled_pass._pass == nullptr)
                        continue;
                    RenderGraphPassSnapshot pass_snapshot;
                    pass_snapshot._name = compiled_pass._pass->_name;
                    pass_snapshot._type = compiled_pass._pass->_type;
                    pass_snapshot._is_debugger_internal = compiled_pass._pass->_is_debugger_internal;
                    pass_snapshot._sorted_index = pass_index;
                    pass_snapshot._name_ordinal = pass_name_ordinals[compiled_pass._pass->_name]++;
                    pass_snapshot._record_index = GetPassRecordIndex(compiled_pass);
                    const auto &input_records = compiled_pass._pass->_input_access_records;
                    const auto &output_records = compiled_pass._pass->_output_access_records;
                    pass_snapshot._accesses.reserve(input_records.size() + output_records.size());
                    const auto append_accesses = [this, &pass_snapshot](const Vector<ResourceAccessRecord> &records,
                                                                         bool is_output)
                    {
                        for (u32 access_index = 0u; access_index < records.size(); ++access_index)
                        {
                            const auto &record = records[access_index];
                            RenderGraphPassAccessSnapshot access_snapshot;
                            access_snapshot._handle = record._handle;
                            access_snapshot._access = record._access;
                            access_snapshot._access_index = access_index;
                            access_snapshot._is_output = is_output;
                            if (const auto *node = GetResourceNode(record._handle); node != nullptr)
                            {
                                access_snapshot._resource_name = node->_name;
                                access_snapshot._is_texture = node->_is_tex;
                                access_snapshot._runtime_instance_id = reinterpret_cast<u64>(node->GetResource());
                                access_snapshot._is_imported = node->_is_external;
                                access_snapshot._is_allocated = node->_is_external
                                    ? node->_extern_raw_res != nullptr : node->_is_allocated;
                                if (record._handle._version < node->_versions.size())
                                    access_snapshot._has_producer = node->_versions[record._handle._version]._producer != nullptr;
                            }
                            pass_snapshot._accesses.emplace_back(std::move(access_snapshot));
                        }
                    };
                    append_accesses(input_records, false);
                    append_accesses(output_records, true);
                    debug_snapshot._passes.emplace_back(std::move(pass_snapshot));
                }
#if AILU_ENABLE_FRAME_DEBUGGER
                // Preserve resource-labelled logical edges even when Compile deduplicates scheduling edges between pass pairs.
                const auto resolve_record_index = [this](const RenderPass *pass) -> u32
                {
                    if (pass != nullptr)
                    {
                        const u32 idx = pass->_compile_index;
                        if (idx < _passes.size() && _passes[idx] == pass)
                            return idx;
                    }
                    const auto found = std::find(_passes.begin(), _passes.end(), pass);
                    return static_cast<u32>(std::distance(_passes.begin(), found));
                };
                const auto collect_dependencies = [this, &debug_snapshot, capture_session, &resolve_record_index](const auto &resources)
                {
                    for (const auto &[id, node] : resources)
                        for (const auto &version : node._versions)
                        {
                            if (version._producer == nullptr)
                                continue;
                            const u32 producer_record_index = resolve_record_index(version._producer);
                            const auto append_dependency = [&](RenderGraphDependencySnapshot dependency)
                            {
                                // Charge vector growth and temporary/captured storage before capture-only allocation.
                                if (capture_session->TryReserveCaptureMemory(4u * sizeof(RenderGraphDependencySnapshot)))
                                    debug_snapshot._dependencies.push_back(std::move(dependency));
                            };
                            for (auto consumer_entry = version._consumers.begin(); consumer_entry != version._consumers.end(); ++consumer_entry)
                            {
                                const auto *consumer = *consumer_entry;
                                if (consumer == version._producer || std::find(version._consumers.begin(), consumer_entry, consumer) != consumer_entry)
                                    continue;
                                const u32 consumer_record_index = resolve_record_index(consumer);
                                bool has_access = false;
                                for (const auto &access : consumer->_input_access_records)
                                    if (access._handle == version._handle)
                                    {
                                        has_access = true;
                                        append_dependency({producer_record_index, consumer_record_index, version._handle, access._access, false});
                                    }
                                // WriteAfter creates ordering without declaring a GPU input read.
                                if (!has_access)
                                    append_dependency({producer_record_index, consumer_record_index, version._handle, {}, true});
                            }
                        }
                };
                if (capture_session != nullptr)
                {
                    collect_dependencies(_external_resources);
                    collect_dependencies(_transient_resources);
                }
#endif
                publish_debug_snapshot(std::move(debug_snapshot));
            }

            PROFILE_BLOCK_CPU("RenderGraph::Execute")
            // ExecuteCommandBuffer 只把命令推给 worker，前面这段 pass 循环就是纯 CPU 命令录制时间。
            const auto record_start = std::chrono::steady_clock::now();
            for (const auto &compiled_pass: _compiled_passes)
            {
                auto *pass = compiled_pass._pass;
                if (pass == nullptr)
                    continue;
                {
                    PROFILE_BLOCK_CPU(std::format("Frame_{}_FrontendPass_{}", data._frame._frame_index, pass->_name))
                    RecordBoundaryTextureObservers(context, compiled_pass, false);
                    auto cmd = CommandBufferPool::Get(pass->_name);
                    cmd->SetRenderGraph(this);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_snapshot)
                    {
                        FrameDebugger::CapturePassMetadata pass_meta;
                        pass_meta._graph_snapshot = capture_snapshot;
                        pass_meta._sorted_index = static_cast<u32>(&compiled_pass - _compiled_passes.data());
                        pass_meta._submission_index = compiled_pass._submission_index;
                        pass_meta._allow_parallel_recording = compiled_pass._allow_parallel_recording;
                        cmd->SetCapturePassMetadata(pass_meta);
                    }
#endif
                    for (const auto &usage: compiled_pass._resource_usages)
                    {
                        cmd->RequireState(Resolve<GpuResource>(usage._handle), usage._required_state, usage._sub_resource);
                    }
                    RenderGraphImageCaptureBridge::TryCaptureActivePassInputs(*this, compiled_pass, *cmd, view_id, data._frame._frame_index, &data._view);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_snapshot)
                        FrameDebugger::CapturedTextureCapture::RecordPass(*capture_session, *this, compiled_pass, *cmd, *capture_snapshot, false);
#endif
                    {
                        PROFILE_BLOCK_GPU(cmd.get(), pass->_name)
                        s_executing_graph = this;
                        s_executing_pass = pass;
                        pass->Execute(*this, cmd.get(), data);
                        s_executing_pass = nullptr;
                        s_executing_graph = nullptr;
                    }
                    RenderGraphImageCaptureBridge::TryCaptureActivePassOutputs(*this, compiled_pass, *cmd, view_id, data._frame._frame_index, &data._view);
#if AILU_ENABLE_FRAME_DEBUGGER
                    if (capture_snapshot)
                        FrameDebugger::CapturedTextureCapture::RecordPass(*capture_session, *this, compiled_pass, *cmd, *capture_snapshot, true);
#endif
                    for (const auto &usage: compiled_pass._final_resource_usages)
                        cmd->RequireState(Resolve<GpuResource>(usage._handle), usage._required_state, usage._sub_resource);
                    context.ExecuteCommandBuffer(cmd);
                    CommandBufferPool::Release(cmd);
                    RecordBoundaryTextureObservers(context, compiled_pass, true);
                }
            }
            // ExecuteCommandBuffer 只把命令推给 worker，上面这段 pass 循环就是纯 CPU 命令录制时间。
            // Standalone/native validation graphs have no admitted frame and retain their legacy diagnostic statistics domain.
            const u64 statistics_frame_id = context.HasProducingFrame() ? data._frame._frame_index : context.GetFrameCount();
            auto &record_stats = RenderingStates::FrontendData(statistics_frame_id);
            record_stats.CpuRenderRecordingTimeMs += static_cast<f32>(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - record_start).count());
            if (record_stats.CpuRenderRecordingFrameCount < 0xFFFFu)
                ++record_stats.CpuRenderRecordingFrameCount;
            return true;
        }

        Vector<RenderGraphDebugSnapshot> RenderGraph::GetDebugSnapshots() const
        {
            std::lock_guard lock(_debug_snapshot_mutex);
            return _debug_snapshots;
        }

        Vector<RenderGraphResourceSnapshot> RenderGraph::GetCompiledResourceSnapshots() const
        {
            Vector<RenderGraphResourceSnapshot> snapshots;
            if (!_is_compiled)
                return snapshots;
            snapshots.reserve(_external_resources.size() + _transient_resources.size());
            const auto collect = [&snapshots](const auto &resources)
            {
                for (const auto &[id, node] : resources)
                {
                    if (node._versions.empty())
                        continue;
                    auto &snapshot = snapshots.emplace_back();
                    snapshot._handle = node._versions.back()._handle;
                    snapshot._name = node._name;
                    snapshot._is_texture = node._is_tex;
                    snapshot._is_imported = node._is_external;
                    snapshot._is_transient = node._is_transient;
                    snapshot._is_exported = node._is_exported;
                    snapshot._versions.reserve(node._versions.size());
                    for (const auto &version : node._versions)
                    {
                        snapshot._versions.push_back({version._handle, version._first_use, version._last_use});
                        if (version._first_use < 0)
                            continue;
                        snapshot._first_use = snapshot._first_use < 0 ? version._first_use : std::min(snapshot._first_use, version._first_use);
                        snapshot._last_use = std::max(snapshot._last_use, version._last_use);
                    }
                    if (node._is_tex)
                    {
                        const auto *texture = dynamic_cast<const Texture *>(node.GetResource());
                        snapshot._texture_desc = texture != nullptr ? texture->GetPhysicalTextureDesc() : node.TextureRequest()._key._resource;
                        snapshot._has_estimated_size = EstimateTextureBytes(snapshot._texture_desc, snapshot._estimated_size_bytes);
                    }
                    else if (const auto *buffer = dynamic_cast<const GPUBuffer *>(node.GetResource()); buffer != nullptr)
                    {
                        snapshot._buffer_desc = buffer->GetResourceDesc();
                        snapshot._estimated_size_bytes = snapshot._buffer_desc._size;
                        snapshot._has_estimated_size = true;
                    }
                    else if (!node._is_external)
                    {
                        snapshot._buffer_desc = node.BufferRequest()._resource;
                        snapshot._estimated_size_bytes = snapshot._buffer_desc._size;
                        snapshot._has_estimated_size = true;
                    }
                }
            };
            collect(_external_resources);
            collect(_transient_resources);
            std::sort(snapshots.begin(), snapshots.end(), [](const auto &left, const auto &right) { return left._handle._id < right._handle._id; });
            return snapshots;
        }

        String RenderGraph::GetResourceName(RGHandle handle) const
        {
            if (auto *node = const_cast<RenderGraph *>(this)->GetResourceNode(handle); node != nullptr)
                return node->_name;
            return {};
        }

        bool RenderGraph::GetUniqueTextureHandle(StringView name, RGHandle &out_handle) const
        {
            bool found = false;
            const auto find_in = [&](const auto &resources)
            {
                for (const auto &[id, node]: resources)
                {
                    if (!node._is_tex || node._name != name || node._versions.empty())
                        continue;
                    if (found)
                        return false;
                    out_handle = node._versions.back()._handle;
                    found = true;
                }
                return true;
            };
            return find_in(_external_resources) && find_in(_transient_resources) && found;
        }

        bool RenderGraph::GetPassAccessTextureHandle(u32 pass_record_index, StringView pass_name, u32 access_index,
                                                     bool is_output, StringView resource_name,
                                                     RGHandle &out_handle) const
        {
            if (pass_record_index >= _passes.size())
                return false;
            const RenderPass *pass = _passes[pass_record_index];
            if (pass == nullptr || pass->_name != pass_name)
                return false;
            const auto &records = is_output ? pass->_output_access_records : pass->_input_access_records;
            if (access_index >= records.size() || GetResourceName(records[access_index]._handle) != resource_name)
                return false;
            const auto *node = const_cast<RenderGraph *>(this)->GetResourceNode(records[access_index]._handle);
            if (node == nullptr || !node->_is_tex)
                return false;
            out_handle = records[access_index]._handle;
            return true;
        }

        bool RenderGraph::AddBoundaryPreviewPass(u32 pass_record_index, StringView pass_name, u32 access_index,
                                                 bool is_output, StringView resource_name,
                                                 RenderTexture *preview_target, Ref<Material> blit_material,
                                                 u16 source_view_index, u16 blit_pass_index, u32 mip_level, u32 array_slice,
                                                 std::function<bool()> request_is_current)
        {
            if (preview_target == nullptr || blit_material == nullptr || !request_is_current ||
                pass_record_index >= _passes.size())
                return false;
            RenderPass *target_pass = _passes[pass_record_index];
            if (target_pass == nullptr || target_pass->_name != pass_name)
                return false;

            const auto &records = is_output ? target_pass->_output_access_records : target_pass->_input_access_records;
            if (access_index >= records.size())
                return false;
            const ResourceAccessRecord &selected_access = records[access_index];
            if (GetResourceName(selected_access._handle) != resource_name)
                return false;
            if (is_output && selected_access._access._store == ELoadStoreAction::kNotCare)
                return false;
            RHI::TextureDesc source_desc{};
            if (!GetPhysicalTextureDesc(selected_access._handle, source_desc) ||
                mip_level >= source_desc._mip_levels || array_slice >= source_desc._array_layers)
                return false;

            const RGHandle preview_target_handle = Import(preview_target);
            RGHandle preview_output_handle{};
            const RGHandle source_handle = selected_access._handle;
            const auto source_dimension = TextureDimensionFromPoolKey(GetTextureCreateDesc(source_handle)._key);
            const bool source_is_array = source_dimension == ETextureDimension::kTex2DArray ||
                source_dimension == ETextureDimension::kCube || source_dimension == ETextureDimension::kCubeArray;
            const char *source_binding = DebugTexturePreviewBinding(source_desc._format, source_is_array);
            const bool typed_binding = GetDebugTextureSampleKind(source_desc._format) != EDebugTextureSampleKind::kFloat || source_is_array;
            PassDesc preview_desc;
            preview_desc._is_debugger_internal = true;
            AddPass("RenderGraphTextureBoundaryPreview", preview_desc,
                [source_handle, preview_target_handle, &preview_output_handle, mip_level, array_slice](RenderGraphBuilder &builder)
                {
                    builder.ReadRange(source_handle, EResourceUsage::kReadSRV, mip_level, 1u, array_slice, 1u);
                    preview_output_handle = builder.Write(preview_target_handle, EResourceUsage::kWriteRTV);
                },
                [source_handle, preview_target_handle, blit_material, request_is_current, source_view_index, blit_pass_index, source_binding, typed_binding]
                (RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
                {
                    if (!request_is_current())
                        return;
                    auto *source = graph.Resolve<Texture>(source_handle);
                    auto *target = graph.Resolve<RenderTexture>(preview_target_handle);
                    if (source == nullptr || target == nullptr)
                        return;
                    if (typed_binding)
                    {
                        cmd->SetRenderTarget(target);
                        cmd->SetGlobalTexture(source_binding, source, source_view_index);
                        cmd->DrawFullScreenQuad(blit_material.get(), blit_pass_index);
                    }
                    else
                        cmd->Blit(source, target, source_view_index, RenderTexture::kMainRTVIndex, blit_material.get(), blit_pass_index);
                });

            if (!is_output)
            {
                RenderGraphBuilder target_builder(*this, *target_pass);
                target_builder.Read(preview_output_handle, EResourceUsage::kReadSRV);
            }
            return true;
        }

        void RenderGraph::SetTextureDebugSemantic(RGHandle handle, EVolumeTextureAlphaInterpretation meaning)
        {
            if (auto *node = GetResourceNode(handle); node && node->_is_tex) node->_volume_alpha_interpretation = meaning;
        }

        void RenderGraph::SetResourceDebugName(RGHandle handle, StringView name)
        {
            if (auto *node = GetResourceNode(handle); node && !name.empty()) node->_name = String(name);
        }

        EVolumeTextureAlphaInterpretation RenderGraph::GetTextureDebugSemantic(RGHandle handle) const
        {
            const auto *node = const_cast<RenderGraph *>(this)->GetResourceNode(handle);
            return node && node->_is_tex ? node->_volume_alpha_interpretation : EVolumeTextureAlphaInterpretation::kUnspecified;
        }

        bool RenderGraph::AddBoundaryTextureObserver(u32 pass_record_index, StringView pass_name, u32 access_index, bool is_output,
            StringView resource_name, u32 mip_level, Ref<RenderTexture> color, Ref<RenderTexture> depth,
            std::function<void(Texture *, CommandBuffer *)> draw, std::function<bool()> request_is_current)
        {
            RGHandle source;
            if (!color || !draw || !request_is_current ||
                !GetPassAccessTextureHandle(pass_record_index, pass_name, access_index, is_output, resource_name, source)) return false;
            const auto &access = (is_output ? _passes[pass_record_index]->_output_access_records :
                _passes[pass_record_index]->_input_access_records)[access_index]._access;
            if ((is_output && access._store == ELoadStoreAction::kNotCare) ||
                (!access._all_sub_resources && (mip_level < access._mip_level || mip_level - access._mip_level >= access._mip_count ||
                    access._array_slice != 0u || access._array_slice_count == 0u))) return false;
            auto *node = GetResourceNode(source);
            if (!node || (!is_output && !node->_is_external && node->_versions[source._version]._producer == nullptr)) return false;
            RHI::TextureDesc desc;
            if (!GetPhysicalTextureDesc(source, desc) || mip_level >= desc._mip_levels || desc._dimension != RHI::ETextureDimension::k3D) return false;
            _boundary_texture_observers.push_back({pass_record_index, source, mip_level, is_output,
                std::move(color), std::move(depth), std::move(draw), std::move(request_is_current)});
            return true;
        }

        void RenderGraph::RecordBoundaryTextureObservers(GraphicsContext &context, const CompiledRenderPass &pass, bool is_output)
        {
            if (_boundary_texture_observers.empty()) return;
            const u32 record = GetPassRecordIndex(pass);
            for (const auto &observer : _boundary_texture_observers)
            {
                if (observer._pass_record_index != record || observer._is_output != is_output || !observer._request_is_current()) continue;
                auto *source = Resolve<Texture>(observer._source);
                if (!source) continue;
                const auto state = std::find_if(pass._resource_usages.begin(), pass._resource_usages.end(), [&observer](const auto &usage)
                {
                    return usage._handle == observer._source && (usage._sub_resource == kTotalSubRes || usage._sub_resource == observer._mip_level);
                });
                if (state == pass._resource_usages.end()) continue;
                auto restore_state = state->_required_state;
                if (is_output)
                    for (const auto &usage : pass._final_resource_usages)
                        if (usage._handle == observer._source && (usage._sub_resource == kTotalSubRes || usage._sub_resource == observer._mip_level))
                            restore_state = usage._required_state;
                // These independent command buffers are submitted in the exact same FIFO as the original pass, before any subsequent physical overwrite.
                // They do not modify the original pass's camera, material, targets or recording metadata.
                auto command = CommandBufferPool::Get("RenderGraphVolumeBoundaryPreview");
                command->RequireState(source, EResourceState::kAllShaderResource, observer._mip_level);
                command->RequireState(observer._color.get(), EResourceState::kRenderTarget);
                if (observer._depth) command->RequireState(observer._depth.get(), EResourceState::kDepthWrite);
                observer._draw(source, command.get());
                Vector<RenderTexture *> no_targets;
                command->SetRenderTargets(no_targets, nullptr);
                command->RequireState(source, restore_state, observer._mip_level);
                command->RequireState(observer._color.get(), EResourceState::kAllShaderResource);
                context.ExecuteCommandBuffer(command);
                CommandBufferPool::Release(command);
            }
        }

        TextureCreateDesc RenderGraph::GetTextureCreateDesc(RGHandle handle) const
        {
            if (const auto *node = const_cast<RenderGraph *>(this)->GetResourceNode(handle); node && node->_is_tex)
                return node->TextureRequest();
            return {};
        }

        bool RenderGraph::GetPhysicalTextureDesc(RGHandle handle, RHI::TextureDesc &out_desc) const
        {
            const auto *node = const_cast<RenderGraph *>(this)->GetResourceNode(handle);
            if (node == nullptr || !node->_is_tex)
                return false;
            if (node->_is_external)
            {
                const auto *texture = dynamic_cast<const Texture *>(node->_extern_raw_res);
                if (texture == nullptr)
                    return false;
                out_desc = texture->GetPhysicalTextureDesc();
                return true;
            }
            out_desc = node->TextureRequest()._key._resource;
            return true;
        }

        u32 RenderGraph::GetPassRecordIndex(const CompiledRenderPass &compiled_pass) const
        {
            if (compiled_pass._pass != nullptr)
            {
                const u32 idx = compiled_pass._pass->_compile_index;
                if (idx < _passes.size() && _passes[idx] == compiled_pass._pass)
                    return idx;
            }
            const auto found = std::find(_passes.begin(), _passes.end(), compiled_pass._pass);
            return found != _passes.end() ? static_cast<u32>(std::distance(_passes.begin(), found)) : ~0u;
        }

        u32 RenderGraph::GetPassNameOrdinal(const CompiledRenderPass &compiled_pass) const
        {
            u32 ordinal = 0u;
            for (const auto &candidate: _compiled_passes)
            {
                if (&candidate == &compiled_pass)
                    break;
                if (candidate._pass != nullptr && compiled_pass._pass != nullptr &&
                    candidate._pass->_name == compiled_pass._pass->_name)
                    ++ordinal;
            }
            return ordinal;
        }
        void RenderGraph::ExportToFile(const WString &filename)
        {
            std::string buffer;

            const auto escape_dot = [](StringView text)
            {
                String escaped;
                escaped.reserve(text.size() + 16u);
                for (char c: text)
                {
                    switch (c)
                    {
                    case '\\': escaped += "\\\\"; break;
                    case '"': escaped += "\\\""; break;
                    case '\n': escaped += "\\n"; break;
                    case '\r': break;
                    default: escaped.push_back(c); break;
                    }
                }
                return escaped;
            };
            const auto escape_html = [](StringView text)
            {
                String escaped;
                escaped.reserve(text.size() + 16u);
                for (char c: text)
                {
                    switch (c)
                    {
                    case '&': escaped += "&amp;"; break;
                    case '<': escaped += "&lt;"; break;
                    case '>': escaped += "&gt;"; break;
                    case '"': escaped += "&quot;"; break;
                    case '\n': escaped += "<BR ALIGN=\"LEFT\"/>"; break;
                    case '\r': break;
                    default: escaped.push_back(c); break;
                    }
                }
                return escaped;
            };
            const auto join_strings = [](const Vector<String> &items, StringView separator)
            {
                if (items.empty())
                    return String("none");
                String result;
                for (u32 i = 0; i < items.size(); ++i)
                {
                    if (i != 0u)
                        result += separator;
                    result += items[i];
                }
                return result;
            };
            const auto pass_type_name = [](EPassType type)
            {
                switch (type)
                {
                case EPassType::kGraphics: return String("Graphics");
                case EPassType::kCompute: return String("Compute");
                case EPassType::kAsyncCompute: return String("AsyncCompute");
                case EPassType::kCopy: return String("Copy");
                case EPassType::kRayTracing: return String("RayTracing");
                default: return String("Unknown");
                }
            };
            const auto pass_type_color = [](EPassType type)
            {
                switch (type)
                {
                case EPassType::kGraphics: return String("#D8F5D0");
                case EPassType::kCompute: return String("#D8E9FF");
                case EPassType::kAsyncCompute: return String("#FFE4BF");
                case EPassType::kCopy: return String("#FFF3A6");
                case EPassType::kRayTracing: return String("#E5D0F5");
                default: return String("#E5E5E5");
                }
            };
            const auto load_store_name = [](ELoadStoreAction action)
            {
                switch (action)
                {
                case ELoadStoreAction::kLoad: return String("Load");
                case ELoadStoreAction::kStore: return String("Store");
                case ELoadStoreAction::kClear: return String("Clear");
                case ELoadStoreAction::kNotCare: return String("DontCare");
                default: return String("Unknown");
                }
            };
            const auto usage_name = [join_strings](EResourceUsage usage)
            {
                Vector<String> tokens;
                if (HasUsage(usage, EResourceUsage::kReadSRV))
                    tokens.emplace_back("ReadSRV");
                if (HasUsage(usage, EResourceUsage::kWriteUAV))
                    tokens.emplace_back("WriteUAV");
                if (HasUsage(usage, EResourceUsage::kWriteRTV))
                    tokens.emplace_back("WriteRTV");
                if (HasUsage(usage, EResourceUsage::kDSV))
                    tokens.emplace_back("Depth");
                if (HasUsage(usage, EResourceUsage::kReadDSV))
                    tokens.emplace_back("DepthRead");
                if (HasUsage(usage, EResourceUsage::kCopySrc))
                    tokens.emplace_back("CopySrc");
                if (HasUsage(usage, EResourceUsage::kCopyDst))
                    tokens.emplace_back("CopyDst");
                if (HasUsage(usage, EResourceUsage::kIndirectArgument))
                    tokens.emplace_back("IndirectArg");
                if (HasUsage(usage, EResourceUsage::kAccelStructRead))
                    tokens.emplace_back("RTASRead");
                if (HasUsage(usage, EResourceUsage::kAccelStructWrite))
                    tokens.emplace_back("RTASWrite");
                if (HasUsage(usage, EResourceUsage::kVertexBuffer))
                    tokens.emplace_back("VertexBuffer");
                return join_strings(tokens, "|");
            };
            const auto state_name = [](EResourceState state)
            {
                switch (state)
                {
                case EResourceState::kCommon: return String("Common/Present");
                case EResourceState::kRenderTarget: return String("RenderTarget");
                case EResourceState::kUnorderedAccess: return String("UnorderedAccess");
                case EResourceState::kDepthWrite: return String("DepthWrite");
                case EResourceState::kDepthRead: return String("DepthRead");
                case EResourceState::kNonPixelShaderResource: return String("NonPixelSRV");
                case EResourceState::kPixelShaderResource: return String("PixelSRV");
                case EResourceState::kAllShaderResource: return String("AllShaderSRV");
                case EResourceState::kIndirectArgument: return String("IndirectArg");
                case EResourceState::kCopyDest: return String("CopyDest");
                case EResourceState::kCopySource: return String("CopySource");
                case EResourceState::kRaytracingAccelerationStructure: return String("RTAS");
                default: return std::format("0x{:X}", static_cast<u32>(state));
                }
            };
            const auto build_access_label = [&](const ResourceAccess &access, bool is_write)
            {
                Vector<String> parts;
                parts.emplace_back(usage_name(access._usage));
                if (is_write || access._load != ELoadStoreAction::kLoad || access._store != ELoadStoreAction::kStore)
                    parts.emplace_back(std::format("{}->{}", load_store_name(access._load), load_store_name(access._store)));
                if (!access._all_sub_resources)
                {
                    parts.emplace_back(access._mip_count == 1u ? std::format("mip {}", access._mip_level) :
                                       std::format("mip {}..{}", access._mip_level, access._mip_level + access._mip_count - 1u));
                    if (access._array_slice != 0u || access._array_slice_count != 1u)
                    {
                        parts.emplace_back(access._array_slice_count == 1u ? std::format("slice {}", access._array_slice) :
                                           std::format("slice {}..{}", access._array_slice,
                                                       access._array_slice + access._array_slice_count - 1u));
                    }
                }
                return join_strings(parts, ", ");
            };
            const auto build_resource_desc = [&](const ResourceNode &node)
            {
                Vector<String> parts;
                parts.emplace_back(node._is_external ? "External" : "Transient");
                parts.emplace_back(node._is_tex ? "Texture" : "Buffer");
                if (node._is_tex)
                {
                    if (node._is_external)
                    {
                        parts.emplace_back(std::format("mip {}", node._mip_count));
                        if (node._array_slice_count > 1u)
                            parts.emplace_back(std::format("array {}", node._array_slice_count));
                        if (node._is_render_output)
                            parts.emplace_back("RT");
                        if (node._is_depth_resource)
                            parts.emplace_back("Depth");
                    }
                    else
                    {
                        const auto &physical = node.TextureRequest()._key._resource;
                        parts.emplace_back(std::format("{}x{}x{}", physical._extent._width, physical._extent._height, physical._extent._depth));
                        parts.emplace_back(std::format("mip {}", physical._mip_levels));
                        if (physical._array_layers > 1u)
                            parts.emplace_back(std::format("array {}", physical._array_layers));
                        if (RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kColorAttachment))
                            parts.emplace_back("RT");
                        if (RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kDepthStencilAttachment))
                            parts.emplace_back("Depth");
                        if (RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kStorage))
                            parts.emplace_back("UAV");
                    }
                }
                else
                {
                    if (node._is_external)
                        parts.emplace_back("external buffer");
                    else
                    {
                        parts.emplace_back(std::format("size {}", node.BufferRequest()._resource._size));
                        parts.emplace_back(std::format("upload stride {}", node.BufferRequest()._upload_stride));
                        if (node.BufferRequest()._default_views._srv.has_value())
                            parts.emplace_back("SRV");
                        if (node.BufferRequest()._default_views._uav.has_value())
                            parts.emplace_back("UAV");
                    }
                }
                return join_strings(parts, " | ");
            };
            const auto build_pass_resource_list = [&](const RenderPass *pass, bool input)
            {
                Vector<String> items;
                const auto &accesses = input ? pass->_input_access_records : pass->_output_access_records;
                for (const auto &record: accesses)
                {
                    if (const auto *node = GetResourceNode(record._handle); node != nullptr)
                    {
                        items.emplace_back(std::format("{} v{} [{}]", node->_name, record._handle._version,
                                                       build_access_label(record._access, !input)));
                    }
                }
                std::sort(items.begin(), items.end());
                return join_strings(items, "\n");
            };
            const auto build_usage_list = [&](const CompiledRenderPass &compiled_pass)
            {
                Vector<String> items;
                for (const auto &usage: compiled_pass._resource_usages)
                {
                    const auto *node = GetResourceNode(usage._handle);
                    const String resource_name = node != nullptr ? node->_name : String("null");
                    const String sub_res = usage._sub_resource == kTotalSubRes ? String("all") :
                                           std::format("sub {}", usage._sub_resource);
                    items.emplace_back(std::format("{} [{}] {}", resource_name, sub_res,
                                                   state_name(usage._required_state)));
                }
                std::sort(items.begin(), items.end());
                return join_strings(items, "\n");
            };
            const auto pass_node_id = [](u32 index)
            {
                return std::format("pass_{}", index);
            };
            const auto version_node_id = [](u32 res_id, u32 version)
            {
                return std::format("res_{}_v{}", res_id, version);
            };
            const auto physical_node_id = [](u32 res_id)
            {
                return std::format("phys_{}", res_id);
            };

            HashMap<const RenderPass *, u32> pass_indices;
            for (u32 i = 0; i < _sorted_passes.size(); ++i)
                pass_indices[_sorted_passes[i]] = i;

            struct TimelineCell
            {
                bool _read = false;
                bool _write = false;
            };
            HashMap<u32, Vector<TimelineCell>> timelines;
            const auto ensure_timeline = [&](u32 res_id) -> Vector<TimelineCell> &
            {
                auto &timeline = timelines[res_id];
                if (timeline.empty())
                    timeline.resize(_sorted_passes.size());
                return timeline;
            };
            for (u32 pass_index = 0; pass_index < _sorted_passes.size(); ++pass_index)
            {
                const auto *pass = _sorted_passes[pass_index];
                for (const auto &record: pass->_input_access_records)
                {
                    auto &timeline = ensure_timeline(record._handle._id);
                    timeline[pass_index]._read = timeline[pass_index]._read || record._access.isRead() || !record._access.isWrite();
                }
                for (const auto &record: pass->_output_access_records)
                {
                    auto &timeline = ensure_timeline(record._handle._id);
                    timeline[pass_index]._write = timeline[pass_index]._write || record._access.isWrite() || !record._access.isRead();
                }
            }

            Vector<std::pair<u32, const ResourceNode *>> resources;
            resources.reserve(_transient_resources.size() + _external_resources.size());
            for (const auto &[id, node]: _transient_resources)
                resources.emplace_back(id, &node);
            for (const auto &[id, node]: _external_resources)
                resources.emplace_back(id, &node);
            std::sort(resources.begin(), resources.end(), [](const auto &lhs, const auto &rhs)
            {
                if (lhs.second->_name == rhs.second->_name)
                    return lhs.first < rhs.first;
                return lhs.second->_name < rhs.second->_name;
            });

            buffer.append("digraph RenderGraph {\n");
            buffer.append("    rankdir=LR;\n");
            buffer.append("    graph [fontname=\"Consolas\", nodesep=0.35, ranksep=0.45, pad=0.2, splines=ortho];\n");
            buffer.append("    node [fontname=\"Consolas\", shape=plain];\n");
            buffer.append("    edge [fontname=\"Consolas\", color=\"#7A7A7A\", arrowsize=0.7];\n");

            buffer.append("    legend [label=<\n");
            buffer.append("    <TABLE BORDER=\"1\" CELLBORDER=\"1\" CELLSPACING=\"0\">\n");
            buffer.append("        <TR><TD BGCOLOR=\"#2D2D2D\"><FONT COLOR=\"white\"><B>Legend</B></FONT></TD><TD BGCOLOR=\"#D8E9FF\">Read</TD><TD BGCOLOR=\"#D8F5D0\">Write</TD><TD BGCOLOR=\"#B8E6C1\">Read/Write</TD><TD BGCOLOR=\"#EFEFEF\">Unused</TD></TR>\n");
            buffer.append("    </TABLE>>];\n");

            buffer.append("    subgraph cluster_pass_overview {\n");
            buffer.append("        label=\"Pass Overview\";\n");
            buffer.append("        color=\"#8FAADC\";\n");
            buffer.append("        style=rounded;\n");
            for (u32 i = 0; i < _sorted_passes.size(); ++i)
            {
                const auto *pass = _sorted_passes[i];
                const String pass_id = pass_node_id(i);
                const String reads = build_pass_resource_list(pass, true);
                const String writes = build_pass_resource_list(pass, false);
                const String usages = i < _compiled_passes.size() ? build_usage_list(_compiled_passes[i]) : String("none");
                buffer.append(std::format(
                    "        {} [label=<"
                    "<TABLE BORDER=\"1\" CELLBORDER=\"0\" CELLSPACING=\"0\">"
                    "<TR><TD BGCOLOR=\"{}\"><B>#{} {}</B></TD></TR>"
                    "<TR><TD ALIGN=\"LEFT\">Type: {} | in {} | out {}</TD></TR>"
                    "<TR><TD ALIGN=\"LEFT\">Reads:<BR ALIGN=\"LEFT\"/>{}</TD></TR>"
                    "<TR><TD ALIGN=\"LEFT\">Writes:<BR ALIGN=\"LEFT\"/>{}</TD></TR>"
                    "<TR><TD ALIGN=\"LEFT\">Usages:<BR ALIGN=\"LEFT\"/>{}</TD></TR>"
                    "</TABLE>>];\n",
                    pass_id,
                    pass_type_color(pass->_type),
                    i,
                    escape_html(pass->_name),
                    pass_type_name(pass->_type),
                    pass->_input_access_records.size(),
                    pass->_output_access_records.size(),
                    escape_html(reads),
                    escape_html(writes),
                    escape_html(usages)));
                if (i + 1u < _sorted_passes.size())
                    buffer.append(std::format("        {} -> {} [style=dashed, color=\"#B0B0B0\", arrowhead=normal, label=\"order\"];\n", pass_id, pass_node_id(i + 1u)));
            }
            buffer.append("    }\n");

            buffer.append("    subgraph cluster_logical_versions {\n");
            buffer.append("        label=\"Logical Resource Versions\";\n");
            buffer.append("        color=\"#9BC995\";\n");
            buffer.append("        style=rounded;\n");
            for (const auto &[res_id, node]: resources)
            {
                if (node->_versions.empty())
                    continue;

                const auto timeline_it = timelines.find(res_id);
                const bool has_timeline = timeline_it != timelines.end();
                bool used = false;
                if (has_timeline)
                {
                    for (const auto &cell: timeline_it->second)
                    {
                        if (cell._read || cell._write)
                        {
                            used = true;
                            break;
                        }
                    }
                }
                if (!used)
                    continue;

                for (const auto &version: node->_versions)
                {
                    const bool has_edges = version._producer != nullptr || !version._consumers.empty();
                    if (!has_edges)
                        continue;

                    Vector<String> consumer_names;
                    for (const auto *consumer: version._consumers)
                    {
                        if (auto it = pass_indices.find(consumer); it != pass_indices.end())
                            consumer_names.emplace_back(std::format("#{} {}", it->second, consumer->_name));
                    }
                    std::sort(consumer_names.begin(), consumer_names.end());

                    String producer = "Imported / Initial";
                    if (version._producer != nullptr)
                    {
                        if (auto it = pass_indices.find(version._producer); it != pass_indices.end())
                            producer = std::format("#{} {}", it->second, version._producer->_name);
                        else
                            producer = version._producer->_name;
                    }

                    i32 first_use = version._first_use;
                    i32 last_use = version._last_use;
                    if (version._producer != nullptr)
                    {
                        if (auto it = pass_indices.find(version._producer); it != pass_indices.end())
                            first_use = first_use < 0 ? static_cast<i32>(it->second) : std::min(first_use, static_cast<i32>(it->second));
                    }
                    for (const auto *consumer: version._consumers)
                    {
                        if (auto it = pass_indices.find(consumer); it != pass_indices.end())
                            last_use = std::max(last_use, static_cast<i32>(it->second));
                    }

                    buffer.append(std::format(
                        "        {} [label=<"
                        "<TABLE BORDER=\"1\" CELLBORDER=\"0\" CELLSPACING=\"0\">"
                        "<TR><TD BGCOLOR=\"#E8F5E3\"><B>{} v{}</B></TD></TR>"
                        "<TR><TD ALIGN=\"LEFT\">{}</TD></TR>"
                        "<TR><TD ALIGN=\"LEFT\">Producer: {}</TD></TR>"
                        "<TR><TD ALIGN=\"LEFT\">Consumers:<BR ALIGN=\"LEFT\"/>{}</TD></TR>"
                        "<TR><TD ALIGN=\"LEFT\">Version span: {} -&gt; {}</TD></TR>"
                        "</TABLE>>];\n",
                        version_node_id(res_id, version._handle._version),
                        escape_html(node->_name),
                        version._handle._version,
                        escape_html(build_resource_desc(*node)),
                        escape_html(producer),
                        escape_html(join_strings(consumer_names, "\n")),
                        first_use >= 0 ? std::format("#{}", first_use) : String("n/a"),
                        last_use >= 0 ? std::format("#{}", last_use) : String("n/a")));
                    buffer.append(std::format(
                        "        {} -> {} [style=dashed, color=\"#8C8C8C\", arrowhead=none];\n",
                        physical_node_id(res_id),
                        version_node_id(res_id, version._handle._version)));
                }
            }
            buffer.append("    }\n");

            buffer.append("    subgraph cluster_physical_lifetime {\n");
            buffer.append("        label=\"Physical Resource Lifetime\";\n");
            buffer.append("        color=\"#D6A77A\";\n");
            buffer.append("        style=rounded;\n");
            for (const auto &[res_id, node]: resources)
            {
                const auto timeline_it = timelines.find(res_id);
                if (timeline_it == timelines.end())
                    continue;

                const auto &timeline = timeline_it->second;
                i32 first_active = -1;
                i32 last_active = -1;
                String header_cells;
                String use_cells;
                for (u32 pass_index = 0; pass_index < timeline.size(); ++pass_index)
                {
                    header_cells += std::format("<TD BGCOLOR=\"#F3F3F3\"><B>{}</B></TD>", pass_index);
                    const auto &cell = timeline[pass_index];
                    String bg = "#EFEFEF";
                    String marker = "-";
                    if (cell._read && cell._write)
                    {
                        bg = "#B8E6C1";
                        marker = "RW";
                    }
                    else if (cell._write)
                    {
                        bg = "#D8F5D0";
                        marker = "W";
                    }
                    else if (cell._read)
                    {
                        bg = "#D8E9FF";
                        marker = "R";
                    }
                    if (cell._read || cell._write)
                    {
                        first_active = first_active < 0 ? static_cast<i32>(pass_index) : std::min(first_active, static_cast<i32>(pass_index));
                        last_active = std::max(last_active, static_cast<i32>(pass_index));
                    }
                    use_cells += std::format("<TD BGCOLOR=\"{}\">{}</TD>", bg, marker);
                }
                if (first_active < 0)
                    continue;

                Vector<String> version_names;
                for (const auto &version: node->_versions)
                    version_names.emplace_back(std::format("v{}", version._handle._version));

                buffer.append(std::format(
                    "        {} [label=<"
                    "<TABLE BORDER=\"1\" CELLBORDER=\"1\" CELLSPACING=\"0\">"
                    "<TR><TD BGCOLOR=\"#FFE9D6\" COLSPAN=\"{}\"><B>{}</B><BR ALIGN=\"LEFT\"/>{}</TD></TR>"
                    "<TR><TD BGCOLOR=\"#F3F3F3\"><B>Pass</B></TD>{}</TR>"
                    "<TR><TD BGCOLOR=\"#F3F3F3\"><B>Use</B></TD>{}</TR>"
                    "<TR><TD BGCOLOR=\"#F3F3F3\"><B>Cover</B></TD><TD COLSPAN=\"{}\" ALIGN=\"LEFT\">#{} -&gt; #{} | versions: {}</TD></TR>"
                    "</TABLE>>];\n",
                    physical_node_id(res_id),
                    _sorted_passes.size() + 1u,
                    escape_html(node->_name),
                    escape_html(build_resource_desc(*node)),
                    header_cells,
                    use_cells,
                    _sorted_passes.size(),
                    first_active,
                    last_active,
                    escape_html(join_strings(version_names, ", "))));
            }
            buffer.append("    }\n");

            for (u32 pass_index = 0; pass_index < _sorted_passes.size(); ++pass_index)
            {
                const auto *pass = _sorted_passes[pass_index];
                for (const auto &record: pass->_input_access_records)
                {
                    if (const auto *node = GetResourceNode(record._handle); node != nullptr)
                    {
                        buffer.append(std::format(
                            "    {} -> {} [color=\"#4F81BD\", label=\"{}\"];\n",
                            version_node_id(record._handle._id, record._handle._version),
                            pass_node_id(pass_index),
                            escape_dot(build_access_label(record._access, false))));
                    }
                }
                for (const auto &record: pass->_output_access_records)
                {
                    if (GetResourceNode(record._handle) != nullptr)
                    {
                        buffer.append(std::format(
                            "    {} -> {} [color=\"#4CAF50\", label=\"{}\"];\n",
                            pass_node_id(pass_index),
                            version_node_id(record._handle._id, record._handle._version),
                            escape_dot(build_access_label(record._access, true))));
                    }
                }
            }

            buffer.append("}\n");

            FileManager::WriteFile(filename, false, buffer);
            LOG_INFO(L"CRenderGraph::ExportToFile: Output to {},go https://dreampuf.github.io/GraphvizOnline/ to have a view", filename);
        }

        void RenderGraph::ExportTimelineToFile(const WString &filename)
        {
            std::string buffer;

            const auto escape_html = [](StringView text)
            {
                String escaped;
                escaped.reserve(text.size() + 16u);
                for (char c: text)
                {
                    switch (c)
                    {
                    case '&': escaped += "&amp;"; break;
                    case '<': escaped += "&lt;"; break;
                    case '>': escaped += "&gt;"; break;
                    case '"': escaped += "&quot;"; break;
                    case '\n': escaped += "<BR ALIGN=\"LEFT\"/>"; break;
                    case '\r': break;
                    default: escaped.push_back(c); break;
                    }
                }
                return escaped;
            };
            const auto pass_type_color = [](EPassType type)
            {
                switch (type)
                {
                case EPassType::kGraphics: return String("#D8F5D0");
                case EPassType::kCompute: return String("#D8E9FF");
                case EPassType::kAsyncCompute: return String("#FFE4BF");
                case EPassType::kCopy: return String("#FFF3A6");
                default: return String("#E5E5E5");
                }
            };
            const auto short_pass_name = [](const String &name)
            {
                constexpr size_t kMaxLen = 12u;
                if (name.size() <= kMaxLen)
                    return name;
                return name.substr(0u, kMaxLen - 3u) + "...";
            };
            const auto resource_kind = [](const ResourceNode &node)
            {
                return std::format("{} {}",
                    node._is_external ? "Ext" : "Tmp",
                    node._is_tex ? "Tex" : "Buf");
            };

            struct TimelineCell
            {
                bool _read = false;
                bool _write = false;
            };
            struct TimelineRow
            {
                const ResourceNode *_node = nullptr;
                u32 _resource_id = 0u;
                i32 _first_active = -1;
                i32 _last_active = -1;
                Vector<TimelineCell> _cells;
            };

            HashMap<u32, Vector<TimelineCell>> timelines;
            const auto ensure_timeline = [&](u32 res_id) -> Vector<TimelineCell> &
            {
                auto &timeline = timelines[res_id];
                if (timeline.empty())
                    timeline.resize(_sorted_passes.size());
                return timeline;
            };

            for (u32 pass_index = 0; pass_index < _sorted_passes.size(); ++pass_index)
            {
                const auto *pass = _sorted_passes[pass_index];
                for (const auto &record: pass->_input_access_records)
                {
                    auto &cell = ensure_timeline(record._handle._id)[pass_index];
                    cell._read = cell._read || record._access.isRead() || !record._access.isWrite();
                }
                for (const auto &record: pass->_output_access_records)
                {
                    auto &cell = ensure_timeline(record._handle._id)[pass_index];
                    cell._write = cell._write || record._access.isWrite() || !record._access.isRead();
                }
            }

            Vector<TimelineRow> rows;
            rows.reserve(_transient_resources.size() + _external_resources.size());
            const auto collect_rows = [&](const auto &resources)
            {
                for (const auto &[res_id, node]: resources)
                {
                    auto it = timelines.find(res_id);
                    if (it == timelines.end())
                        continue;

                    TimelineRow row;
                    row._node = &node;
                    row._resource_id = res_id;
                    row._cells = it->second;
                    for (u32 pass_index = 0; pass_index < row._cells.size(); ++pass_index)
                    {
                        const auto &cell = row._cells[pass_index];
                        if (!cell._read && !cell._write)
                            continue;
                        row._first_active = row._first_active < 0 ? static_cast<i32>(pass_index) : std::min(row._first_active, static_cast<i32>(pass_index));
                        row._last_active = std::max(row._last_active, static_cast<i32>(pass_index));
                    }
                    if (row._first_active >= 0)
                        rows.emplace_back(std::move(row));
                }
            };
            collect_rows(_transient_resources);
            collect_rows(_external_resources);

            std::sort(rows.begin(), rows.end(), [](const TimelineRow &lhs, const TimelineRow &rhs)
            {
                if (lhs._first_active != rhs._first_active)
                    return lhs._first_active < rhs._first_active;
                if (lhs._last_active != rhs._last_active)
                    return lhs._last_active < rhs._last_active;
                if (lhs._node->_name != rhs._node->_name)
                    return lhs._node->_name < rhs._node->_name;
                return lhs._resource_id < rhs._resource_id;
            });

            buffer.append("digraph RenderGraphTimeline {\n");
            buffer.append("    rankdir=TB;\n");
            buffer.append("    graph [fontname=\"Consolas\", pad=0.15];\n");
            buffer.append("    node [fontname=\"Consolas\", shape=plain];\n");

            buffer.append("    timeline [label=<\n");
            buffer.append("    <TABLE BORDER=\"1\" CELLBORDER=\"1\" CELLSPACING=\"0\" CELLPADDING=\"4\">\n");
            buffer.append(std::format("        <TR><TD BGCOLOR=\"#2D2D2D\" COLSPAN=\"{}\"><FONT COLOR=\"white\"><B>RenderGraph Timeline</B></FONT></TD></TR>\n", _sorted_passes.size() + 3u));
            buffer.append(std::format("        <TR><TD ALIGN=\"LEFT\" COLSPAN=\"{}\">R = read, W = write, RW = read/write, span = first..last active pass</TD></TR>\n", _sorted_passes.size() + 3u));
            buffer.append("        <TR><TD BGCOLOR=\"#F3F3F3\"><B>Resource</B></TD><TD BGCOLOR=\"#F3F3F3\"><B>Kind</B></TD><TD BGCOLOR=\"#F3F3F3\"><B>Span</B></TD>");
            for (u32 pass_index = 0; pass_index < _sorted_passes.size(); ++pass_index)
            {
                buffer.append(std::format("<TD BGCOLOR=\"{}\"><B>#{}<BR/>{}</B></TD>",
                    pass_type_color(_sorted_passes[pass_index]->_type),
                    pass_index,
                    escape_html(short_pass_name(_sorted_passes[pass_index]->_name))));
            }
            buffer.append("</TR>\n");

            for (const auto &row: rows)
            {
                const auto &node = *row._node;
                buffer.append(std::format(
                    "        <TR><TD ALIGN=\"LEFT\">{}<BR ALIGN=\"LEFT\"/><FONT POINT-SIZE=\"10\">v:{} | id:{}</FONT></TD><TD>{}</TD><TD>#{}..#{} </TD>",
                    escape_html(node._name),
                    node._versions.size() > 0u ? node._versions.size() - 1u : 0u,
                    row._resource_id,
                    escape_html(resource_kind(node)),
                    row._first_active,
                    row._last_active));

                for (const auto &cell: row._cells)
                {
                    String bg = "#EFEFEF";
                    String marker = "-";
                    if (cell._read && cell._write)
                    {
                        bg = "#B8E6C1";
                        marker = "RW";
                    }
                    else if (cell._write)
                    {
                        bg = "#D8F5D0";
                        marker = "W";
                    }
                    else if (cell._read)
                    {
                        bg = "#D8E9FF";
                        marker = "R";
                    }
                    buffer.append(std::format("<TD BGCOLOR=\"{}\">{}</TD>", bg, marker));
                }
                buffer.append("</TR>\n");
            }

            buffer.append("    </TABLE>>];\n");
            buffer.append("}\n");

            FileManager::WriteFile(filename, false, buffer);
            LOG_INFO(L"RenderGraph::ExportTimelineToFile: Output to {},go https://dreampuf.github.io/GraphvizOnline/ to have a view", filename);
        }

    }// namespace ::Render::RDG
}
