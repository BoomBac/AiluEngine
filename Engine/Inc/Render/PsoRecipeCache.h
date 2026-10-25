#pragma once

#include "Render/PsoRecipeArtifact.h"
#include <cstdint>
#include <filesystem>
#include <mutex>

namespace Ailu::Render
{
    struct PsoRecipeCacheStats
    {
        std::uint64_t _capture_count = 0;
        std::uint64_t _unique_record_count = 0;
        std::uint64_t _flush_count = 0;
        std::uint64_t _flush_failure_count = 0;
        std::uint64_t _load_failure_count = 0;
    };

    // Runtime capture is memory-only until Flush/Close; the file is never touched on a draw call.
    class AILU_API PsoRecipeCache
    {
    public:
        // Read-only package initialization defers loading until manifest validation and never flushes to disk.
        bool Initialize(const std::filesystem::path &library_root, bool writable = true);
        bool LoadValidated(const std::filesystem::path &recipe_path);
        bool Capture(const PsoRecipeArtifact &record);
        PsoRecipeSet Snapshot() const;
        bool Flush();
        void Close();
        PsoRecipeCacheStats GetStats() const;

    private:
        mutable std::mutex _mutex;
        mutable std::mutex _flush_mutex;
        PsoRecipeSet _recipes;
        std::filesystem::path _recipe_path;
        std::filesystem::path _temp_path;
        PsoRecipeCacheStats _stats;
        bool _initialized = false;
        bool _writable = true;
    };
}
