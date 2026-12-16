#include "Framework/Common/Log.h"
#include "Render/GpuResourceRegistry.h"
#include "pch.h"
#include "Render/Buffer.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/LegacyFormat.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Renderer.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/UploadBuffer.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/Assert.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include <algorithm>
#include <thread>

namespace Ailu::Render
{
    Ref<GpuResource> BufferDataVersion::PinUploadOwner() const
    {
        return _persistent_upload && _upload._owner != nullptr
            ? std::dynamic_pointer_cast<GpuResource>(_upload._owner->SharedFromThis()) : Ref<GpuResource>{};
    }

    FrameUploadAllocation AllocPersistentUpload(u32 size, u32 alignment, Ref<GpuResource> &owner, const String &name)
    {
        if (size == 0u || alignment == 0u || (alignment & (alignment - 1u)) != 0u)
            throw std::invalid_argument("Persistent upload requires nonzero size and power-of-two alignment");
        auto upload_owner = PublishGpuResource(AdoptGpuResource(new RHI::DX12::UploadBuffer(
            name, Math::AlignTo(static_cast<u64>(size), u64{256}))));
        const auto allocation = upload_owner->Allocate(size, alignment);
        FrameUploadAllocation upload;
        upload._owner = upload_owner.get();
        upload._cpu_ptr = allocation.CPU;
        upload._gpu_handle = allocation.GPU;
        upload._native_page = {RendererAPI::ERenderAPI::kDirectX12, allocation._page_res};
        upload._offset = allocation._offset;
        upload._size = size;
        upload._frame_slot = ~u32(0);
        owner = std::move(upload_owner);
        return upload;
    }
    namespace
    {
        template<typename snapshot_t>
        bool IsGeometryBackingWritable(Ref<const snapshot_t> &snapshot, const Ref<const GeometryNativeBindings> &native_bindings)
        {
            // Drop only an authoring-only cache. A recorded packet keeps its snapshot and backing alive independently.
            if (snapshot && snapshot.use_count() == 1)
                snapshot.reset();
            return !native_bindings || native_bindings.use_count() == 1;
        }

        BufferDesc NormalizeBufferAuthoringDesc(BufferDesc desc)
        {
            constexpr u32 kKnownTargets = 0x7ffu;
            if ((static_cast<u32>(desc._target) & ~kKnownTargets) != 0u || (desc._flags & ~0xfu) != 0u)
                throw std::invalid_argument("Unknown legacy buffer target/flags");

            const u64 element_bytes = static_cast<u64>(desc._element_size) * desc._element_num;
            if (desc._size == 0u)
            {
                if (element_bytes > UINT32_MAX) throw std::invalid_argument("Legacy buffer byte count exceeds u32; use RHI::BufferDesc");
                desc._size = static_cast<u32>(element_bytes);
            }
            if (desc._size == 0u) throw std::invalid_argument("Buffer size must be nonzero");
            if (desc._target & EGPUBufferTarget::kRaytraceAS)
            {
                if (desc._target != EGPUBufferTarget::kRaytraceAS || desc._is_create_uav)
                    throw std::invalid_argument("Acceleration structures require a dedicated target and no ordinary UAV view");
                desc._is_random_write = false;
            }
            if (desc._target & EGPUBufferTarget::kConstant)
            {
                if (desc._target != EGPUBufferTarget::kConstant) throw std::invalid_argument("Legacy constant buffer target cannot be combined");
                desc._flags = 0u;
                desc._format = EALGFormat::kALGFormatUNKOWN;
            }
            else
            {
                if ((desc._target & EGPUBufferTarget::kRaw) && (desc._target & EGPUBufferTarget::kStructured))
                    throw std::invalid_argument("Raw and structured are incompatible default view interpretations");
                if (desc._target & (EGPUBufferTarget::kAppend | EGPUBufferTarget::kIndirectArguments)) desc._target |= EGPUBufferTarget::kCounter;
                if (desc._target & EGPUBufferTarget::kCounter)
                {
                    if (desc._target & EGPUBufferTarget::kRaw) throw std::invalid_argument("Raw buffers cannot have a structured UAV counter");
                    desc._is_random_write = true;
                    desc._is_create_uav = true;
                }
                const bool structured = (desc._target & (EGPUBufferTarget::kStructured | EGPUBufferTarget::kCounter)) != 0;
                if (structured && (desc._element_size == 0u || desc._element_size > 2048u || desc._element_size % 4u != 0u ||
                                   desc._element_num == 0u || element_bytes > desc._size))
                    throw std::invalid_argument("Invalid structured buffer stride/count/range");
                if ((desc._target & EGPUBufferTarget::kRaw) && desc._size % 4u != 0u)
                    throw std::invalid_argument("Raw buffer size requires four-byte alignment");
                if (!desc._is_random_write) desc._is_create_uav = false;
                if (!structured && !(desc._target & (EGPUBufferTarget::kRaw | EGPUBufferTarget::kRaytraceAS)) &&
                    (desc._is_create_srv || desc._is_create_uav))
                {
                    RHI::EPixelFormat format;
                    if (RHI::ToPixelFormat(desc._format, format) != RHI::EFormatStatus::kSuccess)
                        throw std::invalid_argument("Typed buffer views require a supported typed format");
                    const auto &info = RHI::GetFormatInfo(format);
                    if (info._is_compressed || RHI::HasAnyFlags(info._aspects, RHI::EFormatAspect::kDepth | RHI::EFormatAspect::kStencil) ||
                        info._is_srgb || desc._element_num == 0u ||
                        static_cast<u64>(desc._element_num) * info._bytes_per_block > desc._size)
                        throw std::invalid_argument("Invalid typed buffer view format/count/range");
                }
            }
            return desc;
        }

