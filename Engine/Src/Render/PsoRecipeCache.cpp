#include "Render/PsoRecipeCache.h"
#include <algorithm>
#include <fstream>
#include <limits>
#include <windows.h>

namespace Ailu::Render
{
    namespace
    {
        bool SameIdentity(const PsoRecipeArtifact &left, const PsoRecipeArtifact &right)
        {
            return left._pipeline_type == right._pipeline_type && left._logical_shader_uri == right._logical_shader_uri &&
                left._shader_domain == right._shader_domain && left._pass_or_kernel_name == right._pass_or_kernel_name &&
                left._pass_or_kernel_index == right._pass_or_kernel_index &&
                left._variant_identity == right._variant_identity && left._variant_keywords == right._variant_keywords &&
                left._artifact_fingerprint == right._artifact_fingerprint &&
                left._artifact_content_revision == right._artifact_content_revision && left._state == right._state;
        }

        void AddUsage(std::uint64_t &target, std::uint64_t value)
        {
            const auto max_value = std::numeric_limits<std::uint64_t>::max();
            target = max_value - target < value ? max_value : target + value;
        }

        bool ReadFile(const std::filesystem::path &path, std::vector<std::uint8_t> &data)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            if (!input.is_open())
                return false;
            const auto size = input.tellg();
            if (size <= 0 || static_cast<std::uint64_t>(size) > kPsoRecipeMaxFileBytes)
                return false;
            data.resize(static_cast<std::size_t>(size));
            input.seekg(0, std::ios::beg);
            return static_cast<bool>(input.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size())));
        }
    }

    bool PsoRecipeCache::Initialize(const std::filesystem::path &library_root, bool writable)
    {
        {
            std::lock_guard lock(_mutex);
            if (_initialized)
                return false;
            _recipe_path = library_root / "recipes.bin";
            _temp_path = library_root / "recipes.bin.tmp";
            _writable = writable;
            _initialized = true;
        }
        // Package records are loaded explicitly only after manifest validation; never scan arbitrary package files.
        if (writable && std::filesystem::exists(_recipe_path))
            LoadValidated(_recipe_path);
        return true;
    }

    bool PsoRecipeCache::LoadValidated(const std::filesystem::path &recipe_path)
    {
        std::vector<std::uint8_t> data;
        PsoRecipeSet loaded;
        std::string error;
        if (!ReadFile(recipe_path, data) || !DeserializePsoRecipeSet(data, loaded, &error))
        {
            std::lock_guard lock(_mutex);
            ++_stats._load_failure_count;
            return false;
        }
        std::lock_guard lock(_mutex);
        if (!_initialized)
            return false;
        _recipes = std::move(loaded);
        _stats._unique_record_count = _recipes._records.size();
        return true;
    }

    bool PsoRecipeCache::Capture(const PsoRecipeArtifact &record)
    {
        PsoRecipeSet normalized{{record}};
        std::string error;
        if (!CanonicalizePsoRecipeSet(normalized, &error) || normalized._records.empty())
            return false;
        auto incoming = std::move(normalized._records.front());
        incoming._usage_count = std::max<std::uint64_t>(incoming._usage_count, 1u);

        std::lock_guard lock(_mutex);
        auto it = std::find_if(_recipes._records.begin(), _recipes._records.end(),
                               [&incoming](const auto &existing) { return SameIdentity(existing, incoming); });
        if (it == _recipes._records.end())
            _recipes._records.emplace_back(std::move(incoming));
        else
        {
            AddUsage(it->_usage_count, incoming._usage_count);
            if (it->_last_seen_build < incoming._last_seen_build)
                it->_last_seen_build = incoming._last_seen_build;
            if (std::tie(incoming._source_pso_key._high, incoming._source_pso_key._low) <
                std::tie(it->_source_pso_key._high, it->_source_pso_key._low))
                it->_source_pso_key = incoming._source_pso_key;
        }
        ++_stats._capture_count;
        _stats._unique_record_count = _recipes._records.size();
        return true;
    }

    PsoRecipeSet PsoRecipeCache::Snapshot() const
    {
        std::lock_guard lock(_mutex);
        PsoRecipeSet snapshot = _recipes;
        CanonicalizePsoRecipeSet(snapshot);
        return snapshot;
    }

    bool PsoRecipeCache::Flush()
    {
        {
            std::lock_guard lock(_mutex);
            if (!_initialized || !_writable)
                return true;
        }
        PsoRecipeSet snapshot = Snapshot();
        std::vector<std::uint8_t> data;
        std::string error;
        if (!SerializePsoRecipeSet(snapshot, data, &error))
        {
            std::lock_guard lock(_mutex);
            ++_stats._flush_failure_count;
            return false;
        }

        std::lock_guard flush_lock(_flush_mutex);
        std::error_code filesystem_error;
        std::filesystem::create_directories(_recipe_path.parent_path(), filesystem_error);
        if (filesystem_error)
        {
            std::lock_guard lock(_mutex);
            ++_stats._flush_failure_count;
            return false;
        }
        {
            std::ofstream output(_temp_path, std::ios::binary | std::ios::trunc);
            if (!output.is_open())
            {
                std::lock_guard lock(_mutex);
                ++_stats._flush_failure_count;
                return false;
            }
            output.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            output.flush();
            if (!output.good())
            {
                std::lock_guard lock(_mutex);
                ++_stats._flush_failure_count;
                return false;
            }
        }
        if (!MoveFileExW(_temp_path.c_str(), _recipe_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            std::lock_guard lock(_mutex);
            ++_stats._flush_failure_count;
            return false;
        }
        std::lock_guard lock(_mutex);
        ++_stats._flush_count;
        return true;
    }

    void PsoRecipeCache::Close()
    {
        {
            std::lock_guard lock(_mutex);
            if (!_initialized)
                return;
        }
        Flush();
        std::lock_guard lock(_mutex);
        _initialized = false;
    }

    PsoRecipeCacheStats PsoRecipeCache::GetStats() const
    {
        std::lock_guard lock(_mutex);
        return _stats;
    }
}
