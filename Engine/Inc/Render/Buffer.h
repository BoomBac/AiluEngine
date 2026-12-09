#pragma once
#ifndef __BUFFER_H__
#define __BUFFER_H__

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Hash.hpp"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Array.h"
#include "GpuResource.h"
#include "PipelineState.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Math/ALMath.hpp"
#include "RHI/Types/Buffer.h"
#include "RHI/Types/BufferView.h"
#include <atomic>
#include <functional>
#include <optional>
#include <stdexcept>

namespace Ailu
{
    struct MemoryPoolStats;
    namespace Render
    {
        class CommandBuffer;
        namespace
        {
            static u32 s_global_buffer_index = 0u;
        }
        enum EGPUBufferTarget
        {
            kNone = 0,
            kVertex = 1,
            kIndex = 2,
            kCopySource = 4,
            kCopyDestination = 8,
            kStructured = 0x10,
            //
            // Summary:
            //     GraphicsBuffer can be used as a raw byte-address buffer.
            kRaw = 0x20,
            //
            // Summary:
            //     GraphicsBuffer can be used as an append-consume buffer.
            kAppend = 0x40,
            kCounter = 0x80,
            kIndirectArguments = 0x100,
            kConstant = 0x200,
            kRaytraceAS = 0x400
        };
        static EGPUBufferTarget operator|(EGPUBufferTarget a, EGPUBufferTarget b)
        {
            return static_cast<EGPUBufferTarget>(static_cast<u32>(a) | static_cast<u32>(b));
        }
        static EGPUBufferTarget &operator|=(EGPUBufferTarget &a, EGPUBufferTarget b)
        {
            a = a | b;
            return a;
        }

        struct FrameUploadAllocation
        {
            GpuResource *_owner = nullptr;
            void *_cpu_ptr = nullptr;
            u64 _gpu_handle = 0u;
            NativeHandle _native_page{};
            u32 _offset = 0u;
            u32 _size = 0u;
            u32 _frame_slot = 0u;
        };

        // Recording-owned uploads never borrow a frontend frame slot. The caller retains owner through native recording.
        AILU_API FrameUploadAllocation AllocPersistentUpload(u32 size, u32 alignment, Ref<GpuResource> &owner, const String &name);

        struct BufferDataVersion
        {
            FrameUploadAllocation _upload;
            u64 _generation = 0u;
            u32 _size = 0u;
            bool _persistent_upload = false;

            [[nodiscard]] Ref<GpuResource> PinUploadOwner() const
            {
                return _persistent_upload && _upload._owner != nullptr
                    ? std::dynamic_pointer_cast<GpuResource>(_upload._owner->SharedFromThis()) : Ref<GpuResource>{};
            }

            [[nodiscard]] bool IsValid() const
            {
                return _upload._owner != nullptr && _upload._native_page._res != nullptr && _size != 0u;
            }
        };

        struct DispatchArguments
        {
            u32 _thread_group_num_x;
            u32 _thread_group_num_y;
            u32 _thread_group_num_z;
        };

        struct DrawArguments
        {
            u32 _vertex_count_per_instance;
            u32 _instance_count;
            u32 _start_vertex_location;
            u32 _start_instance_location;
        };

        struct DrawIndexedArguments
        {
            u32 _index_count_per_instance;
            u32 _instance_count;
            u32 _start_index_location;
            i32 _base_vertex_location;
            u32 _start_instance_location;
        };

        struct BufferDesc
        {
            u32 _size;
            //for structured buffer
            u32 _element_num;
            u32 _element_size;
            union
            {
                struct
                {
                    u32 _is_readable     : 1;
                    u32 _is_random_write : 1;
                    u32 _is_create_srv   : 1;
                    u32 _is_create_uav   : 1;
                };
                u32 _flags;
            };

            EALGFormat _format;
            EGPUBufferTarget _target;
            BufferDesc() : _size(0), _element_num(1u), _element_size(0u), _flags(0), _format(EALGFormat::kALGFormatUNKOWN),
                           _target(EGPUBufferTarget::kConstant)
            {
                _is_readable = false;
                _is_random_write = true;
                _is_create_srv = true;
                _is_create_uav = true;
            }
        };
        struct DefaultBufferViews
        {
            std::optional<RHI::BufferViewDesc> _srv;
            std::optional<RHI::BufferViewDesc> _uav;
            bool _create_counter = false;
        };
        struct BufferCreateDesc
        {
            RHI::BufferDesc _resource{};
            DefaultBufferViews _default_views{};
            u32 _upload_stride = 0u;
        };

