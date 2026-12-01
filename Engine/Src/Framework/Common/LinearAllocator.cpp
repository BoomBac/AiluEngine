#include "Framework/Common/LinearAllocator.h"
#include <algorithm>
#include <new>

namespace Ailu
{
    namespace
    {
        std::atomic<u64> s_next_instance{0u};
    }

    LinearAllocator::LinearAllocator(u64 page_size, EMemoryTag tag)
        : _page_size(std::max<u64>(1u, page_size)), _tag(tag), _instance(++s_next_instance)
    {
    }

    LinearAllocator::~LinearAllocator()
    {
        AL_ASSERT(!HasMarkers());
        for (auto &page : _pages)
            AL_FREE(page._data);
    }

    bool LinearAllocator::AddPage(u64 size)
    {
        // Bound pointer differences and leave room for the backing Allocator header arithmetic.
        if (size > static_cast<u64>((std::numeric_limits<ptrdiff_t>::max)()) || size > (std::numeric_limits<u64>::max)() - _total_size)
            return false;
        u8 *data = nullptr;
        try
        {
            data = AL_ALLOC_TAG(_tag, u8, size);
            if (data == nullptr)
                return false;
            _pages.push_back({data, size, 0u});
        }
        catch (const std::bad_alloc &)
        {
            AL_FREE(data);
            return false;
        }
        _total_size += size;
        ++_page_growth_count;
        return true;
    }

    void *LinearAllocator::AllocateSlow(u64 size, u64 align)
    {
        u64 offset = 0u;
        u64 page_index = _pages.empty() ? 0u : _current_page + 1u;
        while (page_index < _pages.size() && !FindOffset(_pages[page_index], size, align, offset))
            ++page_index;
        if (page_index == _pages.size())
        {
            if (!AddPage(std::max(_page_size, size + align - 1u)))
                return nullptr;
            const bool fits = FindOffset(_pages[page_index], size, align, offset);
            AL_ASSERT(fits);
            if (!fits)
                return nullptr;
        }
        _current_page = page_index;
        return CommitAllocation(_pages[page_index], size, offset);
    }

    void LinearAllocator::Reset()
    {
        for (auto &page : _pages)
            page._offset = 0u;
        _current_page = 0u;
        _used_size = 0u;
        _padding_size = 0u;
        _top_marker = 0u;
        ++_generation;
    }

    bool LinearAllocator::Trim()
    {
        if (HasMarkers())
        {
            AL_ASSERT(!HasMarkers());
            return false;
        }
        u64 retained = 0u;
        for (auto &page : _pages)
        {
            if (page._offset == 0u)
            {
                _total_size -= page._size;
                AL_FREE(page._data);
            }
            else
                _pages[retained++] = page;
        }
        _pages.resize(static_cast<size_t>(retained));
        _current_page = retained == 0u ? 0u : retained - 1u;
        ++_generation;
        return true;
    }

    LinearAllocator::Marker LinearAllocator::Mark() const
    {
        Marker marker;
        marker._owner = this;
        marker._instance = _instance;
        marker._generation = _generation;
        marker._id = ++_next_marker;
        marker._previous = _top_marker;
        marker._page = _current_page;
        marker._offset = _pages.empty() ? 0u : _pages[_current_page]._offset;
        marker._used = _used_size;
        marker._consumed = ConsumedSize();
        _top_marker = marker._id;
        return marker;
    }

    bool LinearAllocator::Rewind(const Marker &marker)
    {
        const bool valid = marker._owner == this && marker._instance == _instance && marker._generation == _generation &&
                           marker._id != 0u && marker._id == _top_marker && marker._used <= _used_size;
        if (!valid)
        {
            AL_ASSERT(valid);
            return false;
        }
        for (u64 i = marker._page + 1u; i <= _current_page && i < _pages.size(); ++i)
            _pages[i]._offset = 0u;
        if (!_pages.empty())
            _pages[marker._page]._offset = marker._offset;
        _current_page = marker._page;
        _used_size = marker._used;
        _padding_size = marker._consumed - marker._used;
        _top_marker = marker._previous;
        return true;
    }
}