        RHI::BufferDesc MakePhysicalBufferDesc(const BufferDesc &desc)
        {
            RHI::BufferDesc physical;
            physical._size = desc._size;
            if (desc._target == EGPUBufferTarget::kRaytraceAS)
            {
                physical._usage = RHI::EBufferUsage::kAccelerationStructure;
                return physical;
            }
            physical._usage = RHI::EBufferUsage::kCopySource;
            if (desc._target == EGPUBufferTarget::kConstant)
            {
                physical._memory = RHI::EMemoryUsage::kCpuUpload;
                physical._usage |= RHI::EBufferUsage::kUniform;
            }
            else
            {
                physical._usage |= RHI::EBufferUsage::kCopyDestination;
                if (desc._target & EGPUBufferTarget::kVertex) physical._usage |= RHI::EBufferUsage::kVertex;
                if (desc._target & EGPUBufferTarget::kIndex) physical._usage |= RHI::EBufferUsage::kIndex;
                if (desc._target & EGPUBufferTarget::kIndirectArguments) physical._usage |= RHI::EBufferUsage::kIndirect;
                if (!(desc._target & EGPUBufferTarget::kRaytraceAS) && desc._is_create_srv)
                    physical._usage |= RHI::EBufferUsage::kShaderResource;
                if (desc._is_random_write) physical._usage |= RHI::EBufferUsage::kStorage;
            }
            if (const auto *error = RHI::ValidateBufferDesc(physical)) throw std::invalid_argument(error);
            return physical;
        }

        DefaultBufferViews MakeDefaultBufferViews(const BufferDesc &desc, const RHI::BufferDesc &resource)
        {
            DefaultBufferViews result;
            result._create_counter = (desc._target & EGPUBufferTarget::kCounter) != 0;
            const bool structured = (desc._target & (EGPUBufferTarget::kStructured | EGPUBufferTarget::kCounter)) != 0;
            const bool acceleration_structure = (desc._target & EGPUBufferTarget::kRaytraceAS) != 0;
            const bool raw = (desc._target & EGPUBufferTarget::kRaw) != 0;
            const auto make_view = [&](RHI::EBufferViewType type)
            {
                auto view = RHI::DefaultBufferViewDesc(resource, type);
                if (acceleration_structure)
                    view._mode = RHI::EBufferViewMode::kAccelerationStructure;
                else if (structured)
                {
                    view._mode = RHI::EBufferViewMode::kStructured;
                    view._stride = desc._element_size;
                    view._size = static_cast<u64>(desc._element_num) * desc._element_size;
                }
                else if (!raw)
                {
                    view._mode = RHI::EBufferViewMode::kTyped;
                    if (RHI::ToPixelFormat(desc._format, view._format) != RHI::EFormatStatus::kSuccess)
                        throw std::invalid_argument("Legacy buffer view has no typed format mapping");
                    view._size = static_cast<u64>(desc._element_num) * RHI::GetFormatInfo(view._format)._bytes_per_block;
                }
                return view;
            };
            if (desc._is_create_srv) result._srv = make_view(RHI::EBufferViewType::kShaderResource);
            if (desc._is_create_uav) result._uav = make_view(RHI::EBufferViewType::kStorage);
            return result;
        }
    }// namespace

    BufferCreateDesc MakeBufferCreateDesc(const BufferDesc &input)
    {
        const auto desc = NormalizeBufferAuthoringDesc(input);
        BufferCreateDesc result;
        result._resource = MakePhysicalBufferDesc(desc);
        result._default_views = MakeDefaultBufferViews(desc, result._resource);
        result._upload_stride = desc._element_size;
        return result;
    }

    const char *ValidateBufferCreateDesc(const BufferCreateDesc &desc) noexcept
    {
        if (const auto *error = RHI::ValidateBufferDesc(desc._resource)) return error;
        if (desc._default_views._create_counter)
        {
            if (!desc._default_views._uav || desc._default_views._uav->_mode != RHI::EBufferViewMode::kStructured ||
                desc._default_views._uav->_type != RHI::EBufferViewType::kStorage ||
                desc._resource._memory != RHI::EMemoryUsage::kGpuOnly ||
                !RHI::HasAnyFlags(desc._resource._usage, RHI::EBufferUsage::kStorage))
                return "Counter creation requires a structured GPU storage view";
        }
        if (desc._default_views._srv && desc._default_views._srv->_type != RHI::EBufferViewType::kShaderResource)
            return "Default SRV policy requires a shader resource view";
        if (desc._default_views._uav && desc._default_views._uav->_type != RHI::EBufferViewType::kStorage)
            return "Default UAV policy requires a storage view";
        for (const auto *view : {desc._default_views._srv ? &*desc._default_views._srv : nullptr,
                                 desc._default_views._uav ? &*desc._default_views._uav : nullptr})
        {
            if (view == nullptr) continue;
            if (view->_counter.IsValid() || view->_counter._resource_generation != 0u || view->_counter._offset != 0u)
                return "Pool buffer creation descriptions cannot embed counter resource identities";
            if (const auto *error = RHI::ValidateBufferViewDesc(*view, desc._resource)) return error;
        }
        return nullptr;
    }

