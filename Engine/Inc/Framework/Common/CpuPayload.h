#pragma once

#include "Framework/Core/CoreMinimal.h"
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_set>

namespace Ailu
{
    // Measured CPU-owned payload only. Object/allocator/node overhead, references and GPU/pool backing are separate domains.
    // Coverage notes are static strings: querying a provider does not allocate a diagnostic string.
    struct CpuPayloadUsage
    {
        u64 _used_bytes = 0u;
        u64 _capacity_bytes = 0u;
        bool _available = false;
        const char *_coverage_note = "CPU payload provider is unavailable";

        static CpuPayloadUsage Known(const char *coverage_note) { return {0u, 0u, true, coverage_note}; }
        static CpuPayloadUsage Unavailable(const char *reason) { return {0u, 0u, false, reason}; }
        void AddBytes(u64 used_bytes, u64 capacity_bytes)
        {
            if (!_available) return;
            if (capacity_bytes < used_bytes || used_bytes > std::numeric_limits<u64>::max() - _used_bytes ||
                capacity_bytes > std::numeric_limits<u64>::max() - _capacity_bytes)
            {
                *this = Unavailable("CPU payload byte count overflow or invalid capacity");
                return;
            }
            _used_bytes += used_bytes;
            _capacity_bytes += capacity_bytes;
        }
        void AddUsage(const CpuPayloadUsage &usage)
        {
            if (!usage._available) { *this = Unavailable(usage._coverage_note); return; }
            AddBytes(usage._used_bytes, usage._capacity_bytes);
        }
        template<typename Container> void AddVector(const Container &values)
        {
            AddBytes(static_cast<u64>(values.size()) * sizeof(typename Container::value_type),
                     static_cast<u64>(values.capacity()) * sizeof(typename Container::value_type));
        }
        // Node payload only; implementation-specific tree/hash node and bucket allocations are deliberately excluded.
        template<typename Container> void AddEntries(const Container &values)
        {
            const u64 bytes = static_cast<u64>(values.size()) * sizeof(typename Container::value_type);
            AddBytes(bytes, bytes);
        }
        // Count external character storage only. Inline string bytes are already part of their containing value/object.
        template<typename Char, typename Traits, typename Allocator> void AddString(const std::basic_string<Char, Traits, Allocator> &value)
        {
            const auto data_address = reinterpret_cast<std::uintptr_t>(value.data());
            const auto object_address = reinterpret_cast<std::uintptr_t>(&value);
            if (data_address >= object_address && data_address - object_address < sizeof(value)) return;
            AddBytes(static_cast<u64>(value.size()) * sizeof(Char), (static_cast<u64>(value.capacity()) + 1u) * sizeof(Char));
        }
    };

    // One capture owns this context. Shared CPU blocks can be attributed once without extending their lifetime or using global state.
    class CpuPayloadContext
    {
    public:
        bool Claim(const void *block) { return block != nullptr && _blocks.insert(block).second; }
    private:
        std::unordered_set<const void *> _blocks;
    };

    class AILU_API ICpuPayloadProvider
    {
    public:
        virtual ~ICpuPayloadProvider() = default;
        // Follow the owner's existing mutation/synchronization contract; do not load, serialize or upload to measure memory.
        virtual CpuPayloadUsage GetCpuPayloadUsage() const = 0;
        virtual CpuPayloadUsage GetCpuPayloadUsage(CpuPayloadContext &context) const { (void)context; return GetCpuPayloadUsage(); }
    };
}
