#pragma once
#ifndef __DESCRIPTOR_MGR__
#define __DESCRIPTOR_MGR__
#include "Render/Texture.h"
#include <array>
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Queue.h"
#include "Render/RenderingStates.h"
#include <d3dx12.h>
#include <mutex>
#include <deque>
#include "RHI/DX12/DescriptorLifetime.h"
#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/D3DSampler.h"
#include "RHI/DX12/D3DNullBuffer.h"
#include "RHI/Types/Binding.h"
#include <memory>
/*
高性能的gpu可见堆管理方式为将堆分为两个部分，一个cpu可见，一个gpu可见，前者用于存储实际资源，实际尺寸庞大，可容纳大量的描述符，
后者只用于提交至管线，每次dc/dp之前，根据跟签名的描述符表布局和资源，从前者拷贝描述符到后者，资源可能分散存储在前者（资源可能在不同的堆），按照根前面的布局将其组织成相邻的
描述符range，减少SetDescriptorTable的调用同时也减少heap的切换。
暂时为了简单起见，直接套用cpu的版本的设计，目前也没有使用描述符表的特性，每个表中只有一个描述符（见D3DShader中根签名生成部分）2024.4.20
*/
namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    // Defined once in Engine, including for allocator fixtures compiled into another module.
    AILU_API u64 AllocateBindlessOwnerIdentity();
	struct DescriptorId
	{
		u32 _heap_index = 0u;
		u32 _descriptor_index = 0u;
		u32 _generation = 0u;
	};

	struct CachedDescriptor
	{
		u32 _generation = 0u;
		D3D12_CPU_DESCRIPTOR_HANDLE _cpu_handle{};
		D3D12_GPU_DESCRIPTOR_HANDLE _gpu_handle{};
        DescriptorLifetime::ReservationRef _reservation;
	};

    struct DescriptorRecording
    {
        DescriptorLifetime::OwnerRef _owner;
        Vector<D3DResource> _resources;
        Render::CommandRenderingStatesData _statistics;
    };

	#pragma region CPUDescriptorScope
	struct DescriptorPage
	{
	public:
		DescriptorPage(const DescriptorPage& other) = delete;
		DescriptorPage& operator=(const DescriptorPage& other) = delete;
		DescriptorPage(DescriptorPage&& other) noexcept;
		DescriptorPage(u16 id, D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num,D3D12_DESCRIPTOR_HEAP_FLAGS flag);
		i16 Allocate(u16 num);
		void Free(u16 offset, u16 num, u64 frame_count);
		u16 ReleaseAllStaleBlock(u64 frame_count);
		bool HasSpace(u16 num);
		u16 AvailableDescriptorNum() const { return _available_num; }
		u16 DescriptorSize() const { return _desc_size; }
		u16 PageID() const { return _id; }
		D3D12_DESCRIPTOR_HEAP_TYPE PageType() const { return _type; }
		u32 Generation(u16 index) const { return _generations[index]; }
        u32 AdvanceGeneration(u16 index)
        {
            if (++_generations[index] == 0u) ++_generations[index];
            return _generations[index];
        }
		std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> GetDescriptorHandle(u16 index = 0) const;
		inline D3D12_GPU_DESCRIPTOR_HANDLE GetGPUDescriptorHandle(u16 index = 0) const;
		inline D3D12_CPU_DESCRIPTOR_HANDLE GetCPUDescriptorHandle(u16 index = 0) const;
		D3D12_CPU_DESCRIPTOR_HANDLE BaseCPUHandle() const { return _heap->GetCPUDescriptorHandleForHeapStart(); }
		D3D12_GPU_DESCRIPTOR_HANDLE BaseGPUHandle() const { return _flag == D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE? _heap->GetGPUDescriptorHandleForHeapStart() : (D3D12_GPU_DESCRIPTOR_HANDLE)0u; }
		const ComPtr<ID3D12DescriptorHeap>& GetHeap() const { return _heap; }
	private:
		u16 _id;
		ComPtr<ID3D12DescriptorHeap> _heap;
		D3D12_DESCRIPTOR_HEAP_TYPE _type;
		D3D12_DESCRIPTOR_HEAP_FLAGS _flag;
		u16 _available_num;
		u16 _desc_size;
		Vector<u32> _generations;
		using OffsetType = u16;
		using SizeType = u16;
		struct FreeBlockInfo;
		using FreeListByOffset = std::map<OffsetType, FreeBlockInfo>;
		using FreeListBySize = std::multimap<SizeType, FreeListByOffset::iterator>;
		struct FreeBlockInfo
		{
			FreeBlockInfo(SizeType size)
				: _size(size)
			{}
			SizeType _size;
			FreeListBySize::iterator _it_by_size;
		};
		FreeListByOffset _lut_free_block_by_offset;
		FreeListBySize _lut_free_block_by_size;
		struct StaleFreeBlock
		{
			OffsetType _offset;
			SizeType _size;
			u64 _frame_count;
			StaleFreeBlock(OffsetType offset, SizeType size, u64 frame_count)
				:_offset(offset)
				, _size(size)
				, _frame_count(frame_count)
			{}
		};
		Queue<StaleFreeBlock> _stale_blocks;
	private:
		void AddNewBlock(OffsetType offset, SizeType size);
		void FreeBlock(OffsetType offset, SizeType size);
		//List<FreeBlock> _free_blocks;
	};

	struct CPUVisibleDescriptorAllocation
	{
	public:
		CPUVisibleDescriptorAllocation()
			:_page_id(0)
			, _inner_page_offset(0)
			, _descriptor_num(0)
			, _descriptor_size(0)
			, _page_base_handle()
		{}
		CPUVisibleDescriptorAllocation(u16 page_id, u16 inner_page_offset, u16 descriptor_num, u16 descriptor_size, D3D12_CPU_DESCRIPTOR_HANDLE page_base_handle)
			:_page_id(page_id)
			, _inner_page_offset(inner_page_offset)
			, _descriptor_num(descriptor_num)
			, _descriptor_size(descriptor_size)
			, _page_base_handle(page_base_handle)
		{}
		CPUVisibleDescriptorAllocation(const CPUVisibleDescriptorAllocation& other) = delete;
		CPUVisibleDescriptorAllocation& operator=(const CPUVisibleDescriptorAllocation& other) = delete;
		CPUVisibleDescriptorAllocation(CPUVisibleDescriptorAllocation&& other) noexcept
		{
			_page_id = other._page_id;
			_inner_page_offset = other._inner_page_offset;
			_descriptor_num = other._descriptor_num;
			_descriptor_size = other._descriptor_size;
			_page_base_handle = other._page_base_handle;
			other._page_id = 0;
			other._inner_page_offset = 0;
			other._descriptor_num = 0;
			other._descriptor_size = 0;
			other._page_base_handle = D3D12_CPU_DESCRIPTOR_HANDLE();
		}
		CPUVisibleDescriptorAllocation& operator=(CPUVisibleDescriptorAllocation&& other) noexcept
		{
			_page_id = other._page_id;
			_inner_page_offset = other._inner_page_offset;
			_descriptor_num = other._descriptor_num;
			_descriptor_size = other._descriptor_size;
			_page_base_handle = other._page_base_handle;
			other._page_id = 0;
			other._inner_page_offset = 0;
			other._descriptor_num = 0;
			other._descriptor_size = 0;
			other._page_base_handle = D3D12_CPU_DESCRIPTOR_HANDLE();
			return *this;
		}
		u16 DescriptorSize() const { return _descriptor_size; }
		u16 PageID() const { return _page_id; }
		u16 PageOffset() const { return _inner_page_offset; }
		u16 DescriptorNum() const { return _descriptor_num; }
		D3D12_CPU_DESCRIPTOR_HANDLE At(u16 index) const
		{
			D3D12_CPU_DESCRIPTOR_HANDLE handle{};
			handle.ptr = _page_base_handle.ptr + (_inner_page_offset + index) * _descriptor_size;
			return handle;
		}
	private:
		u16 _descriptor_size;
		u16 _page_id;
		u16 _inner_page_offset;
		u16 _descriptor_num;
		D3D12_CPU_DESCRIPTOR_HANDLE _page_base_handle;
	};
	class CPUVisibleDescriptorAllocator
	{
	public:
		inline static const u16 kMaxDescriptorNumPerPage = 1024;
		CPUVisibleDescriptorAllocation Allocate(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num = kMaxDescriptorNumPerPage);
		void Free(CPUVisibleDescriptorAllocation&& handle);
		void ReleaseSpace();
	private:
		std::multimap<u16, u16>::iterator AddNewPage(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num = kMaxDescriptorNumPerPage);
	private:
		Vector<DescriptorPage> _pages;
		//page_available_desc_num,_page_id
		Map<D3D12_DESCRIPTOR_HEAP_TYPE, std::multimap<u16, u16>> _page_free_space_lut;
		std::mutex _mutex;
	};
	#pragma endregion

	#pragma region GPUDescriptorScope
	class D3DCommandBuffer;
	struct GPUVisibleDescriptorAllocation
	{
	public:
		GPUVisibleDescriptorAllocation():
			  _inner_page_offset(0)
			,_descriptor_num(0)
			,_generation(0u)
			,_p_page(nullptr)
		{}
		GPUVisibleDescriptorAllocation(u16 inner_page_offset, u16 descriptor_num, u32 generation, DescriptorPage* p_page)
			: _inner_page_offset(inner_page_offset)
			, _descriptor_num(descriptor_num)
			, _generation(generation)
			, _p_page(p_page)
		{}
		GPUVisibleDescriptorAllocation(const GPUVisibleDescriptorAllocation& other) = delete;
		GPUVisibleDescriptorAllocation& operator=(const GPUVisibleDescriptorAllocation& other) = delete;
		GPUVisibleDescriptorAllocation(GPUVisibleDescriptorAllocation&& other) noexcept
		{
			_inner_page_offset = other._inner_page_offset;
			_descriptor_num = other._descriptor_num;
			_generation = other._generation;
			_p_page = other._p_page;
			other._inner_page_offset = 0;
			other._descriptor_num = 0;
			other._generation = 0u;
			other._p_page = nullptr;
		}
		GPUVisibleDescriptorAllocation& operator=(GPUVisibleDescriptorAllocation&& other) noexcept
		{
			_inner_page_offset = other._inner_page_offset;
			_descriptor_num = other._descriptor_num;
			_generation = other._generation;
			_p_page = other._p_page;
			other._inner_page_offset = 0;
			other._descriptor_num = 0;
			other._generation = 0u;
			other._p_page = nullptr;
			return *this;
		}
		u16 DescriptorSize() const { return _p_page->DescriptorSize(); }
		u16 PageID() const { return _p_page->PageID(); }
		DescriptorPage* Page() const { return _p_page; }
		u16 PageOffset() const { return _inner_page_offset; }
		u16 DescriptorNum() const { return _descriptor_num; }
		u32 Generation() const { return _generation; }
		DescriptorId GetId() const { return {PageID(), _inner_page_offset, _generation}; }
		void MarkWritten() { _generation = _p_page->AdvanceGeneration(_inner_page_offset); }
		std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> At(u16 index) const
		{
			return _p_page->GetDescriptorHandle(_inner_page_offset + index);
		}
		void CommitDescriptorsForDraw(D3DCommandBuffer* cmd,u16 slot,u16 start = 0u);
		void CommitDescriptorsForDispatch(D3DCommandBuffer* cmd, u16 slot,u16 start = 0u);
		/// <summary>
		/// make sure heap setup correctly when use gpu handle directly,such as ImGui::Texture()
		/// </summary>
		/// <param name="cmd"></param>
		void SetupDescriptorHeap(D3DCommandBuffer* cmd);
	private:
		DescriptorPage* _p_page;
		u16 _inner_page_offset;
		u16 _descriptor_num;
		u32 _generation;
	};
	class GPUVisibleDescriptorAllocator
	{
		friend class D3DDescriptorMgr;
	public:
		// Staging pages are CPU-visible descriptor heaps used to build SRV/UAV descriptors.
		// The shader-visible heap used for binding is a separate heap (MainHeap).
		inline static const u16 kMaxDescriptorNumPerPage = 1024;
		inline static const u32 kMainHeapDescriptorNum = 131072;
		// Reserve stable bindless ranges up front; the remaining heap space is used by the descriptor ring.
		inline static const u32 kBindlessSRVCapacity = 65536;
		inline static const u32 kBindlessUAVCapacity = 16384;
		GPUVisibleDescriptorAllocator();
		~GPUVisibleDescriptorAllocator();
		GPUVisibleDescriptorAllocation Allocate(u16 num = 1u, D3D12_DESCRIPTOR_HEAP_TYPE type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		void Free(GPUVisibleDescriptorAllocation&& handle);
		u32 ReleaseSpace();
		void AllocationInfo(u32& total_num, u32& available_num) const;
        Ref<DescriptorRecording> BeginRecording(Ref<DescriptorRecording> reusable = {});
        void MarkExecuting(const Ref<DescriptorRecording> &recording);
        void SubmitRecording(const Ref<DescriptorRecording> &recording, u64 fence);
        void CancelRecording(const Ref<DescriptorRecording> &recording);
        void AdoptRecording(const Ref<DescriptorRecording> &source, const Ref<DescriptorRecording> &destination);
        void CollectCompleted();
        D3D12_GPU_DESCRIPTOR_HANDLE GetBindGpuHandle(const GPUVisibleDescriptorAllocation &alloc, const Ref<DescriptorRecording> &recording);
        std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> GetBindHandle(
            const GPUVisibleDescriptorAllocation &alloc, const Ref<DescriptorRecording> &recording);
		ID3D12DescriptorHeap* GetBindHeap() {return _main_heap.Get();}
#if defined(_DEBUG)
        // Test-only capacity injection. The caller must exclusively own the allocator and wait for its GPU uses first.
        void ConfigureValidationRing(u32 capacity)
        {
            std::lock_guard lock(_mainheap_mutex);
            AL_ASSERT(capacity > 0u && capacity <= kMainHeapDescriptorNum - _ring_base_index);
            _lifetime.ResetCapacity(capacity, GraphicsContextCompletedFence());
            _ring_limit = _ring_base_index + capacity;
            _ring_cursor = _ring_base_index;
            ++_heap_epoch;
            _descriptor_caches.clear();
        }
        u32 ValidationRingCursor() const { return _ring_cursor; }
        u32 ValidationRingEpoch() const { return _heap_epoch; }
        struct ValidationStatistics
        {
            u64 _ring_allocations = 0u, _descriptor_copies = 0u, _cache_hits = 0u, _ring_wraps = 0u;
            u64 _srv_active = 0u, _uav_active = 0u;
            u64 _ring_used = 0u, _ring_peak = 0u, _reservations_active = 0u, _recording_owners = 0u;
            u64 _reservations_submitted = 0u, _reservations_retired = 0u, _recordings_canceled = 0u, _ring_overflow = 0u;
            u64 _srv_pending = 0u, _uav_pending = 0u, _srv_free = 0u, _uav_free = 0u, _bindless_pending_peak = 0u;
            double _copy_cpu_ms = 0.0;
        };
        void EnableValidationStatistics(bool enabled)
        {
            std::lock_guard lock(_mainheap_mutex);
            _validation_statistics = {};
            _validation_statistics_enabled = enabled;
        }
        ValidationStatistics ReadValidationStatistics()
        {
            std::lock_guard lock(_mainheap_mutex);
            auto snapshot = _validation_statistics;
            snapshot._srv_active = _bindless_srv_active;
            snapshot._uav_active = _bindless_uav_active;
            snapshot._srv_pending = _bindless_srv_pending;
            snapshot._uav_pending = _bindless_uav_pending;
            snapshot._srv_free = _bindless_srv_capacity - _bindless_srv_active - _bindless_srv_pending;
            snapshot._uav_free = _bindless_uav_capacity - _bindless_uav_active - _bindless_uav_pending;
            snapshot._bindless_pending_peak = _bindless_pending_peak;
            snapshot._ring_used = _lifetime.Used();
            snapshot._ring_peak = _lifetime.Peak();
            snapshot._reservations_active = _lifetime.ReservationCount();
            snapshot._recording_owners = _lifetime.RecordingCount();
            snapshot._reservations_submitted = _lifetime.Submitted();
            snapshot._reservations_retired = _lifetime.Retired();
            snapshot._recordings_canceled = _lifetime.Canceled();
            snapshot._ring_overflow = _lifetime.Overflow();
            return snapshot;
        }
#endif
		// Bindless (persistent) region helpers.
		u32 BindlessSRVCapacity() const { return _bindless_srv_capacity; }
		u32 BindlessUAVCapacity() const { return _bindless_uav_capacity; }
		u32 BindlessSRVBaseIndex() const { return _bindless_srv_base_index; }
		u32 BindlessUAVBaseIndex() const { return _bindless_uav_base_index; }
		D3D12_GPU_DESCRIPTOR_HANDLE GetBindlessSRVBaseGpuHandle() const;
		D3D12_GPU_DESCRIPTOR_HANDLE GetBindlessUAVBaseGpuHandle() const;
		// Allocate a stable index into the bindless region. Returned index is 0..Capacity-1.
		u32 AllocBindlessSRVIndex(u32 count = 1);
		u32 AllocBindlessUAVIndex(u32 count = 1);
		// Release a previously allocated bindless index for reuse.
		void ReleaseBindlessSRVIndex(u32 bindless_index);
		void ReleaseBindlessUAVIndex(u32 bindless_index);
        // Publication is immutable. Updating a resource requires a new index and retiring the old one.
        void WriteBindlessSRV(u32 index, ID3D12Resource *resource, const D3D12_SHADER_RESOURCE_VIEW_DESC &desc);
        void WriteBindlessUAV(u32 index, ID3D12Resource *resource, const D3D12_UNORDERED_ACCESS_VIEW_DESC &desc, ID3D12Resource *counter = nullptr);
        // CPU identities validate ownership and publication version. Shader ABI indices remain unchanged.
        BindlessTableHandle CaptureBindlessHandle(bool uav, u32 index);
        u32 ResolveBindlessIndex(BindlessTableHandle handle);
        void ReleaseBindless(BindlessTableHandle handle);
		D3D12_GPU_DESCRIPTOR_HANDLE GetMainHeapGpuHandle(u32 heap_index) const;
	private:
        // Caller owns _mutex; Allocate may reclaim staging descriptors without recursively taking that mutex.
        u32 ReleaseSpaceUnlocked();
        D3D12_CPU_DESCRIPTOR_HANDLE GetMainHeapCpuHandle(u32 heap_index) const;
        u32 AllocateBindless(bool uav, u32 count);
        void RetireBindless(bool uav, u32 index);
        void CollectBindless(u64 completed);
        u32 ResolveBindlessIndexLocked(BindlessTableHandle handle) const;
        void RetireBindlessLocked(bool uav, u32 index);
		void CommitDescriptorsForDraw(D3DCommandBuffer* cmd,u16 slot,const GPUVisibleDescriptorAllocation& alloc);
		void CommitDescriptorsForDispatch(D3DCommandBuffer* cmd,u16 slot,const GPUVisibleDescriptorAllocation& alloc);
	private:
		std::multimap<u16, u16>::iterator AddNewPage(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num = kMaxDescriptorNumPerPage);
		std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> GetOrCopy(
			const GPUVisibleDescriptorAllocation& alloc, const Ref<DescriptorRecording> &recording);
        static u64 GraphicsContextCompletedFence();
		void RecordDescriptorCopy(const Ref<DescriptorRecording> &recording, bool allocation);
		ComPtr<ID3D12DescriptorHeap> _main_heap;
		u16 _desc_size;
        // Allocations retain page pointers; appending staging pages must not relocate existing pages.
        std::deque<DescriptorPage> _pages;
		//page_available_desc_num,_page_id
		Map<D3D12_DESCRIPTOR_HEAP_TYPE, std::multimap<u16, u16>> _page_free_space_lut;
		std::mutex _mutex;
		std::mutex _mainheap_mutex;
		//hash to gpu page index
		HashMap<u32,u16> _desc_lut;
		// MainHeap layout (shader visible):
		//  - index 0: reserved for ImGui
		//  - [BindlessSRVBaseIndex, BindlessSRVBaseIndex + BindlessSRVCapacity): persistent SRVs
		//  - [BindlessUAVBaseIndex, BindlessUAVBaseIndex + BindlessUAVCapacity): persistent UAVs
		//  - [RingBaseIndex, kMainHeapDescriptorNum): ring space for per-draw/dispatch descriptor copies
		u32 _bindless_srv_capacity = kBindlessSRVCapacity;
		u32 _bindless_uav_capacity = kBindlessUAVCapacity;
		u32 _bindless_srv_base_index = 1u;
		u32 _bindless_uav_base_index = 1u + kBindlessSRVCapacity;
		u32 _ring_base_index = 1u + kBindlessSRVCapacity + kBindlessUAVCapacity;
		u32 _ring_cursor = 1u + kBindlessSRVCapacity + kBindlessUAVCapacity;
        u32 _ring_limit = kMainHeapDescriptorNum;
		u32 _bindless_srv_cursor = 0u;
		u32 _bindless_uav_cursor = 0u;
		Vector<u32> _bindless_srv_free;
		Vector<u32> _bindless_uav_free;
		Vector<u8> _bindless_srv_inuse;
		Vector<u8> _bindless_uav_inuse;
        Vector<u8> _bindless_srv_written, _bindless_uav_written;
        Vector<u64> _bindless_srv_generations, _bindless_uav_generations;
        Vector<EBindingType> _bindless_srv_types, _bindless_uav_types;
        u64 _bindless_owner = 0u;
        Vector<ComPtr<ID3D12Resource>> _bindless_srv_resources, _bindless_uav_resources, _bindless_uav_counters;
        struct BindlessRetirement
        {
            u32 _index;
            bool _uav;
            DescriptorLifetime::Retirement _users;
        };
        std::deque<BindlessRetirement> _bindless_retirements;
        u32 _bindless_srv_active = 0u, _bindless_uav_active = 0u, _bindless_srv_pending = 0u, _bindless_uav_pending = 0u;
        u64 _bindless_pending_peak = 0u;
		ID3D12Device* _device;
        Vector<Vector<CachedDescriptor>> _descriptor_caches;
        DescriptorLifetime _lifetime{kMainHeapDescriptorNum - 1u - kBindlessSRVCapacity - kBindlessUAVCapacity};
		u32 _heap_epoch = 0u;
#if defined(_DEBUG)
        bool _validation_statistics_enabled = false;
        ValidationStatistics _validation_statistics;
#endif
	};

	class D3DDescriptorMgr
	{
		friend class D3DContext;
	public:
        static constexpr u32 kSamplerCapacity = D3DSamplerCache::kSamplerCapacity;
        u32 GetSamplerIndex(const Render::SamplerDesc &desc);
        SamplerHandle GetOrCreateSampler(const RHI::SamplerDesc &desc) { return _sampler_cache->GetOrCreateSampler(desc); }
        u32 ResolveSamplerIndex(SamplerHandle handle) const { return _sampler_cache->ResolveSamplerIndex(handle); }
        const SamplerCapabilities &GetSamplerCapabilities() const { return _sampler_cache->GetSamplerCapabilities(); }
        ID3D12DescriptorHeap *GetSamplerHeap() const { return _sampler_cache->GetSamplerHeap(); }
        D3D12_GPU_DESCRIPTOR_HANDLE GetSamplerTable() const { return GetSamplerHeap()->GetGPUDescriptorHandleForHeapStart(); }
		static void Init();
		static void Shutdown();
		static D3DDescriptorMgr& Get();
        // Teardown is quiescent; detached immutable descriptor owners may outlive the allocator itself.
        [[nodiscard]] static D3DDescriptorMgr *TryGet() noexcept;
		D3DDescriptorMgr();
		~D3DDescriptorMgr();
		GPUVisibleDescriptorAllocation AllocGPU(u16 num = 1u,D3D12_DESCRIPTOR_HEAP_TYPE type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
		{
			return _gpu_alloc->Allocate(num,type);
		};
		CPUVisibleDescriptorAllocation AllocCPU(u16 num,D3D12_DESCRIPTOR_HEAP_TYPE type)
		{
			return _cpu_alloc->Allocate(type,num);
		}
		void Free(GPUVisibleDescriptorAllocation&& alloc) {_gpu_alloc->Free(std::move(alloc));};
		void Free(CPUVisibleDescriptorAllocation&& alloc) {_cpu_alloc->Free(std::move(alloc));};
		u32 ReleaseSpace()
		{
			_cpu_alloc->ReleaseSpace();
			return _gpu_alloc->ReleaseSpace();
		}
		/// @brief 将传入的描述符分配对象拷贝到绑定堆并返回其在绑定堆中的gpu句柄
		/// @param alloc 
		/// @return 
        D3D12_GPU_DESCRIPTOR_HANDLE GetBindGpuHandle(const GPUVisibleDescriptorAllocation &alloc, D3DCommandBuffer *cmd);
        void BindNullBufferForDraw(D3DCommandBuffer *cmd, u16 slot, ENullBufferType type, bool storage);
        D3D12_GPU_DESCRIPTOR_HANDLE GetImguiHandle(const GPUVisibleDescriptorAllocation &alloc, const D3DResource &resource);
        GPUVisibleDescriptorAllocator &GpuAllocator() { return *_gpu_alloc; }
		/// @brief 将传入的描述符分配对象拷贝到绑定堆并返回其在绑定堆中的cpu和gpu句柄
		/// @param alloc 
		/// @return 
        std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> GetBindHandle(
            const GPUVisibleDescriptorAllocation &alloc, D3DCommandBuffer *cmd);
		ID3D12DescriptorHeap* GetBindHeap() {return _gpu_alloc->GetBindHeap();}
		// Bindless APIs (stable indices in the MainHeap).
		u32 AllocBindlessSRVIndex(u32 count = 1) { return _gpu_alloc->AllocBindlessSRVIndex(count); }
		u32 AllocBindlessUAVIndex(u32 count = 1) { return _gpu_alloc->AllocBindlessUAVIndex(count); }
		void ReleaseBindlessSRVIndex(u32 bindless_index) { _gpu_alloc->ReleaseBindlessSRVIndex(bindless_index); }
		void ReleaseBindlessUAVIndex(u32 bindless_index) { _gpu_alloc->ReleaseBindlessUAVIndex(bindless_index); }
        BindlessTableHandle CaptureBindlessHandle(bool uav, u32 index) { return _gpu_alloc->CaptureBindlessHandle(uav, index); }
        u32 ResolveBindlessIndex(BindlessTableHandle handle) { return _gpu_alloc->ResolveBindlessIndex(handle); }
        void ReleaseBindless(BindlessTableHandle handle) { _gpu_alloc->ReleaseBindless(handle); }
		u32 BindlessSRVCapacity() const { return _gpu_alloc->BindlessSRVCapacity(); }
		u32 BindlessUAVCapacity() const { return _gpu_alloc->BindlessUAVCapacity(); }
		u32 BindlessSRVBaseIndex() const { return _gpu_alloc->BindlessSRVBaseIndex(); }
		u32 BindlessUAVBaseIndex() const { return _gpu_alloc->BindlessUAVBaseIndex(); }
		D3D12_GPU_DESCRIPTOR_HANDLE GetBindlessSRVBaseGpuHandle() const { return _gpu_alloc->GetBindlessSRVBaseGpuHandle(); }
		D3D12_GPU_DESCRIPTOR_HANDLE GetBindlessUAVBaseGpuHandle() const { return _gpu_alloc->GetBindlessUAVBaseGpuHandle(); }
        void WriteBindlessSRV(u32 index, ID3D12Resource *resource, const D3D12_SHADER_RESOURCE_VIEW_DESC &desc)
        { _gpu_alloc->WriteBindlessSRV(index, resource, desc); }
        void WriteBindlessUAV(u32 index, ID3D12Resource *resource, const D3D12_UNORDERED_ACCESS_VIEW_DESC &desc, ID3D12Resource *counter = nullptr)
        { _gpu_alloc->WriteBindlessUAV(index, resource, desc, counter); }
		void CommitDescriptorsForDraw(D3DCommandBuffer* cmd,u16 slot,const GPUVisibleDescriptorAllocation& alloc) {
			_gpu_alloc->CommitDescriptorsForDraw(cmd,slot,alloc);
		}
		void CommitDescriptorsForDispatch(D3DCommandBuffer* cmd,u16 slot,const GPUVisibleDescriptorAllocation& alloc) {
			_gpu_alloc->CommitDescriptorsForDispatch(cmd,slot,alloc);
		}
	private:
        std::unique_ptr<D3DSamplerCache> _sampler_cache;
        std::mutex _null_buffer_mutex;
        std::array<GPUVisibleDescriptorAllocation, static_cast<size_t>(ENullBufferType::kCount) * 2u> _null_buffer_descriptors;
		GPUVisibleDescriptorAllocator* _gpu_alloc;
		CPUVisibleDescriptorAllocator* _cpu_alloc;
	};
	#pragma endregion
}


#endif // !__DESCRIPTOR_MGR__
