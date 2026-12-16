#pragma once

#include "Framework/Core/Types.h"

namespace Ailu
{
    namespace ECS
    {
        using Entity = u64;
        using ComponentTypeId = u32;
        struct CHierarchy;
        static const Entity kInvalidEntity = 0u;
        static const u32 kMaxEntityCapacity = 1'000'000u;

        // --- Entity Handle helpers (index + generation packed in u64) ---
        // Bits 0–31 = index, Bits 32–63 = generation
        inline u32 EntityIndex(Entity e) { return static_cast<u32>(e & 0xFFFFFFFFull); }
        inline u32 EntityGeneration(Entity e) { return static_cast<u32>((e >> 32) & 0xFFFFFFFFull); }
        inline Entity MakeEntity(u32 index, u32 generation) { return (static_cast<u64>(generation) << 32) | index; }

    }// namespace ECS
}// namespace Ailu
