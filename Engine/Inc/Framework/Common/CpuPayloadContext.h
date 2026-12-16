#pragma once

#include <unordered_set>

namespace Ailu
{
    // One capture owns this context. Shared CPU blocks can be attributed once without extending their lifetime or using global state.
    class CpuPayloadContext
    {
    public:
        bool Claim(const void *block) { return block != nullptr && _blocks.insert(block).second; }

    private:
        std::unordered_set<const void *> _blocks;
    };
}