    bool CanonicalBufferCreateDescEqual(const BufferCreateDesc &left, const BufferCreateDesc &right) noexcept
    {
        const auto equal_optional_view = [](const auto &a, const auto &b)
        {
            return a.has_value() == b.has_value() && (!a || RHI::CanonicalBufferViewEqual(*a, *b));
        };
        return RHI::CanonicalBufferEqual(left._resource, right._resource) &&
               equal_optional_view(left._default_views._srv, right._default_views._srv) &&
               equal_optional_view(left._default_views._uav, right._default_views._uav) &&
               left._default_views._create_counter == right._default_views._create_counter && left._upload_stride == right._upload_stride;
    }

    std::size_t CanonicalBufferCreateDescHash(const BufferCreateDesc &desc) noexcept
    {
        u64 hash = RHI::CanonicalBufferHash(desc._resource);
        hash = Math::ALHash::CombineHashes(hash, desc._default_views._srv ? RHI::CanonicalBufferViewHash(*desc._default_views._srv) : 0u);
        hash = Math::ALHash::CombineHashes(hash, desc._default_views._uav ? RHI::CanonicalBufferViewHash(*desc._default_views._uav) : 0u);
        hash = Math::ALHash::CombineHashes(hash, desc._default_views._srv.has_value() ? 1u : 0u);
        hash = Math::ALHash::CombineHashes(hash, desc._default_views._uav.has_value() ? 1u : 0u);
        hash = Math::ALHash::CombineHashes(hash, desc._default_views._create_counter ? 1u : 0u);
        hash = Math::ALHash::CombineHashes(hash, desc._upload_stride);
        return static_cast<std::size_t>(hash);
    }

    GPUBuffer::GPUBuffer(BufferDesc desc) : GPUBuffer(MakeBufferCreateDesc(desc))
    {
    }

    GPUBuffer::GPUBuffer(const BufferCreateDesc &desc) : _resource_desc(desc._resource), _default_views(desc._default_views),
            _upload_stride(desc._upload_stride)
    {
        if (const auto *error = ValidateBufferCreateDesc(desc)) throw std::invalid_argument(error);
        _res_type = EGpuResType::kBuffer;
    }

    GPUBuffer::GPUBuffer(const RHI::BufferDesc &desc) : GPUBuffer(BufferCreateDesc{desc, {}, 0u})
        {
    }

        GPUBuffer::~GPUBuffer()
        {
                if (_initial_data != nullptr)
                        AL_FREE(_initial_data);
        }

        void GPUBuffer::SetData(const u8 *data, u32 size)
        {
                SetDataInternal(data, size, false);
        }

        void GPUBuffer::SetPersistentData(const u8 *data, u32 size)
        {
                SetDataInternal(data, size, true);
        }

        void GPUBuffer::SetDataInternal(const u8 *data, u32 size, bool persistent)
        {
                // Prelude/after-terminal updates belong to a future submission, so the previous slot's fence cannot cover them.
                FrameTicket upload_ticket;
                if (!persistent && FrameResourceManager::IsFrontendUploadPhaseOpen())
                        upload_ticket = FrameResourceManager::Get().GetActiveFrameTicket();
                persistent = persistent || !upload_ticket.IsValid();
                auto metadata_lock = LockMetadata();
                // Before native creation, the initial bytes may outlive the current frame-upload slot.
                persistent = persistent || !IsPhysicalResourceCreated();
                if ((data == nullptr && size != 0u) || size > _resource_desc._size)
                        throw std::invalid_argument(std::format(
                            "Buffer upload exceeds requested bytes or has null source: name='{}' requested_bytes={} source_bytes={} "
                            "source_null={} offset=0 stride={} memory={} usage={} persistent={}",
                            _name, _resource_desc._size, size, data == nullptr, _upload_stride, static_cast<u32>(_resource_desc._memory),
                            static_cast<u32>(_resource_desc._usage), persistent));
                if (_resource_desc._memory == RHI::EMemoryUsage::kCpuReadback ||
                    (_resource_desc._memory == RHI::EMemoryUsage::kGpuOnly && !RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kCopyDestination)))
                        throw std::invalid_argument("Buffer memory/usage does not permit data uploads");
                _counter = _upload_stride == 0u ? 0u : size / _upload_stride;

