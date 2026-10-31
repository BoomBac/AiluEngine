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
#include "Framework/Common/Misc.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/ShaderInterop.h"
#include <atomic>
#include <functional>

namespace Ailu
{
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

        struct BufferDataVersion
        {
            FrameUploadAllocation _upload;
            u64 _generation = 0u;
            u32 _size = 0u;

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
            i32 _base_vertex_location;
            u32 _start_index_location;
            u32 _start_instance_location;
        };

        struct PrimitiveIndirectDrawArguments
        {
            CBufferPrimitiveDrawData _primitive_draw_data{};
            DrawIndexedArguments _draw_arguments{};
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
            static Ref<GPUBuffer> Create(EGPUBufferTarget target, u32 element_size, u32 element_num, const String &name = std::format("common_buffer_{}", s_global_buffer_index++));
            GPUBuffer(BufferDesc desc) : _desc(desc)
            {
                _desc._is_random_write |= static_cast<bool>(desc._target & EGPUBufferTarget::kAppend);
                _res_type = EGpuResType::kBuffer;
                _desc._size = desc._size == 0 ? desc._element_num * desc._element_size : desc._size;
            }
            virtual ~GPUBuffer();
            virtual void ReadBack(u8 *dst, u32 size) {};
            virtual void ReadBackAsync(u8 *dst, u32 size, std::function<void()> on_complete) {};
            [[nodiscard]] bool IsRandomAccess() const { return _desc._is_random_write; };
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
                AL_ASSERT(data_size <= _mem_size);
                AL_ASSERT(sizeof(T) == _desc._element_size);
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
            BufferDesc _desc;
            //for append/consume buffer
            u32 _counter = 0u;
            u8 *_initial_data = nullptr;
            u32 _initial_data_size = 0u;
            BufferDataVersion _current_data_version;
            Ref<GpuResource> _persistent_upload;
            u64 _data_generation = 0u;
            i32 _bindless_srv_index = -1;
            i32 _bindless_uav_index = -1;
        };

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
            static Ref<VertexBuffer> Create(VertexBufferLayout layout, const String &name = std::format("vertex_buffer_{}", s_global_buffer_index++));
            VertexBuffer(VertexBufferLayout layout);
            virtual ~VertexBuffer() = default;
            void SetStream(u8 *data, u32 size, u8 stream_index, bool is_dynamic);
            void SetGpuStream(GPUBuffer *buffer, u32 size, u8 stream_index);
            void SetData(u8 *data, u32 size, u8 stream_index, u32 offset);
            u8 *GetStream(u8 index) { return _stream_data[index]._data; };
            [[nodiscard]] GPUBuffer *GetGpuStream(u8 index) const noexcept
            {
                return index < _gpu_stream_buffers.size() ? _gpu_stream_buffers[index].get() : nullptr;
            }
            void SetLayout(VertexBufferLayout layout) { _buffer_layout = std::move(layout); };
            void EnableBindlessSRV(bool enable = true) { _bindless_srv_enabled = enable; }
            [[nodiscard]] const VertexBufferLayout &GetLayout() const { return _buffer_layout; };
            [[nodiscard]] u64 GetViewVersion() const { return _view_version; }
            u32 GetVertexCount() const { return _vertices_count; };
            [[nodiscard]] i32 GetBindlessSRVIndex(u8 stream_index = 0u) const { return stream_index < _bindless_srv_indices.size() ? _bindless_srv_indices[stream_index] : -1; }

        protected:
            const ResolvedVertexLayout& ResolveLayout(const VertexBufferLayout &layout);
        protected:
            VertexBufferLayout _buffer_layout;
            u32 _vertices_count;
            //只读
            struct StreamData
            {
                u8 *_data;
                u64 _size;
                bool _is_dynamic;
            };
            Vector<StreamData> _stream_data;
            Vector<Ref<GPUBuffer>> _gpu_stream_buffers;
            std::map<EVertexSemantic, u8> _buffer_layout_indexer;
            Vector<i32> _bindless_srv_indices;
            bool _bindless_srv_enabled = true;
            u64 _view_version = 0u;
            Array<ResolvedVertexLayout, 64> _resolved_layouts;
        };

        class IndexBuffer : public GpuResource
        {
        public:
            static Ref<IndexBuffer> Create(u32 *indices, u32 count, const String &name = std::format("index_buffer_{}", s_global_buffer_index++), bool is_dynamic = false);
            IndexBuffer(u32 *indices, u32 count, bool is_dynamic);
            virtual ~IndexBuffer() = default;
            /// @brief 返回当前索引的数量
            /// @return
            [[nodiscard]] u32 GetCount() const { return _count; };
            u8 *GetData() { return _data; };
            void SetData(u8 *data, u32 size);
            void EnableBindlessSRV(bool enable = true) { _bindless_srv_enabled = enable; }
            virtual void Resize(u32 new_size) = 0;
            [[nodiscard]] u64 GetViewVersion() const { return _view_version; }
            [[nodiscard]] i32 GetBindlessSRVIndex() const { return _bindless_srv_index; }

        protected:
            u32 _capacity;//最大可容纳的个数
            u32 _count;   //当前索引个数
            bool _is_dynamic;
            u8 *_data = nullptr;
            i32 _bindless_srv_index = -1;
            bool _bindless_srv_enabled = true;
            u64 _view_version = 0u;
        };

        class ConstantBuffer : public GpuResource
        {
        public:
            static Ref<ConstantBuffer> Create(u32 size, const String &name = std::format("const_buffer_{}", s_global_buffer_index++));
            static void Release(ConstantBuffer *ptr);
            ConstantBuffer() { _res_type = EGpuResType::kConstBuffer; };
            virtual ~ConstantBuffer() = default;
            virtual u8 *GetData() { return _data; };
            void SetData(const u8 *data, u32 size = 0u)
            {
                size = size == 0u ? (u32) _mem_size : std::min<u32>(size, (u32) _mem_size);
                memcpy(_data, data, size);
            }
            virtual void Reset() {};
            template<typename T>
            static T *As(ConstantBuffer *buffer)
            {
                return reinterpret_cast<T *>(buffer->GetData());
            }

        protected:
            u8 *_data = nullptr;
        };

        class ConstBufferPool : public Ailu::Core::NonCopyble
        {
        public:
            static void Init();
            static void ShutDown();
            static ConstantBuffer *Acquire(u32 size);

        private:
            struct ConstbufferNode
            {
                Ref<ConstantBuffer> _buffer;
                u64 _access_frame_count = 0u;
            };
            std::multimap<u32, ConstbufferNode> _buffer_pool;
        };
    }// namespace Render

    namespace Math::ALHash
    {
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
