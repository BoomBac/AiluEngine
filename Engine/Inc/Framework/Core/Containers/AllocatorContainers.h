#pragma once

#include "Framework/Common/HeapAllocator.h"
#include <map>
#include <memory_resource>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Ailu
{
    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
    using HeapVector = std::vector<T, HeapAllocator<T, Tag>>;
    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
    using OwnedHeapVector = std::vector<T, OwnedHeapAllocator<T, Tag>>;
    template<typename K, typename V, EMemoryTag Tag = EMemoryTag::kDefault, typename Compare = std::less<K>>
    using HeapMap = std::map<K, V, Compare, HeapAllocator<std::pair<const K, V>, Tag>>;
    template<typename K, typename V, EMemoryTag Tag = EMemoryTag::kDefault, typename Hash = std::hash<K>, typename Equal = std::equal_to<K>>
    using HeapHashMap = std::unordered_map<K, V, Hash, Equal, HeapAllocator<std::pair<const K, V>, Tag>>;
    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault, typename Compare = std::less<T>>
    using HeapSet = std::set<T, Compare, HeapAllocator<T, Tag>>;
    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault, typename Hash = std::hash<T>, typename Equal = std::equal_to<T>>
    using HeapHashSet = std::unordered_set<T, Hash, Equal, HeapAllocator<T, Tag>>;

    // Names describe intended lifetime only. Always pass the intended resource explicitly, including on copies.
    template<typename T>
    using ScratchVector = std::pmr::vector<T>;
    template<typename K, typename V, typename Compare = std::less<K>>
    using ScratchMap = std::pmr::map<K, V, Compare>;
    template<typename K, typename V, typename Hash = std::hash<K>, typename Equal = std::equal_to<K>>
    using ScratchHashMap = std::pmr::unordered_map<K, V, Hash, Equal>;
    template<typename T, typename Compare = std::less<T>>
    using ScratchSet = std::pmr::set<T, Compare>;
    template<typename T, typename Hash = std::hash<T>, typename Equal = std::equal_to<T>>
    using ScratchHashSet = std::pmr::unordered_set<T, Hash, Equal>;
    template<typename T>
    using FrameVector = std::pmr::vector<T>;
    template<typename K, typename V, typename Compare = std::less<K>>
    using FrameMap = std::pmr::map<K, V, Compare>;
    template<typename K, typename V, typename Hash = std::hash<K>, typename Equal = std::equal_to<K>>
    using FrameHashMap = std::pmr::unordered_map<K, V, Hash, Equal>;
    template<typename T, typename Compare = std::less<T>>
    using FrameSet = std::pmr::set<T, Compare>;
    template<typename T, typename Hash = std::hash<T>, typename Equal = std::equal_to<T>>
    using FrameHashSet = std::pmr::unordered_set<T, Hash, Equal>;
}// namespace Ailu
