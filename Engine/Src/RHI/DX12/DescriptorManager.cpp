#include "Framework/Common/Log.h"
#include "pch.h"
#include "Framework/Common/Application.h"
#include "RHI/DX12/DescriptorManager.h"
#include "Framework/Common/Allocator.hpp"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/dxhelper.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Render/LegacySampler.h"
#include <chrono>
#ifdef DEAR_IMGUI
#include "Render/ImGuiRenderer.h"
#endif

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{

	#pragma region DescriptorPage
	//-----------------------------------------------------------DescriptorPage-----------------------------------------------------------------
	DescriptorPage::DescriptorPage(u16 id, D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num,D3D12_DESCRIPTOR_HEAP_FLAGS flag)
		: _id(id), _type(type), _flag(flag), _available_num(num), _desc_size(0u), _generations(num, 0u)
	{
		auto p_device = static_cast<D3DContext&>(GraphicsContext::Get()).GetDevice();
		_desc_size = p_device->GetDescriptorHandleIncrementSize(type);
		D3D12_DESCRIPTOR_HEAP_DESC desc{};
		desc.NumDescriptors = num;
		desc.Type = type;
		desc.Flags = flag;
		ThrowIfFailed(p_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&_heap)));
		AddNewBlock(0, num);
		_heap->SetName(std::format(L"DescriptorHeap_{}",id).c_str());
	}
	DescriptorPage::DescriptorPage(DescriptorPage&& other) noexcept
	{
		_id = other._id;
		_type = other._type;
		_available_num = other._available_num;
		_desc_size = other._desc_size;
		_flag = other._flag;
		_generations = std::move(other._generations);
		_heap = other._heap;
		_lut_free_block_by_offset = std::move(other._lut_free_block_by_offset);
		_lut_free_block_by_size = std::move(other._lut_free_block_by_size);
		_stale_blocks = std::move(other._stale_blocks);
		other._heap = nullptr;
	}
	bool DescriptorPage::HasSpace(u16 num)
	{
		return _lut_free_block_by_size.lower_bound(num) != _lut_free_block_by_size.end();
	}

	i16 DescriptorPage::Allocate(u16 num)
	{
		if (num > _available_num)
			return -1;
		auto size_it = _lut_free_block_by_size.lower_bound(num);
		if (size_it != _lut_free_block_by_size.end())
		{
			auto& offset_it = size_it->second;
			auto& free_block_info = offset_it->second;
			u16 new_block_offset = offset_it->first;
			u16 new_block_size = free_block_info._size;
			u16 ret_offset = new_block_offset;
			for (u16 i = 0u; i < num; ++i)
			{
				if (++_generations[ret_offset + i] == 0u)
					_generations[ret_offset + i] = 1u;
			}
			_lut_free_block_by_offset.erase(offset_it);
			_lut_free_block_by_size.erase(size_it);
			new_block_offset += num;
			new_block_size -= num;
			auto new_offset_it = _lut_free_block_by_offset.emplace(new_block_offset, new_block_size);
			auto new_size_it = _lut_free_block_by_size.emplace(new_block_size, new_offset_it.first);
			new_offset_it.first->second._it_by_size = new_size_it;
			_available_num -= num;
			return ret_offset;
		}
		return -1;
	}

	void DescriptorPage::Free(u16 offset, u16 num, u64 frame_count)
	{
		_stale_blocks.push(StaleFreeBlock(offset, num, frame_count));
	}

	u16 DescriptorPage::ReleaseAllStaleBlock(u64 frame_count)
	{
		u16 num_released = 0;
		while (!_stale_blocks.empty() && _stale_blocks.front()._frame_count <= frame_count)
		{
			auto& stale_block = _stale_blocks.front();
			auto offset = stale_block._offset;
			auto numDescriptors = stale_block._size;
			FreeBlock(offset, numDescriptors);
			num_released += numDescriptors;
			_stale_blocks.pop();
		}
		return num_released;
	}
	std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> DescriptorPage::GetDescriptorHandle(u16 index) const
	{
		return std::make_tuple(GetCPUDescriptorHandle(index),GetGPUDescriptorHandle(index));
	}
	inline D3D12_GPU_DESCRIPTOR_HANDLE DescriptorPage::GetGPUDescriptorHandle(u16 index) const
	{
		if (_flag == D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)
		{
			D3D12_GPU_DESCRIPTOR_HANDLE gh{};
			gh.ptr = _heap->GetGPUDescriptorHandleForHeapStart().ptr + index * _desc_size;
			return gh;
		}
		return (D3D12_GPU_DESCRIPTOR_HANDLE)0u;
	}
	inline D3D12_CPU_DESCRIPTOR_HANDLE DescriptorPage::GetCPUDescriptorHandle(u16 index) const
	{
		D3D12_CPU_DESCRIPTOR_HANDLE ch{};
		ch.ptr = _heap->GetCPUDescriptorHandleForHeapStart().ptr + index * _desc_size;
		return ch;
	}

	void DescriptorPage::AddNewBlock(OffsetType offset, SizeType size)
	{
		auto new_offset_it = _lut_free_block_by_offset.emplace(offset, size);
		auto new_size_it = _lut_free_block_by_size.emplace(size, new_offset_it.first);
		new_offset_it.first->second._it_by_size = new_size_it;
	}

	void DescriptorPage::FreeBlock(OffsetType offset, SizeType size)
	{
		//当释放一个块时，一共有四种情况：代码显式处理了一二两种情况，三四同时也会被处理
		//情况 1： 在释放列表中，有一个区块紧跟在被释放的区块之前。
		//情况 2：空闲列表中有一个程序块紧跟在被释放程序块之后。
		//情况 3：空闲列表中既有紧接在被释放数据块之前的数据块，也有紧接在被释放数据块之后的数据块。
		//情况 4：空闲列表中既没有紧接在被释放数据块之前的数据块，也没有紧接在被释放数据块之后的数据块。
		// Find the first element whose offset is greater than the specified offset.
		// This is the block that should appear after the block that is being freed.
		auto nextBlockIt = _lut_free_block_by_offset.upper_bound(offset);

		// Find the block that appears before the block being freed.
		auto prevBlockIt = nextBlockIt;
		// If it's not the first block in the list.
		if (prevBlockIt != _lut_free_block_by_offset.begin())
		{
			// Go to the previous block in the list.
			--prevBlockIt;
		}
		else
		{
			// Otherwise, just set it to the end of the list to indicate that no
			// block comes before the one being freed.
			prevBlockIt = _lut_free_block_by_offset.end();
		}

		// Add the number of free handles back to the heap.
		// This needs to be done before merging any blocks since merging
		// blocks modifies the numDescriptors variable.
		_available_num += size;
		//前一个块存在，并且前一个空闲块和当前需要释放的块相邻
		if (prevBlockIt != _lut_free_block_by_offset.end() && offset == prevBlockIt->first + prevBlockIt->second._size)
		{
			// The previous block is exactly behind the block that is to be freed.
			//
			// PrevBlock.Offset           Offset
			// |                          |
			// |<-----PrevBlock.Size----->|<------Size-------->|
			//

			// Increase the block size by the size of merging with the previous block.
			offset = prevBlockIt->first;
			size += prevBlockIt->second._size;

			// Remove the previous block from the free list.
			_lut_free_block_by_size.erase(prevBlockIt->second._it_by_size);
			_lut_free_block_by_offset.erase(prevBlockIt);
		}
		//后一个块存在，并且当时释放块与其相邻
		if (nextBlockIt != _lut_free_block_by_offset.end() && offset + size == nextBlockIt->first)
		{
			// The next block is exactly in front of the block that is to be freed.
			//
			// Offset               NextBlock.Offset 
			// |                    |
			// |<------Size-------->|<-----NextBlock.Size----->|

			// Increase the block size by the size of merging with the next block.
			size += nextBlockIt->second._size;

			// Remove the next block from the free list.
			_lut_free_block_by_size.erase(nextBlockIt->second._it_by_size);
			_lut_free_block_by_offset.erase(nextBlockIt);
		}
		// Add the freed block to the free list.
		AddNewBlock(offset, size);
	}
	#pragma endregion

	//-----------------------------------------------------------DescriptorPage-----------------------------------------------------------------

	#pragma region CPUVisibleDescriptorAllocator
	CPUVisibleDescriptorAllocation CPUVisibleDescriptorAllocator::Allocate(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num)
	{
		std::lock_guard lock(_mutex);
		AL_ASSERT(num < kMaxDescriptorNumPerPage);
		if (!_page_free_space_lut.contains(type))
		{
			_page_free_space_lut[type] = std::multimap<u16, u16>{};
		}
		auto page_it = _page_free_space_lut[type].lower_bound(num);
		if (page_it == _page_free_space_lut[type].end())
		{
			page_it = AddNewPage(type);
		}
		auto& page = _pages[page_it->second];
		i16 offset = page.Allocate(num);
		if (offset != -1)
		{
			_page_free_space_lut[type].erase(page_it);
			_page_free_space_lut[type].emplace(std::make_pair(page.AvailableDescriptorNum(), page.PageID()));
			return CPUVisibleDescriptorAllocation(page.PageID(), offset, num, page.DescriptorSize(), page.BaseCPUHandle());
		}
		return CPUVisibleDescriptorAllocation();
	}
	void CPUVisibleDescriptorAllocator::Free(CPUVisibleDescriptorAllocation&& handle)
	{
		std::lock_guard lock(_mutex);
        if (handle.DescriptorNum() != 0u)
            _pages[handle.PageID()].Free(handle.PageOffset(), handle.DescriptorNum(), Application::Application::Get().GetFrameCount());
        handle = CPUVisibleDescriptorAllocation{};
	}

	void CPUVisibleDescriptorAllocator::ReleaseSpace()
	{
        std::lock_guard lock(_mutex);
		_page_free_space_lut.clear();
		for (auto& page : _pages)
		{
			u16 release_num = page.ReleaseAllStaleBlock(Application::Application::Get().GetFrameCount());
			_page_free_space_lut[page.PageType()].emplace(std::make_pair(page.AvailableDescriptorNum(), page.PageID()));
            if (release_num > 0)
			{
				LOG_DEBUG("Release CPUVisibleDescripto at page{} with num {}.", page.PageID(), release_num);
			}
		}
	}

	std::multimap<u16, u16>::iterator CPUVisibleDescriptorAllocator::AddNewPage(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num)
	{
		DescriptorPage new_page(static_cast<u16>(_pages.size()), type, num,D3D12_DESCRIPTOR_HEAP_FLAG_NONE);
		_pages.emplace_back(std::move(new_page));
		return _page_free_space_lut[type].emplace(std::make_pair(num, static_cast<u16>(_pages.size() - 1)));
	}
	#pragma endregion

	#pragma region GPUVisibleDescriptorAllocator
	GPUVisibleDescriptorAllocator::GPUVisibleDescriptorAllocator()
	{
        _bindless_owner = AllocateBindlessOwnerIdentity();
		auto p_device = static_cast<D3DContext&>(GraphicsContext::Get()).GetDevice();
		AL_ASSERT(p_device != nullptr);
		_desc_size = p_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		D3D12_DESCRIPTOR_HEAP_DESC desc{};
		desc.NumDescriptors = kMainHeapDescriptorNum;
		desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		ThrowIfFailed(p_device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&_main_heap)));
		_main_heap->SetName(L"MainHeap");
		_device = p_device;
		// Initialize region layout in MainHeap.
		_bindless_srv_base_index = 1u;
		_bindless_uav_base_index = _bindless_srv_base_index + _bindless_srv_capacity;
		_ring_base_index = _bindless_uav_base_index + _bindless_uav_capacity;
		_ring_cursor = _ring_base_index;
		_bindless_srv_cursor = 0u;
		_bindless_uav_cursor = 0u;
		_bindless_srv_free.clear();
		_bindless_uav_free.clear();
		_bindless_srv_inuse.resize(_bindless_srv_capacity);
		for (auto& v : _bindless_srv_inuse)
			v = 0u;
		_bindless_uav_inuse.resize(_bindless_uav_capacity);
		for (auto& v : _bindless_uav_inuse)
			v = 0u;
        _bindless_srv_written.resize(_bindless_srv_capacity);
        _bindless_uav_written.resize(_bindless_uav_capacity);
        _bindless_srv_generations.resize(_bindless_srv_capacity);
        _bindless_uav_generations.resize(_bindless_uav_capacity);
        _bindless_srv_types.resize(_bindless_srv_capacity);
        _bindless_uav_types.resize(_bindless_uav_capacity);
        _bindless_srv_resources.resize(_bindless_srv_capacity);
        _bindless_uav_resources.resize(_bindless_uav_capacity);
        _bindless_uav_counters.resize(_bindless_uav_capacity);
		AL_ASSERT_MSG(_ring_base_index < kMainHeapDescriptorNum, "MainHeap too small for bindless region configuration!");
	}
	GPUVisibleDescriptorAllocator::~GPUVisibleDescriptorAllocator()
	{

	}
	GPUVisibleDescriptorAllocation GPUVisibleDescriptorAllocator::Allocate(u16 num, D3D12_DESCRIPTOR_HEAP_TYPE type)
	{
		std::lock_guard lock(_mutex);
        if (num == 0u || num > kMaxDescriptorNumPerPage) throw std::invalid_argument("Invalid staging descriptor count");
		if (!_page_free_space_lut.contains(type))
		{
			_page_free_space_lut[type] = std::multimap<u16, u16>{};
		}
		auto page_it = _page_free_space_lut[type].lower_bound(num);
		if (page_it == _page_free_space_lut[type].end())
		{
            ReleaseSpaceUnlocked();
            page_it = _page_free_space_lut[type].lower_bound(num);
            if (page_it == _page_free_space_lut[type].end())
            {
                page_it = AddNewPage(type);
            }
		}
		auto& page = _pages[page_it->second];
		i16 offset = page.Allocate(num);
		if (offset != -1)
		{
			_page_free_space_lut[type].erase(page_it);
			_page_free_space_lut[type].emplace(std::make_pair(page.AvailableDescriptorNum(), page.PageID()));
			return GPUVisibleDescriptorAllocation(offset, num, page.Generation(offset), &page);
		}
		return GPUVisibleDescriptorAllocation();
	}
	void GPUVisibleDescriptorAllocator::Free(GPUVisibleDescriptorAllocation&& handle)
	{
		std::lock_guard lock(_mutex);
		if(handle.Page())
			_pages[handle.PageID()].Free(handle.PageOffset(), handle.DescriptorNum(), Application::Application::Get().GetFrameCount());
        handle = GPUVisibleDescriptorAllocation{};
	}

	u32 GPUVisibleDescriptorAllocator::ReleaseSpace()
	{
        std::lock_guard lock(_mutex);
        return ReleaseSpaceUnlocked();
    }

    u32 GPUVisibleDescriptorAllocator::ReleaseSpaceUnlocked()
    {
		_page_free_space_lut.clear();
        u32 release_num = 0u;
		for (auto& page : _pages)
		{
            release_num += page.ReleaseAllStaleBlock(Application::Application::Get().GetFrameCount());
			_page_free_space_lut[page.PageType()].emplace(std::make_pair(page.AvailableDescriptorNum(), page.PageID()));
		}
        return release_num;
	}

	void GPUVisibleDescriptorAllocator::AllocationInfo(u32& total_num, u32& available_num) const
	{
		for (auto& page : _pages)
		{
			available_num += page.AvailableDescriptorNum();
		}
		total_num = static_cast<u32>(_pages.size()) * kMaxDescriptorNumPerPage;
	}

	std::multimap<u16, u16>::iterator GPUVisibleDescriptorAllocator::AddNewPage(D3D12_DESCRIPTOR_HEAP_TYPE type, u16 num)
	{
        if (_pages.size() > UINT16_MAX) throw std::runtime_error("Descriptor staging page IDs exhausted");
        LOG_DEBUG("GPUVisibleDescriptorAllocator add new page to {}",_pages.size());
		DescriptorPage new_page(static_cast<u16>(_pages.size()), type, num,D3D12_DESCRIPTOR_HEAP_FLAG_NONE);
		_pages.emplace_back(std::move(new_page));
		return _page_free_space_lut[type].emplace(std::make_pair(num, static_cast<u16>(_pages.size() - 1)));
	}

	void GPUVisibleDescriptorAllocation::CommitDescriptorsForDraw(D3DCommandBuffer* cmd, u16 slot, u16 start)
	{
		D3DDescriptorMgr::Get().CommitDescriptorsForDraw(cmd, slot, *this);
		// SetupDescriptorHeap(cmd);
		// cmd->NativeCmdList()->SetGraphicsRootDescriptorTable(slot,_p_page->GetGPUDescriptorHandle(_inner_page_offset + start));
	}

	void GPUVisibleDescriptorAllocation::CommitDescriptorsForDispatch(D3DCommandBuffer* cmd, u16 slot, u16 start)
	{
		D3DDescriptorMgr::Get().CommitDescriptorsForDispatch(cmd, slot, *this);
		// SetupDescriptorHeap(cmd);
		// cmd->NativeCmdList()->SetComputeRootDescriptorTable(slot, _p_page->GetGPUDescriptorHandle(_inner_page_offset + start));
	}

	void GPUVisibleDescriptorAllocation::SetupDescriptorHeap(D3DCommandBuffer* cmd)
	{
		auto cmd_heap_id = cmd->GetDescriptorHeapId();
		if (cmd_heap_id != _p_page->PageID())
		{
			cmd->SetDescriptorHeap(_p_page->GetHeap().Get(), _p_page->PageID());
		}
	}
	D3D12_GPU_DESCRIPTOR_HANDLE GPUVisibleDescriptorAllocator::GetBindlessSRVBaseGpuHandle() const
	{
		D3D12_GPU_DESCRIPTOR_HANDLE h = _main_heap->GetGPUDescriptorHandleForHeapStart();
		h.ptr += (SIZE_T)_desc_size * (SIZE_T)_bindless_srv_base_index;
		return h;
	}
	D3D12_GPU_DESCRIPTOR_HANDLE GPUVisibleDescriptorAllocator::GetBindlessUAVBaseGpuHandle() const
	{
		D3D12_GPU_DESCRIPTOR_HANDLE h = _main_heap->GetGPUDescriptorHandleForHeapStart();
		h.ptr += (SIZE_T)_desc_size * (SIZE_T)_bindless_uav_base_index;
		return h;
	}

	D3D12_CPU_DESCRIPTOR_HANDLE GPUVisibleDescriptorAllocator::GetMainHeapCpuHandle(u32 heap_index) const
	{
        if (heap_index >= kMainHeapDescriptorNum) throw std::out_of_range("MainHeap CPU descriptor index outside capacity");
		D3D12_CPU_DESCRIPTOR_HANDLE h = _main_heap->GetCPUDescriptorHandleForHeapStart();
		h.ptr += (SIZE_T)_desc_size * (SIZE_T)heap_index;
		return h;
	}
	D3D12_GPU_DESCRIPTOR_HANDLE GPUVisibleDescriptorAllocator::GetMainHeapGpuHandle(u32 heap_index) const
	{
        if (heap_index >= kMainHeapDescriptorNum) throw std::out_of_range("MainHeap GPU descriptor index outside capacity");
		D3D12_GPU_DESCRIPTOR_HANDLE h = _main_heap->GetGPUDescriptorHandleForHeapStart();
		h.ptr += (SIZE_T)_desc_size * (SIZE_T)heap_index;
		return h;
	}

    u32 GPUVisibleDescriptorAllocator::AllocateBindless(bool uav, u32 count)
    {
        std::lock_guard lock(_mainheap_mutex);
        if (count != 1u) throw std::invalid_argument("Bindless allocation/release supports exactly one index");
        CollectBindless(GraphicsContextCompletedFence());
        auto &free = uav ? _bindless_uav_free : _bindless_srv_free;
        auto &cursor = uav ? _bindless_uav_cursor : _bindless_srv_cursor;
        auto &states = uav ? _bindless_uav_inuse : _bindless_srv_inuse;
        auto &written = uav ? _bindless_uav_written : _bindless_srv_written;
        auto &active = uav ? _bindless_uav_active : _bindless_srv_active;
        const u32 capacity = uav ? _bindless_uav_capacity : _bindless_srv_capacity;
        if (free.empty() && cursor == capacity) throw std::runtime_error("Bindless CapacityExceeded: active or retiring indices own the region");
        const u32 index = free.empty() ? cursor : free.back();
        AL_ASSERT(states[index] == 0u);
        auto &generation = (uav ? _bindless_uav_generations : _bindless_srv_generations)[index];
        if (generation == UINT64_MAX) throw std::overflow_error("Bindless slot generation exhausted");
        if (free.empty()) ++cursor;
        else free.pop_back();
        ++generation;
        states[index] = 1u;
        written[index] = 0u;
        ++active;
        return index;
    }
    u32 GPUVisibleDescriptorAllocator::AllocBindlessSRVIndex(u32 count) { return AllocateBindless(false, count); }
    u32 GPUVisibleDescriptorAllocator::AllocBindlessUAVIndex(u32 count) { return AllocateBindless(true, count); }

    void GPUVisibleDescriptorAllocator::RetireBindless(bool uav, u32 index)
    {
        std::lock_guard lock(_mainheap_mutex);
        RetireBindlessLocked(uav, index);
    }
    void GPUVisibleDescriptorAllocator::RetireBindlessLocked(bool uav, u32 index)
    {
        auto &states = uav ? _bindless_uav_inuse : _bindless_srv_inuse;
        if (index >= states.size() || states[index] != 1u) throw std::logic_error("Bindless index is invalid or was already released");
        _bindless_retirements.push_back({index, uav, _lifetime.SnapshotUsers()});
        states[index] = 2u;
        --(uav ? _bindless_uav_active : _bindless_srv_active);
        ++(uav ? _bindless_uav_pending : _bindless_srv_pending);
        _bindless_pending_peak = std::max<u64>(_bindless_pending_peak, _bindless_retirements.size());
    }
    void GPUVisibleDescriptorAllocator::ReleaseBindlessSRVIndex(u32 index) { RetireBindless(false, index); }
    void GPUVisibleDescriptorAllocator::ReleaseBindlessUAVIndex(u32 index) { RetireBindless(true, index); }

    BindlessTableHandle GPUVisibleDescriptorAllocator::CaptureBindlessHandle(bool uav, u32 index)
    {
        std::lock_guard lock(_mainheap_mutex);
        const auto &states = uav ? _bindless_uav_inuse : _bindless_srv_inuse;
        const auto &written = uav ? _bindless_uav_written : _bindless_srv_written;
        if (index >= states.size() || states[index] != 1u || !written[index])
            throw std::invalid_argument("Bindless handle requires an active published slot");
        return {_bindless_owner, index, (uav ? _bindless_uav_generations : _bindless_srv_generations)[index],
                (uav ? _bindless_uav_types : _bindless_srv_types)[index]};
    }
    u32 GPUVisibleDescriptorAllocator::ResolveBindlessIndexLocked(BindlessTableHandle handle) const
    {
        const bool uav = handle._type == EBindingType::kStorageTexture || handle._type == EBindingType::kStorageBuffer;
        const auto &states = uav ? _bindless_uav_inuse : _bindless_srv_inuse;
        const auto &written = uav ? _bindless_uav_written : _bindless_srv_written;
        const auto &generations = uav ? _bindless_uav_generations : _bindless_srv_generations;
        const auto &types = uav ? _bindless_uav_types : _bindless_srv_types;
        if (!handle.IsValid() || handle._owner != _bindless_owner || handle._index >= states.size() ||
            states[handle._index] != 1u || !written[handle._index] || generations[handle._index] != handle._generation ||
            types[handle._index] != handle._type) throw std::invalid_argument("Stale, foreign or mistyped bindless handle");
        return handle._index;
    }
    u32 GPUVisibleDescriptorAllocator::ResolveBindlessIndex(BindlessTableHandle handle)
    {
        std::lock_guard lock(_mainheap_mutex);
        return ResolveBindlessIndexLocked(handle);
    }
    void GPUVisibleDescriptorAllocator::ReleaseBindless(BindlessTableHandle handle)
    {
        std::lock_guard lock(_mainheap_mutex);
        const auto index = ResolveBindlessIndexLocked(handle);
        RetireBindlessLocked(handle._type == EBindingType::kStorageTexture || handle._type == EBindingType::kStorageBuffer, index);
    }

    void GPUVisibleDescriptorAllocator::CollectBindless(u64 completed)
    {
        // A blocked front may conservatively delay later releases. No full-heap or historical-resource scan.
        while (!_bindless_retirements.empty() && _bindless_retirements.front()._users.IsComplete(completed))
        {
            const auto &retirement = _bindless_retirements.front();
            auto &states = retirement._uav ? _bindless_uav_inuse : _bindless_srv_inuse;
            auto &free = retirement._uav ? _bindless_uav_free : _bindless_srv_free;
            auto &resources = retirement._uav ? _bindless_uav_resources : _bindless_srv_resources;
            free.push_back(retirement._index);
            states[retirement._index] = 0u;
            resources[retirement._index].Reset();
            if (retirement._uav) _bindless_uav_counters[retirement._index].Reset();
            --(retirement._uav ? _bindless_uav_pending : _bindless_srv_pending);
            _bindless_retirements.pop_front();
        }
    }

    void GPUVisibleDescriptorAllocator::WriteBindlessSRV(u32 index, ID3D12Resource *resource, const D3D12_SHADER_RESOURCE_VIEW_DESC &desc)
    {
        std::lock_guard lock(_mainheap_mutex);
        if (index >= _bindless_srv_capacity || _bindless_srv_inuse[index] != 1u || _bindless_srv_written[index])
            throw std::logic_error("Bindless SRV publication requires a fresh active slot; rename before updating");
        _bindless_srv_resources[index] = resource;
        _device->CreateShaderResourceView(resource, &desc, GetMainHeapCpuHandle(_bindless_srv_base_index + index));
        _bindless_srv_types[index] = desc.ViewDimension == D3D12_SRV_DIMENSION_BUFFER ? EBindingType::kReadOnlyBuffer :
            desc.ViewDimension == D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE ? EBindingType::kAccelerationStructure : EBindingType::kSampledTexture;
        _bindless_srv_written[index] = 1u;
    }
    void GPUVisibleDescriptorAllocator::WriteBindlessUAV(
        u32 index, ID3D12Resource *resource, const D3D12_UNORDERED_ACCESS_VIEW_DESC &desc, ID3D12Resource *counter)
    {
        std::lock_guard lock(_mainheap_mutex);
        if (index >= _bindless_uav_capacity || _bindless_uav_inuse[index] != 1u || _bindless_uav_written[index])
            throw std::logic_error("Bindless UAV publication requires a fresh active slot; rename before updating");
        _bindless_uav_resources[index] = resource;
        _bindless_uav_counters[index] = counter;
        _device->CreateUnorderedAccessView(resource, counter, &desc, GetMainHeapCpuHandle(_bindless_uav_base_index + index));
        _bindless_uav_types[index] = desc.ViewDimension == D3D12_UAV_DIMENSION_BUFFER ? EBindingType::kStorageBuffer : EBindingType::kStorageTexture;
        _bindless_uav_written[index] = 1u;
    }

	void GPUVisibleDescriptorAllocator::RecordDescriptorCopy(const Ref<DescriptorRecording> &recording, bool allocation)
	{
		auto &stats = recording->_statistics;
		++stats.DescriptorCopyCount;
		if (allocation)
			++stats.DescriptorAllocationCount;
	}

    u64 GPUVisibleDescriptorAllocator::GraphicsContextCompletedFence()
    {
        return GraphicsContext::Get().GetFenceValueGPU();
    }

    Ref<DescriptorRecording> GPUVisibleDescriptorAllocator::BeginRecording(Ref<DescriptorRecording> reusable)
    {
        std::lock_guard lock(_mainheap_mutex);
        // The initial producer owner is created before LoadAssets creates the command fence.
        const u64 completed = reusable && reusable->_owner ? GraphicsContextCompletedFence() : 0u;
        if (reusable && reusable->_owner && (reusable->_owner->_domain != &_lifetime || reusable->_owner->_parent ||
            reusable->_owner->_phase == DescriptorLifetime::Phase::kRecording || reusable->_owner->_phase == DescriptorLifetime::Phase::kExecuting ||
            reusable->_owner->_fence > completed))
            throw std::logic_error("Descriptor owner reuse requires a completed or canceled recording");
        auto recording = reusable && reusable.use_count() == 1u ? std::move(reusable) : MakeRef<DescriptorRecording>();
        recording->_resources.clear();
        recording->_statistics.Reset();
        recording->_owner = _lifetime.Begin(recording->_owner, completed);
        return recording;
    }
    void GPUVisibleDescriptorAllocator::MarkExecuting(const Ref<DescriptorRecording> &recording)
    {
        std::lock_guard lock(_mainheap_mutex);
        _lifetime.MarkExecuting(recording->_owner);
    }
    void GPUVisibleDescriptorAllocator::SubmitRecording(const Ref<DescriptorRecording> &recording, u64 fence)
    {
        std::lock_guard lock(_mainheap_mutex);
        _lifetime.Submit(recording->_owner, fence);
    }
    void GPUVisibleDescriptorAllocator::CancelRecording(const Ref<DescriptorRecording> &recording)
    {
        std::lock_guard lock(_mainheap_mutex);
        if (recording && recording->_owner && !recording->_owner->_parent && recording->_owner->_phase == DescriptorLifetime::Phase::kRecording)
        {
            _lifetime.Cancel(recording->_owner);
            _lifetime.Collect(GraphicsContextCompletedFence());
        }
    }
    void GPUVisibleDescriptorAllocator::AdoptRecording(const Ref<DescriptorRecording> &source, const Ref<DescriptorRecording> &destination)
    {
        std::lock_guard lock(_mainheap_mutex);
        _lifetime.Adopt(source->_owner, destination->_owner);
        destination->_resources.insert(destination->_resources.end(), source->_resources.begin(), source->_resources.end());
        source->_resources.clear();
        destination->_statistics.Accumulate(source->_statistics);
        source->_statistics.Reset();
    }
    void GPUVisibleDescriptorAllocator::CollectCompleted()
    {
        std::lock_guard lock(_mainheap_mutex);
        const u64 completed = GraphicsContextCompletedFence();
        _lifetime.Collect(completed);
        CollectBindless(completed);
    }

    std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE>
    GPUVisibleDescriptorAllocator::GetOrCopy(const GPUVisibleDescriptorAllocation &alloc, const Ref<DescriptorRecording> &recording)
    {
        // Retain/Reserve validate the owner before claiming space or copying; avoid repeating those checks on every hit.
        if (!recording)
            throw std::logic_error("GPU descriptor query requires a live recording owner");
        if (!alloc.Page() || alloc.DescriptorNum() == 0u || alloc.Page()->PageType() != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
            throw std::invalid_argument("Invalid GPU descriptor staging allocation");
#if defined(_DEBUG)
        const auto validation_begin = _validation_statistics_enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
#endif
        auto &stats = recording->_statistics;
        ++stats.DescriptorCacheLookupCount;
        const DescriptorId descriptor_id = alloc.GetId();
        if (_descriptor_caches.size() <= descriptor_id._heap_index) _descriptor_caches.resize(descriptor_id._heap_index + 1u);
        auto &page_cache = _descriptor_caches[descriptor_id._heap_index];
        if (page_cache.empty()) page_cache.resize(kMaxDescriptorNumPerPage);
        auto &cached = page_cache[descriptor_id._descriptor_index];
        auto *reservation = cached._reservation.get();
        if (alloc.DescriptorNum() == 1u && cached._generation == descriptor_id._generation && reservation && !reservation->_retired)
        {
            _lifetime.Retain(recording->_owner.get(), reservation);
            ++stats.DescriptorCacheHitCount;
#if defined(_DEBUG)
            if (_validation_statistics_enabled)
            {
                ++_validation_statistics._cache_hits;
                _validation_statistics._copy_cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - validation_begin).count();
            }
#endif
            return {cached._cpu_handle, cached._gpu_handle};
        }
        ++stats.DescriptorCacheMissCount;
        const u32 begin_index = _ring_base_index + _lifetime.Reserve(recording->_owner, alloc.DescriptorNum(), GraphicsContextCompletedFence(), cached._reservation);
        if (begin_index < _ring_cursor)
        {
            ++_heap_epoch;
#if defined(_DEBUG)
            if (_validation_statistics_enabled) ++_validation_statistics._ring_wraps;
#endif
        }
        auto cpu_handle = GetMainHeapCpuHandle(begin_index);
        auto gpu_handle = GetMainHeapGpuHandle(begin_index);
        _device->CopyDescriptorsSimple(alloc.DescriptorNum(), cpu_handle, std::get<0>(alloc.At(0u)), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        _ring_cursor = begin_index + alloc.DescriptorNum();
        RecordDescriptorCopy(recording, true);
#if defined(_DEBUG)
        if (_validation_statistics_enabled)
        {
            ++_validation_statistics._ring_allocations;
            _validation_statistics._descriptor_copies += alloc.DescriptorNum();
            _validation_statistics._copy_cpu_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - validation_begin).count();
        }
#endif
        if (alloc.DescriptorNum() == 1u) cached = {descriptor_id._generation, cpu_handle, gpu_handle, _lifetime.Reservations().back()};
        return {cpu_handle, gpu_handle};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE GPUVisibleDescriptorAllocator::GetBindGpuHandle(
        const GPUVisibleDescriptorAllocation &alloc, const Ref<DescriptorRecording> &recording)
    {
        std::lock_guard lock(_mainheap_mutex);
        return std::get<1>(GetOrCopy(alloc, recording));
    }
    std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> GPUVisibleDescriptorAllocator::GetBindHandle(
        const GPUVisibleDescriptorAllocation &alloc, const Ref<DescriptorRecording> &recording)
    {
        std::lock_guard lock(_mainheap_mutex);
        return GetOrCopy(alloc, recording);
    }
    void GPUVisibleDescriptorAllocator::CommitDescriptorsForDraw(D3DCommandBuffer *cmd, u16 slot, const GPUVisibleDescriptorAllocation &alloc)
    {
        const auto handle = GetBindGpuHandle(alloc, cmd->GetDescriptorRecording(*this));
        cmd->SetDescriptorHeap(_main_heap.Get(), 1024u);
        cmd->SetGraphicsRootDescriptorTable(slot, handle);
    }
    void GPUVisibleDescriptorAllocator::CommitDescriptorsForDispatch(D3DCommandBuffer *cmd, u16 slot, const GPUVisibleDescriptorAllocation &alloc)
    {
        const auto handle = GetBindGpuHandle(alloc, cmd->GetDescriptorRecording(*this));
        cmd->SetDescriptorHeap(_main_heap.Get(), 1024u);
        cmd->NativeCmdList()->SetComputeRootDescriptorTable(slot, handle);
    }
    D3D12_GPU_DESCRIPTOR_HANDLE D3DDescriptorMgr::GetBindGpuHandle(const GPUVisibleDescriptorAllocation &alloc, D3DCommandBuffer *cmd)
    {
        if (cmd == nullptr) throw std::invalid_argument("GPU descriptor query requires a command buffer");
        return _gpu_alloc->GetBindGpuHandle(alloc, cmd->GetDescriptorRecording(*_gpu_alloc));
    }
    std::tuple<D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE> D3DDescriptorMgr::GetBindHandle(
        const GPUVisibleDescriptorAllocation &alloc, D3DCommandBuffer *cmd)
    {
        if (cmd == nullptr) throw std::invalid_argument("GPU descriptor query requires a command buffer");
        return _gpu_alloc->GetBindHandle(alloc, cmd->GetDescriptorRecording(*_gpu_alloc));
    }
    D3D12_GPU_DESCRIPTOR_HANDLE D3DDescriptorMgr::GetImguiHandle(const GPUVisibleDescriptorAllocation &alloc, const D3DResource &resource)
    {
#ifdef DEAR_IMGUI
        auto recording = Render::ImGuiRenderer::Get().DescriptorRecording();
        if (resource && (recording->_resources.empty() || recording->_resources.back().Get() != resource.Get()))
            recording->_resources.emplace_back(resource);
        return _gpu_alloc->GetBindGpuHandle(alloc, recording);
#else
        throw std::logic_error("Ownerless texture GPU handles require the legacy ImGui recording adapter");
#endif
    }
	#pragma endregion

	#pragma region D3DDescriptorMgr
	static D3DDescriptorMgr* g_DescriptorMgr;
	void D3DDescriptorMgr::Init()
	{
		if(!g_DescriptorMgr)
			g_DescriptorMgr = AL_NEW_TAG(EMemoryTag::kRenderer, D3DDescriptorMgr);
	}
    void D3DDescriptorMgr::Shutdown()
    {
		AL_DELETE(g_DescriptorMgr);
    }
    D3DDescriptorMgr &D3DDescriptorMgr::Get()
    {
        return *g_DescriptorMgr;
    }
    D3DDescriptorMgr *D3DDescriptorMgr::TryGet() noexcept
    {
        return g_DescriptorMgr;
    }
    u32 D3DDescriptorMgr::GetSamplerIndex(const Render::SamplerDesc &desc)
    {
        return ResolveSamplerIndex(GetOrCreateSampler(Render::ToRhiSamplerDesc(desc)));
    }

    D3DDescriptorMgr::D3DDescriptorMgr()
    {
        auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
        _sampler_cache = std::make_unique<D3DSamplerCache>(device);
        GetSamplerIndex(Render::SamplerDesc{});
        _gpu_alloc = AL_NEW_TAG(EMemoryTag::kRenderer, GPUVisibleDescriptorAllocator);
        _cpu_alloc = AL_NEW_TAG(EMemoryTag::kRenderer, CPUVisibleDescriptorAllocator);
    }
    D3DDescriptorMgr::~D3DDescriptorMgr()
    {
        for (auto &allocation : _null_buffer_descriptors)
            if (allocation.Page() != nullptr) _gpu_alloc->Free(std::move(allocation));
		AL_DELETE(_gpu_alloc);
		AL_DELETE(_cpu_alloc);
    }
    void D3DDescriptorMgr::BindNullBufferForDraw(D3DCommandBuffer *cmd, u16 slot, ENullBufferType type, bool storage)
    {
        if (cmd == nullptr || type >= ENullBufferType::kCount) throw std::invalid_argument("Invalid null buffer binding");
        const size_t index = static_cast<size_t>(type) * 2u + (storage ? 1u : 0u);
        auto &cached = _null_buffer_descriptors[index];
        {
            std::lock_guard lock(_null_buffer_mutex);
            if (cached.Page() == nullptr)
            {
                auto allocation = _gpu_alloc->Allocate(1u);
                const auto [cpu, gpu] = allocation.At(0u);
                auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
                const auto format = type == ENullBufferType::kRaw ? DXGI_FORMAT_R32_TYPELESS :
                    type == ENullBufferType::kFloat ? DXGI_FORMAT_R32_FLOAT : type == ENullBufferType::kSint ? DXGI_FORMAT_R32_SINT :
                    type == ENullBufferType::kUint ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_UNKNOWN;
                if (storage)
                {
                    D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
                    desc.Format = format;
                    desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                    desc.Buffer.NumElements = 1u;
                    desc.Buffer.StructureByteStride = type == ENullBufferType::kStructured ? 4u : 0u;
                    desc.Buffer.Flags = type == ENullBufferType::kRaw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
                    device->CreateUnorderedAccessView(nullptr, nullptr, &desc, cpu);
                }
                else
                {
                    D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
                    desc.Format = format;
                    desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                    desc.Buffer.NumElements = 1u;
                    desc.Buffer.StructureByteStride = type == ENullBufferType::kStructured ? 4u : 0u;
                    desc.Buffer.Flags = type == ENullBufferType::kRaw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE;
                    device->CreateShaderResourceView(nullptr, &desc, cpu);
                }
                allocation.MarkWritten();
                cached = std::move(allocation);
            }
        }
        // The ordinary recording owner pins the copied GPU descriptor until its real submission fence completes.
        cached.CommitDescriptorsForDraw(cmd, slot);
    }
#pragma endregion
}