                if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload)
                {
                        if (_resource_desc._size > UINT32_MAX) throw std::invalid_argument("CPU upload snapshots exceed the frontend SetData byte range");
                        const auto requested = static_cast<u32>(_resource_desc._size);
                        if (_initial_data == nullptr)
                        {
                                _initial_data = reinterpret_cast<u8 *>(AL_ALLOC(u8, requested));
                                memset(_initial_data, 0, requested);
                                _initial_data_size = requested;
                        }
                        if (size != 0u) memcpy(_initial_data, data, size);
                        // Preserve unchanged requested bytes when a smaller prefix is updated; each recorded version remains immutable.
                        data = _initial_data;
                        size = requested;
                }

                FrameUploadAllocation upload;
                Ref<GpuResource> upload_owner;
                if (persistent && size != 0u)
                {
                        upload = AllocPersistentUpload(size, 16u, upload_owner, std::format("{}_persistent_upload", _name));
                }
                else
                {
                        if (size != 0u)
                                upload = FrameResourceManager::Get().AllocFrameUpload(upload_ticket, size, 16u);
                }
                if (size != 0u)
                        memcpy(upload._cpu_ptr, data, size);
                BufferDataVersion version;
                version._upload = upload;
                version._persistent_upload = persistent && size != 0u;
                version._generation = ++_data_generation;
                version._size = size;
                // Upload() takes the same metadata lock. Publish a fully populated immutable source and its strong owner together.
                _persistent_upload = std::move(upload_owner);
                _current_data_version = version;
        }

        #pragma region GPUBuffer
	Ref<GPUBuffer> GPUBuffer::Create(BufferDesc desc, const String &name)
	{
		return Create(MakeBufferCreateDesc(desc), name);
	}
	Ref<GPUBuffer> GPUBuffer::Create(const BufferCreateDesc &desc, const String &name)
	{
		if (const auto *error = ValidateBufferCreateDesc(desc)) throw std::invalid_argument(error);
		switch (Renderer::GetAPI())
		{
			case RendererAPI::ERenderAPI::kNone:
				AL_ASSERT_MSG(false, "None render api used!");
				return nullptr;
			case RendererAPI::ERenderAPI::kDirectX12:
			{
				auto buf = AdoptGpuResource(new RHI::DX12::D3DGPUBuffer(desc));
				buf->Name(name);
				GraphicsContext::Get().CreateResource(buf.get());
				return buf;
			}
		}
		AL_ASSERT_MSG(false, "Unsupported render api!");
		return nullptr;
	}
	Ref<GPUBuffer> GPUBuffer::CreateSync(BufferDesc desc, const String &name)
	{
		return CreateSync(MakeBufferCreateDesc(desc), name);
	}
	Ref<GPUBuffer> GPUBuffer::CreateSync(const BufferCreateDesc &desc, const String &name)
	{
		if (const auto *error = ValidateBufferCreateDesc(desc)) throw std::invalid_argument(error);
		switch (Renderer::GetAPI())
		{
			case RendererAPI::ERenderAPI::kNone:
				AL_ASSERT_MSG(false, "None render api used!");
				return nullptr;
			case RendererAPI::ERenderAPI::kDirectX12:
			{
                                auto buf = AdoptGpuResource(new RHI::DX12::D3DGPUBuffer(desc));
				buf->Name(name);
                GraphicsContext::Get().CreateResourceSync(buf.get());
                // A new allocation has no initial data. Only configured legacy counters record a GPU initialization copy;
                // ordinary storage is usable as soon as its CPU allocation/views exist. SetData versions copy during command recording.
                if (!buf->HasCounter())
                    buf->SetCreatedFence(0u);
                return buf;
			}
		}
		AL_ASSERT_MSG(false, "Unsupported render api!");
		return nullptr;
	}

	Ref<GPUBuffer> GPUBuffer::Create(EGPUBufferTarget target, u32 element_size, u32 element_num, const String &name)
	{
		BufferDesc desc;
		desc._element_num = element_num;
		desc._element_size = element_size;
                const u64 byte_size = static_cast<u64>(element_num) * element_size;
                if (byte_size > UINT32_MAX) throw std::invalid_argument("Legacy buffer size overflow; use RHI::BufferDesc");
		desc._size = static_cast<u32>(byte_size);
		desc._target = target;
		return Create(desc,name);
	}

        Ref<GPUBuffer> GPUBuffer::Create(const RHI::BufferDesc &desc, const String &name)
        {
                return Create(BufferCreateDesc{desc, {}, 0u}, name);
        }

        Ref<GPUBuffer> GPUBuffer::CreateSync(const RHI::BufferDesc &desc, const String &name)
        {
                return CreateSync(BufferCreateDesc{desc, {}, 0u}, name);
        }
	#pragma endregion

	#pragma region VertexBuffer
	Ref<VertexBuffer> VertexBuffer::Create(VertexBufferLayout layout, const String& name)
	{
		switch (Renderer::GetAPI())
		{
		case RendererAPI::ERenderAPI::kNone:
			AL_ASSERT_MSG(false, "None render api used!");
			return nullptr;
		case RendererAPI::ERenderAPI::kDirectX12:
		{
			auto buf = new RHI::DX12::D3DVertexBuffer(layout);
            buf->Name(name);
			return PublishGpuResource(AdoptGpuResource(buf));
		}
		}
		AL_ASSERT_MSG(false, "Unsupported render api!");
		return nullptr;
	}
	VertexBuffer::VertexBuffer(VertexBufferLayout layout)
	{
		_buffer_layout = std::move(layout);
		u16 stream_count = _buffer_layout.GetStreamCount();
		_stream_data.resize(RenderConstants::kMaxVertexAttrNum);
		_owned_stream_data.resize(RenderConstants::kMaxVertexAttrNum);
		_gpu_stream_buffers.resize(RenderConstants::kMaxVertexAttrNum);
		_bindless_srv_indices.resize(RenderConstants::kMaxVertexAttrNum, -1);
		_res_type = EGpuResType::kVertexBuffer;
	}
    void VertexBuffer::InvalidateBindingSnapshotCache()
    {
        if (++_binding_cache_serial == 0u)
            ++_binding_cache_serial;
        _binding_cache_revision.store(_gpu_stream_count == 0u ? _binding_cache_serial : 0u, std::memory_order_release);
    }
	void VertexBuffer::PrepareLegacyMutation()
	{
        bool has_native_state = false;
        {
            auto metadata_lock = LockMetadata();
            has_native_state = _binding_snapshot_serial != 0u || UploadRevision() != 0u;
        }
        if (has_native_state)
        {
            if (!Application::IsMainThread())
                throw std::logic_error("Vertex buffer resource mutation requires the main thread");
            GraphicsContext::Get().FlushPendingCommands();
        }
	}
	void VertexBuffer::SetData(const u8 *data, u32 size, u8 stream_index, u32 offset)
	{
        {
            auto metadata_lock = LockMetadata();
            if (data == nullptr || stream_index >= _buffer_layout.GetStreamCount() || _buffer_layout.GetStride(stream_index) == 0u
                || size > _stream_data[stream_index]._size || offset > _stream_data[stream_index]._size - size || GetGpuStream(stream_index) != nullptr)
                throw std::invalid_argument("Invalid CPU vertex buffer update");
            auto &stream = _stream_data[stream_index];
            // Bindless aliases are not represented by geometry snapshots, so they retain the legacy mutation boundary.
            if (stream._is_dynamic && _gpu_stream_count == 0u && !_bindless_srv_enabled && _bindless_srv_indices[stream_index] < 0
                && UploadRevision() != 0u
                && stream._data != nullptr && _owned_stream_data[stream_index].size() == stream._size
                && IsGeometryBackingWritable(_binding_snapshot, _native_bindings))
            {
                memcpy(stream._data, data + offset, size);
                memcpy(_owned_stream_data[stream_index].data(), data + offset, size);
                ++_content_revision;
                _vertices_count = size / _buffer_layout.GetStride(stream_index);
                InvalidateBindingSnapshotCache();
                return;
            }
        }
        PrepareLegacyMutation();
        bool recreate = false;
        {
            auto metadata_lock = LockMetadata();
            recreate = UploadRevision() != 0u;
            if (data == nullptr || stream_index >= _buffer_layout.GetStreamCount() || _buffer_layout.GetStride(stream_index) == 0u
                || size > _stream_data[stream_index]._size
                || offset > _stream_data[stream_index]._size - size || GetGpuStream(stream_index) != nullptr)
                throw std::invalid_argument("Invalid CPU vertex buffer update");
            auto &stream = _stream_data[stream_index];
            Vector<u8> replacement(stream._size);
            if (!_owned_stream_data[stream_index].empty())
                memcpy(replacement.data(), _owned_stream_data[stream_index].data(), stream._size);
            memcpy(replacement.data(), data + offset, size);
            _owned_stream_data[stream_index] = std::move(replacement);
            stream._data = _owned_stream_data[stream_index].data();
            ++_content_revision;
            _vertices_count = size / _buffer_layout.GetStride(stream_index);
            _binding_snapshot.reset();
            InvalidateBindingSnapshotCache();
        }
        if (recreate)
            ApplySync();
	}
	void VertexBuffer::SetStream(const u8 *data, u32 size, u8 stream_index, bool is_dynamic)
	{
        PrepareLegacyMutation();
        bool recreate = false;
		{
        auto metadata_lock = LockMetadata();
        recreate = UploadRevision() != 0u;
		if (stream_index >= _buffer_layout.GetStreamCount() || _buffer_layout.GetStride(stream_index) == 0)
		{
			AL_ASSERT_MSG(false, "Try to set a null stream!");
			return;
		}
        if (data == nullptr && size != 0u && !is_dynamic)
            throw std::invalid_argument("Null vertex stream data");
        Vector<u8> replacement(size);
        if (data != nullptr && size != 0u)
            memcpy(replacement.data(), data, size);
        _vertices_count = size / _buffer_layout.GetStride(stream_index);
        _owned_stream_data[stream_index] = std::move(replacement);
		_stream_data[stream_index] = {_owned_stream_data[stream_index].data(), size, is_dynamic};
        if (_gpu_stream_buffers[stream_index])
            --_gpu_stream_count;
        _gpu_stream_buffers[stream_index].reset();
		++_content_revision;
        u64 owned_size = 0u;
        for (u16 stream = 0u; stream < _buffer_layout.GetStreamCount(); ++stream)
        {
            if (!_gpu_stream_buffers[stream])
                owned_size += _stream_data[stream]._size;
        }
        _mem_size = owned_size;
        _binding_snapshot.reset();
        InvalidateBindingSnapshotCache();
		}
        if (recreate)
            ApplySync();
	}
	void VertexBuffer::SetGpuStream(GPUBuffer *buffer, u32 size, u8 stream_index)
	{
        auto metadata_lock = LockMetadata();
		if (buffer == nullptr || stream_index >= _buffer_layout.GetStreamCount() || _buffer_layout.GetStride(stream_index) == 0u)
		{
			AL_ASSERT_MSG(false, "Try to set an invalid GPU vertex stream!");
			return;
		}
		auto owner = std::dynamic_pointer_cast<GPUBuffer>(buffer->SharedFromThis());
        if (!owner)
            throw std::invalid_argument("GPU vertex stream must have shared ownership");
		if (stream_index >= _gpu_stream_buffers.size())
			_gpu_stream_buffers.resize(stream_index + 1u);
		if (_gpu_stream_buffers[stream_index].get() != buffer || _stream_data[stream_index]._size != size)
		{
			++_view_version;
			++_content_revision;
            _binding_snapshot.reset();
            _native_bindings.reset();
		}
        if (!_gpu_stream_buffers[stream_index])
            ++_gpu_stream_count;
        _gpu_stream_buffers[stream_index] = std::move(owner);
		_stream_data[stream_index] = {nullptr, size, false};
		_vertices_count = size / _buffer_layout.GetStride(stream_index);
		InvalidateBindingSnapshotCache();
	}
    void VertexBuffer::SetLayout(VertexBufferLayout layout)
    {
        PrepareLegacyMutation();
        auto metadata_lock = LockMetadata();
        if (_binding_snapshot_serial != 0u)
            throw std::logic_error("Recorded vertex buffer source layout is immutable");
        if (layout.GetStreamCount() != _buffer_layout.GetStreamCount())
            throw std::invalid_argument("Vertex buffer layout cannot change stream count");
        InvalidateBindingSnapshotCache();
        _buffer_layout = std::move(layout);
        _buffer_layout_indexer.clear();
        for (u16 stream = 0u; stream < _buffer_layout.GetStreamCount(); ++stream)
            _buffer_layout_indexer.emplace(_buffer_layout[stream]._semantic, static_cast<u8>(stream));
        for (auto &resolved : _resolved_layouts)
            resolved._state.store(EResolvedVertexLayoutState::kEmpty, std::memory_order_release);
        ++_view_version;
        _binding_snapshot.reset();
    }
    Ref<const VertexBufferBindingSnapshot> VertexBuffer::CaptureBindingSnapshot()
    {
        // First use materializes the native backing on Main; recording workers only consume pinned immutable views.
        if (UploadRevision() == 0u)
        {
            if (!Application::IsMainThread())
                throw std::logic_error("First vertex buffer capture requires the main thread");
            ApplySync();
        }
        auto metadata_lock = LockMetadata();
        const u64 source_revision = GetViewVersion();
        bool unchanged = _binding_snapshot && _binding_snapshot->_source_view_revision == source_revision
            && _binding_snapshot->_vertex_count == _vertices_count;
        for (u16 stream = 0u; unchanged && stream < _buffer_layout.GetStreamCount(); ++stream)
        {
            const auto &captured = _binding_snapshot->_streams[stream];
            const auto &buffer = _gpu_stream_buffers[stream];
            unchanged = captured._gpu_buffer == buffer && captured._size == _stream_data[stream]._size
                && captured._stride == _buffer_layout.GetStride(stream)
                && (!buffer || captured._data_version._generation == buffer->CurrentDataVersion()._generation);
        }
        if (unchanged)
            return _binding_snapshot;
        auto snapshot = MakeRef<VertexBufferBindingSnapshot>();
        snapshot->_native_bindings = _binding_snapshot && _binding_snapshot->_source_view_revision == source_revision
            ? _binding_snapshot->_native_bindings : CaptureNativeBindings();
        snapshot->_source_view_revision = source_revision;
        snapshot->_cache_revision = BindingSnapshotCacheRevision();
        snapshot->_revision = ++_binding_snapshot_serial;
        snapshot->_vertex_count = _vertices_count;
        snapshot->_streams.resize(_buffer_layout.GetStreamCount());
        for (u16 stream = 0u; stream < snapshot->_streams.size(); ++stream)
        {
            auto &captured = snapshot->_streams[stream];
            captured._gpu_buffer = _gpu_stream_buffers[stream];
            captured._size = _stream_data[stream]._size;
            captured._stride = _buffer_layout.GetStride(stream);
            if (captured._gpu_buffer)
            {
                captured._data_version = captured._gpu_buffer->CurrentDataVersion();
                if (auto owner = captured._data_version.PinUploadOwner())
                    snapshot->_upload_owners.emplace_back(std::move(owner));
            }
        }
        _binding_snapshot = snapshot;
        return snapshot;
    }
	const VertexBuffer::ResolvedVertexLayout& VertexBuffer::ResolveLayout(const VertexBufferLayout &layout)
	{
		auto hash = layout.Hash();
		AL_ASSERT(hash < 64);
		auto &resolved = _resolved_layouts[hash];
		if (resolved._state.load(std::memory_order_acquire) == EResolvedVertexLayoutState::kReady)
			return resolved;

		auto expected_state = EResolvedVertexLayoutState::kEmpty;
		if (!resolved._state.compare_exchange_strong(expected_state, EResolvedVertexLayoutState::kBuilding,
		                                            std::memory_order_acq_rel, std::memory_order_acquire))
		{
			while (resolved._state.load(std::memory_order_acquire) != EResolvedVertexLayoutState::kReady)
				std::this_thread::yield();
			return resolved;
		}

		std::array<ResolvedVertexBinding, 30> bindings{};
		u8 binding_count = 0u;

		for (const auto &layout_ele : layout)
		{
			const auto it = _buffer_layout_indexer.find(layout_ele._semantic);
			if (it == _buffer_layout_indexer.end())
			{
				LOG_WARNING("Invalid vertex layout element {}{}", RenderConstants::GetVertexSemanticName(layout_ele._semantic),
							RenderConstants::GetVertexSemanticIndex(layout_ele._semantic));
				continue;
			}
			AL_ASSERT(binding_count < bindings.size());
			auto &binding = bindings[binding_count++];
			binding._slot = layout_ele.Stream;
			binding._stream_index = it->second;
		}

		std::sort(bindings.begin(), bindings.begin() + binding_count,
		          [](const ResolvedVertexBinding &lhs, const ResolvedVertexBinding &rhs) { return lhs._slot < rhs._slot; });
		u8 first_slot = 0u;
		bool is_slot_contiguous = false;
		if (binding_count != 0u)
		{
			first_slot = bindings[0]._slot;
			is_slot_contiguous = true;
			for (u8 i = 1u; i < binding_count; ++i)
			{
				if (bindings[i]._slot != first_slot + i)
				{
					is_slot_contiguous = false;
					break;
				}
			}
		}
		resolved._bindings = bindings;
		resolved._binding_count = binding_count;
		resolved._first_slot = first_slot;
		resolved._is_slot_contiguous = is_slot_contiguous;
		resolved._state.store(EResolvedVertexLayoutState::kReady, std::memory_order_release);
		return resolved;
	}

	#pragma endregion

	#pragma region IndexBuffer
	Ref<IndexBuffer> IndexBuffer::Create(u32* indices, u32 count, const String& name,bool is_dynamic )
	{
		switch (Renderer::GetAPI())
		{
		case RendererAPI::ERenderAPI::kNone:
			AL_ASSERT_MSG(false, "None render api used!");
			return nullptr;
        case RendererAPI::ERenderAPI::kDirectX12:
		{
			auto buf = new RHI::DX12::D3DIndexBuffer(indices, count, is_dynamic);
			buf->Name(name);
			return PublishGpuResource(AdoptGpuResource(buf));
        }
		}
		AL_ASSERT_MSG(false, "Unsupported render api!");
		return nullptr;
	}
	IndexBuffer::IndexBuffer(u32 *indices, u32 count, bool is_dynamic)
	: _data((u8*)indices),_count(count), _capacity(count), _is_dynamic(is_dynamic)
	{
                if (count == 0 || count > UINT32_MAX / sizeof(u32)) throw std::invalid_argument("Invalid index buffer count");
		_mem_size = static_cast<u64>(sizeof(u32)) * count;
		_res_type = EGpuResType::kIndexBuffer;
        _owned_data.resize(static_cast<size_t>(GetSize()));
        if (indices != nullptr)
            memcpy(_owned_data.data(), indices, GetSize());
        _data = _owned_data.data();
	}
    void IndexBuffer::InvalidateBindingSnapshotCache()
    {
        if (++_binding_cache_serial == 0u)
            ++_binding_cache_serial;
        _binding_cache_revision.store(_binding_cache_serial, std::memory_order_release);
    }
	void IndexBuffer::SetData(const u8* data,u32 size)
	{
        {
            auto metadata_lock = LockMetadata();
            if (_data != nullptr && data != nullptr && _is_dynamic && !_bindless_srv_enabled && _bindless_srv_index < 0 && UploadRevision() != 0u
                && static_cast<u64>(size) <= static_cast<u64>(_capacity) * sizeof(u32)
                && _owned_data.size() == static_cast<u64>(_capacity) * sizeof(u32)
                && IsGeometryBackingWritable(_binding_snapshot, _native_bindings))
            {
                memcpy(_data, data, size);
                memcpy(_owned_data.data(), data, size);
                ++_content_revision;
                _count = size / sizeof(u32);
                InvalidateBindingSnapshotCache();
                return;
            }
        }
        if (!Application::IsMainThread())
            throw std::logic_error("Index buffer resource mutation requires the main thread");
        GraphicsContext::Get().FlushPendingCommands();
        bool recreate = false;
        {
        auto metadata_lock = LockMetadata();
        recreate = UploadRevision() != 0u;
		if (_data == nullptr || data == nullptr)
		{
			LOG_WARNING("Try to set a null data to index buffer!");
			return;
		}
		u32 max_size = _capacity * sizeof(u32);
		if (size > max_size)
		{
			size = max_size;
			LOG_WARNING("Try to set a larger data to index buffer! ({} > {})", size, max_size);
		}
        Vector<u8> replacement(static_cast<size_t>(_capacity) * sizeof(u32));
        memcpy(replacement.data(), _owned_data.data(), GetSize());
        memcpy(replacement.data(), data, size);
        _owned_data = std::move(replacement);
        _data = _owned_data.data();
		++_content_revision;
		_count = size / sizeof(u32);
        InvalidateBindingSnapshotCache();
        }
        if (recreate)
            ApplySync();
	}
    Ref<const IndexBufferBindingSnapshot> IndexBuffer::CaptureBindingSnapshot()
    {
        if (UploadRevision() == 0u)
        {
            if (!Application::IsMainThread())
                throw std::logic_error("First index buffer capture requires the main thread");
            ApplySync();
        }
        auto metadata_lock = LockMetadata();
        const u64 view_revision = GetViewVersion();
        if (_binding_snapshot && _binding_snapshot->_view_revision == view_revision && _binding_snapshot->_index_count == _count)
            return _binding_snapshot;
        auto snapshot = MakeRef<IndexBufferBindingSnapshot>();
        snapshot->_native_bindings = CaptureNativeBindings();
        snapshot->_view_revision = view_revision;
        snapshot->_cache_revision = BindingSnapshotCacheRevision();
        snapshot->_index_count = _count;
        _binding_snapshot = snapshot;
        return snapshot;
    }
	#pragma endregion

	#pragma region ConstantBuffer
        Ref<ConstantBuffer> ConstantBuffer::Create(u32 size,const String& name)
        {
                switch (Renderer::GetAPI())
                {
                case RendererAPI::ERenderAPI::kNone:
                        AL_ASSERT_MSG(false, "None render api used!");
                        return nullptr;
                case RendererAPI::ERenderAPI::kDirectX12:
                {
                        auto buffer = AdoptGpuResource(new RHI::DX12::D3DConstantBuffer(size));
                        buffer->Name(name);
                        return PublishGpuResource(buffer);
                }
                }
                AL_ASSERT_MSG(false, "Unsupported render api!");
                return nullptr;
        }
	void ConstantBuffer::Release(ConstantBuffer* ptr)
	{
		if (ptr != nullptr)
			GpuResourceRegistry::Get().Release(ptr->Handle());
	}
	#pragma endregion

	#pragma region ConstBufferPool
	ConstBufferPool *s_ConstBufferPool = nullptr;
	void ConstBufferPool::Init()
	{
		if (!s_ConstBufferPool)
			s_ConstBufferPool = AL_NEW(ConstBufferPool);
	}
	void ConstBufferPool::ShutDown()
	{
        if (s_ConstBufferPool)
        {
            s_ConstBufferPool->_buffer_pool.clear();
            AL_DELETE(s_ConstBufferPool);
		}
	}
    ConstantBuffer *ConstBufferPool::Acquire(u32 size)
    {
        if (size == 0u || size > UINT32_MAX - 255u)
            throw std::invalid_argument("Invalid pooled constant buffer size");
        const u32 allocated_size = static_cast<u32>(AlignTo(size, 256u));
        const u32 frame_slot = FrameResourceManager::Get().GetActiveFrameSlot();
        for (auto it = s_ConstBufferPool->_buffer_pool.lower_bound(allocated_size); it != s_ConstBufferPool->_buffer_pool.end(); ++it)
        {
            auto &node = it->second;
            if (!node._is_available || !node._buffer->IsStorageAvailableForReuse()) continue;
            node._is_available = false;
            node._frame_slot = frame_slot;
            node._buffer->_requested_size = size;
            return node._buffer.get();
        }
        auto buffer = ConstantBuffer::Create(size);
        s_ConstBufferPool->_buffer_pool.emplace(allocated_size, ConstbufferNode{buffer, frame_slot, false});
        return buffer.get();
    }

    void ConstBufferPool::ResetFrameSlot(u32 frame_slot)
    {
        if (!s_ConstBufferPool) return;
        for (auto &[size, node] : s_ConstBufferPool->_buffer_pool)
            if (node._frame_slot == frame_slot) node._is_available = true;
    }

    void ConstBufferPool::CapturePoolStats(MemoryPoolStats &out)
    {
        out = MemoryPoolStats{};
        out._name = "ConstBufferPool";
        out._domain = EMemoryPoolDomain::kGpuConstantPool;
        if (!s_ConstBufferPool)
            return;
        for (const auto &[allocated_size, node] : s_ConstBufferPool->_buffer_pool)
        {
            ++out._total_count;
            const u64 cap = node._buffer ? std::max<u64>(allocated_size, node._buffer->GetSize()) : static_cast<u64>(allocated_size);
            out._capacity_bytes += cap;
            if (!node._is_available)
            {
                ++out._in_use_count;
                out._used_bytes += node._buffer ? node._buffer->GetRequestedSize() : cap;
            }
            else
            {
                ++out._cached_count;
            }
        }
    }
	#pragma endregion
}// namespace Ailu::Render