        [[nodiscard]] AILU_API BufferCreateDesc MakeBufferCreateDesc(const BufferDesc &desc);
        [[nodiscard]] AILU_API const char *ValidateBufferCreateDesc(const BufferCreateDesc &desc) noexcept;
        [[nodiscard]] AILU_API bool CanonicalBufferCreateDescEqual(const BufferCreateDesc &left, const BufferCreateDesc &right) noexcept;
        [[nodiscard]] AILU_API std::size_t CanonicalBufferCreateDescHash(const BufferCreateDesc &desc) noexcept;

        struct BufferCreateDescHash
        {
            std::size_t operator()(const BufferCreateDesc &desc) const noexcept { return CanonicalBufferCreateDescHash(desc); }
        };

        struct BufferCreateDescEqual
        {
            bool operator()(const BufferCreateDesc &left, const BufferCreateDesc &right) const noexcept
            {
                return CanonicalBufferCreateDescEqual(left, right);
            }
        };

        inline bool operator==(const BufferDesc &lhs, const BufferDesc &rhs)
        {
            return lhs._size == rhs._size && lhs._element_num == rhs._element_num &&
                   lhs._element_size == rhs._element_size && lhs._flags == rhs._flags &&
                   lhs._format == rhs._format && lhs._target == rhs._target;
        }
        class AILU_API GPUBuffer : public GpuResource
        {
        public:
            static Ref<GPUBuffer> Create(BufferDesc desc, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            static Ref<GPUBuffer> CreateSync(BufferDesc desc, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            static Ref<GPUBuffer> Create(const BufferCreateDesc &desc, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            static Ref<GPUBuffer> CreateSync(const BufferCreateDesc &desc, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            static Ref<GPUBuffer> Create(const RHI::BufferDesc &desc, const String &name);
            static Ref<GPUBuffer> CreateSync(const RHI::BufferDesc &desc, const String &name);
            static Ref<GPUBuffer> Create(EGPUBufferTarget target, u32 element_size, u32 element_num, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            GPUBuffer(BufferDesc desc);
            GPUBuffer(const BufferCreateDesc &desc);
            GPUBuffer(const RHI::BufferDesc &desc);
            virtual ~GPUBuffer();
            virtual void ReadBack(u8 *dst, u32 size) {};
            virtual void ReadBackAsync(u8 *dst, u32 size, std::function<void()> on_complete) {};
            [[nodiscard]] bool IsRandomAccess() const { return RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kStorage); }
            [[nodiscard]] const RHI::BufferDesc &GetResourceDesc() const { return _resource_desc; }
            [[nodiscard]] const RHI::BufferViewDesc *GetDefaultBufferViewDesc(bool storage = false) const
            {
                const auto &view = storage ? _default_views._uav : _default_views._srv;
                return view ? &*view : nullptr;
            }
            [[nodiscard]] bool HasCounter() const { return _default_views._create_counter; }
            [[nodiscard]] u64 DataGeneration() const { return _data_generation.load(std::memory_order_relaxed); }
            [[nodiscard]] u64 GetRequestedSize() const { return _resource_desc._size; }
            virtual RHI::ViewHandle GetOrCreateBufferView(const RHI::BufferViewDesc &desc, GPUBuffer *counter = nullptr)
            { throw std::logic_error("Buffer views are unsupported by this backend"); }
            [[nodiscard]] virtual bool IsBufferViewValid(RHI::ViewHandle handle) const { return false; }
            virtual bool TryGetBufferViewDesc(RHI::ViewHandle handle, RHI::BufferViewDesc &desc) const { return false; }
            virtual void BindBufferView(RHICommandBuffer *command, RHI::ViewHandle handle, const BindParams &params)
            { throw std::logic_error("Buffer views are unsupported by this backend"); }
            [[nodiscard]] i32 GetBindlessSRVIndex() const { return _bindless_srv_index; }
            [[nodiscard]] i32 GetBindlessUAVIndex() const { return _bindless_uav_index; }
            /// @brief  异步获取append/consume中元素个数，可能会延迟数帧
            /// @return
            virtual void GetCounter(std::function<void(u32)> callback) {};
            virtual void SetCounter(u32 counter) { _counter = counter; };
            template<typename T>
            void SetData(const Vector<T> &data)
            {
                u64 data_size = sizeof(T) * data.size();
                if (data_size > _resource_desc._size || data_size > UINT32_MAX) throw std::invalid_argument("Buffer upload size exceeds API range");
                if (_upload_stride != 0 && sizeof(T) != _upload_stride) throw std::invalid_argument("Buffer element stride mismatch");
                SetData(reinterpret_cast<const u8 *>(data.data()), static_cast<u32>(data_size));
            }
            void SetData(const u8 *data, u32 size);
            // Retain upload storage for data versions reused across frame-slot resets.
            void SetPersistentData(const u8 *data, u32 size);
            [[nodiscard]] const BufferDataVersion &CurrentDataVersion() const { return _current_data_version; }
            [[nodiscard]] const BufferDataVersion *CurrentBufferDataVersion() const override { return &_current_data_version; }

        protected:
            virtual bool IsPhysicalResourceCreated() const { return false; }
            void SetDataInternal(const u8 *data, u32 size, bool persistent);

        protected:
            RHI::BufferDesc _resource_desc;
            DefaultBufferViews _default_views;
            u32 _upload_stride = 0u;
            //for append/consume buffer
            u32 _counter = 0u;
            u8 *_initial_data = nullptr;
            u32 _initial_data_size = 0u;
            BufferDataVersion _current_data_version;
            Ref<GpuResource> _persistent_upload;
            std::atomic<u64> _data_generation{0u};
            i32 _bindless_srv_index = -1;
            i32 _bindless_uav_index = -1;
        };

        struct GeometryNativeBindings
        {
            virtual ~GeometryNativeBindings() = default;
            [[nodiscard]] virtual NativeHandle NativeResource(u32 stream = 0u) const { return {}; }
        };

        struct VertexStreamBindingSnapshot
        {
            Ref<GPUBuffer> _gpu_buffer;
            BufferDataVersion _data_version;
            u32 _size = 0u;
            u32 _stride = 0u;
        };

        struct VertexBufferBindingSnapshot
        {
            Vector<VertexStreamBindingSnapshot> _streams;
            Vector<Ref<GpuResource>> _upload_owners;
            Ref<const GeometryNativeBindings> _native_bindings;
            u64 _revision = 0u;
            u64 _source_view_revision = 0u;
            u64 _cache_revision = 0u;
            u32 _vertex_count = 0u;
        };
        static_assert(std::is_trivially_copyable_v<BufferDataVersion>);

        class VertexBuffer : public GpuResource
        {
        private:
            enum class EResolvedVertexLayoutState : u8
            {
                kEmpty,
                kBuilding,
                kReady
            };

            struct ResolvedVertexBinding
            {
                u8 _slot = 0u;
                u8 _stream_index = 0u;
            };

            struct ResolvedVertexLayout
            {
                std::array<ResolvedVertexBinding, 30> _bindings{};
                u8 _binding_count = 0u;
                u8 _first_slot = 0u;
                bool _is_slot_contiguous = false;
                std::atomic<EResolvedVertexLayoutState> _state = EResolvedVertexLayoutState::kEmpty;
            };
        public:
            static AILU_API Ref<VertexBuffer> Create(VertexBufferLayout layout, const String &name = std::format("vertex_buffer_{}", s_global_buffer_index++));
            VertexBuffer(VertexBufferLayout layout);
            virtual ~VertexBuffer() = default;
            AILU_API void SetStream(const u8 *data, u32 size, u8 stream_index, bool is_dynamic);
            AILU_API void SetGpuStream(GPUBuffer *buffer, u32 size, u8 stream_index);
            // An exclusive mapped CPU-upload backing can be filled by its authoring job; resource changes keep the owner boundary.
            AILU_API void SetData(const u8 *data, u32 size, u8 stream_index, u32 offset);
            AILU_API Ref<const VertexBufferBindingSnapshot> CaptureBindingSnapshot();
            // Zero requires full capture (GPU stream data can change without mutating this wrapper).
            [[nodiscard]] u64 BindingSnapshotCacheRevision() const { return _binding_cache_revision.load(std::memory_order_acquire); }
            virtual void BindSnapshot(RHICommandBuffer *command, const BindParams &params, const VertexBufferBindingSnapshot &snapshot)
            { Bind(command, params); }
            virtual void RequireStateSnapshot(RHICommandBuffer *command, EResourceState state,
                                              const VertexBufferBindingSnapshot &snapshot, u32 sub_res = kTotalSubRes)
            { RequireState(command, state, sub_res); }
            const u8 *GetStream(u8 index) const { return _stream_data[index]._data; };
            [[nodiscard]] GPUBuffer *GetGpuStream(u8 index) const noexcept
            {
                return index < _gpu_stream_buffers.size() ? _gpu_stream_buffers[index].get() : nullptr;
            }
            AILU_API void SetLayout(VertexBufferLayout layout);
            void EnableBindlessSRV(bool enable = true) { _bindless_srv_enabled = enable; }
            [[nodiscard]] const VertexBufferLayout &GetLayout() const { return _buffer_layout; };
            [[nodiscard]] u64 GetViewVersion() const { return _view_version.load(std::memory_order_relaxed); }
            [[nodiscard]] u64 ContentRevision() const { return _content_revision; }
            u32 GetVertexCount() const { return _vertices_count; };
            [[nodiscard]] i32 GetBindlessSRVIndex(u8 stream_index = 0u) const { return stream_index < _bindless_srv_indices.size() ? _bindless_srv_indices[stream_index] : -1; }

        protected:
            const ResolvedVertexLayout& ResolveLayout(const VertexBufferLayout &layout);
        protected:
            VertexBufferLayout _buffer_layout;
            u32 _vertices_count = 0u;
            //只读
            struct StreamData
            {
                u8 *_data;
                u64 _size;
                bool _is_dynamic;
            };
            Vector<StreamData> _stream_data;
            Vector<Vector<u8>> _owned_stream_data;
            Vector<Ref<GPUBuffer>> _gpu_stream_buffers;
            u32 _gpu_stream_count = 0u;
            std::map<EVertexSemantic, u8> _buffer_layout_indexer;
            Vector<i32> _bindless_srv_indices;
            bool _bindless_srv_enabled = true;
            std::atomic<u64> _view_version{0u};
            u64 _content_revision = 0u;
            Array<ResolvedVertexLayout, 64> _resolved_layouts;
            Ref<const VertexBufferBindingSnapshot> _binding_snapshot;
            // One owner per physical backing; captured commands and native lists retain this through GPU completion.
            mutable Ref<const GeometryNativeBindings> _native_bindings;
            u64 _binding_snapshot_serial = 0u;
            u64 _binding_cache_serial = 0u;
            std::atomic<u64> _binding_cache_revision{0u};
            // Mutation/upload callers hold LockMetadata; this token does not authorize concurrent authoring and recording.
            AILU_API void InvalidateBindingSnapshotCache();
            AILU_API void PrepareLegacyMutation();
            virtual Ref<const GeometryNativeBindings> CaptureNativeBindings() const { return {}; }
        };

        struct IndexBufferBindingSnapshot
        {
            Ref<const GeometryNativeBindings> _native_bindings;
            u64 _view_revision = 0u;
            u64 _cache_revision = 0u;
            u32 _index_count = 0u;
        };

        class IndexBuffer : public GpuResource
        {
        public:
            static AILU_API Ref<IndexBuffer> Create(u32 *indices, u32 count,
                const String &name = std::format("index_buffer_{}", s_global_buffer_index++), bool is_dynamic = false);
            IndexBuffer(u32 *indices, u32 count, bool is_dynamic);
            virtual ~IndexBuffer() = default;
            /// @brief 返回当前索引的数量
            /// @return
            [[nodiscard]] u32 GetCount() const { return _count; };
            const u8 *GetData() const { return _data; };
            // Capacity-invariant, exclusive mapped updates do not drain commands or recreate the native resource.
            AILU_API void SetData(const u8 *data, u32 size);
            AILU_API Ref<const IndexBufferBindingSnapshot> CaptureBindingSnapshot();
            [[nodiscard]] u64 BindingSnapshotCacheRevision() const { return _binding_cache_revision.load(std::memory_order_acquire); }
            virtual void BindSnapshot(RHICommandBuffer *command, const BindParams &params, const IndexBufferBindingSnapshot &snapshot)
            { Bind(command, params); }
            virtual void RequireStateSnapshot(RHICommandBuffer *command, EResourceState state, const IndexBufferBindingSnapshot &snapshot)
            { RequireState(command, state); }
            void EnableBindlessSRV(bool enable = true) { _bindless_srv_enabled = enable; }
            virtual void Resize(u32 new_size) = 0;
            [[nodiscard]] u64 GetViewVersion() const { return _view_version.load(std::memory_order_relaxed); }
            [[nodiscard]] u64 ContentRevision() const { return _content_revision; }
            [[nodiscard]] i32 GetBindlessSRVIndex() const { return _bindless_srv_index; }

        protected:
            u32 _capacity;//最大可容纳的个数
            u32 _count;   //当前索引个数
            bool _is_dynamic;
            u8 *_data = nullptr;
            i32 _bindless_srv_index = -1;
            bool _bindless_srv_enabled = true;
            std::atomic<u64> _view_version{0u};
            u64 _content_revision = 0u;
            Vector<u8> _owned_data;
            Ref<const IndexBufferBindingSnapshot> _binding_snapshot;
            u64 _binding_cache_serial = 0u;
            std::atomic<u64> _binding_cache_revision{0u};
            AILU_API void InvalidateBindingSnapshotCache();
            mutable Ref<const GeometryNativeBindings> _native_bindings;
            virtual Ref<const GeometryNativeBindings> CaptureNativeBindings() const { return {}; }
        };

        class ConstantBuffer : public GpuResource
        {
            friend class ConstBufferPool;
        public:
            static Ref<ConstantBuffer> Create(u32 size, const String &name = std::format("const_buffer_{}", s_global_buffer_index++));
            static void Release(ConstantBuffer *ptr);
            ConstantBuffer() { _res_type = EGpuResType::kConstBuffer; };
            virtual ~ConstantBuffer() = default;
            virtual u8 *GetData() { return _data; };
            [[nodiscard]] u64 GetRequestedSize() const { return _requested_size; }
            void SetData(const u8 *data, u32 size = 0u)
            {
                size = size == 0u ? static_cast<u32>(_requested_size) : std::min<u32>(size, static_cast<u32>(_requested_size));
                memcpy(_data, data, size);
            }
            virtual void Reset() {};
            template<typename T>
            static T *As(ConstantBuffer *buffer)
            {
                return reinterpret_cast<T *>(buffer->GetData());
            }

        protected:
            virtual bool IsStorageAvailableForReuse() const { return true; }
            u8 *_data = nullptr;
            u64 _requested_size = 0u;
        };

        class ConstBufferPool : public Ailu::NonCopyable
        {
        public:
            static void Init();
            static void ShutDown();
            static AILU_API ConstantBuffer *Acquire(u32 size);
            // Called only after this frame slot's final submission Fence has completed.
            static void ResetFrameSlot(u32 frame_slot);
            static void CapturePoolStats(MemoryPoolStats &out);

        private:
            struct ConstbufferNode
            {
                Ref<ConstantBuffer> _buffer;
                u32 _frame_slot = 0u;
                bool _is_available = false;
            };
            std::multimap<u32, ConstbufferNode> _buffer_pool;
        };
    }// namespace Render

    namespace Math::ALHash
    {
        template<>
        struct Hasher<Render::BufferCreateDesc>
        {
            u64 operator()(const Render::BufferCreateDesc &desc) const { return Render::CanonicalBufferCreateDescHash(desc); }
        };
        template<>
        struct Hasher<Render::BufferDesc>
        {
            u64 operator()(const Render::BufferDesc &desc) const
            {
                u64 h = 0;
                h = CombineHashes(h, std::hash<u32>()(desc._size));
                h = CombineHashes(h, std::hash<u32>()(desc._element_num));
                h = CombineHashes(h, std::hash<u32>()(desc._element_size));
                h = CombineHashes(h, std::hash<u32>()(desc._flags));
                h = CombineHashes(h, std::hash<u32>()(static_cast<u32>(desc._format)));
                h = CombineHashes(h, std::hash<u32>()(static_cast<u32>(desc._target)));
                return h;
            }
        };
    }// namespace Math::ALHash
}// namespace Ailu

#endif// !BUFFER_H__
