#pragma once

#include "Framework/Platform/Api.h"
#include "Render/PsoKey.h"
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Ailu::Render
{
    inline constexpr std::size_t kPsoRecipeMaxFileBytes = 64u * 1024u * 1024u;
    inline constexpr std::uint32_t kPsoRecipeSchemaVersion = 1;
    inline constexpr std::uint32_t kPsoRecipeStateSchemaVersion = 1;
    inline constexpr std::uint32_t kPsoRecipeBackendDx12 = 1;

    enum class EPsoRecipePipelineType : std::uint8_t
    {
        kGraphics = 1,
        kCompute = 2,
    };

    struct PsoRecipeState
    {
        std::uint32_t _schema_version = kPsoRecipeStateSchemaVersion;
        std::uint32_t _backend = kPsoRecipeBackendDx12;
        std::vector<std::uint8_t> _canonical_bytes;
        bool operator==(const PsoRecipeState &) const = default;
    };

    // A portable reference to an existing Shader Artifact. The Artifact payload itself is not copied here.
    struct PsoRecipeArtifact
    {
        EPsoRecipePipelineType _pipeline_type = EPsoRecipePipelineType::kGraphics;
        std::string _logical_shader_uri;
        std::string _shader_domain;
        std::string _pass_or_kernel_name;
        std::uint32_t _pass_or_kernel_index = 0;
        std::uint64_t _variant_identity = 0;
        std::vector<std::string> _variant_keywords;
        PsoKey _artifact_fingerprint;
        std::uint64_t _artifact_content_revision = 0;
        PsoRecipeState _state;
        PsoKey _source_pso_key;
        std::uint64_t _usage_count = 0;
        std::string _last_seen_build;
        bool operator==(const PsoRecipeArtifact &) const = default;
    };

    struct PsoRecipeSet
    {
        std::vector<PsoRecipeArtifact> _records;
        bool operator==(const PsoRecipeSet &) const = default;
    };

    // Normalizes keyword and record order, and merges records with the same logical/state/artifact identity.
    AILU_API bool CanonicalizePsoRecipeSet(PsoRecipeSet &recipes, std::string *error = nullptr);
    AILU_API bool SerializePsoRecipeSet(const PsoRecipeSet &recipes, std::vector<std::uint8_t> &data,
                                        std::string *error = nullptr);
    AILU_API bool DeserializePsoRecipeSet(std::span<const std::uint8_t> data, PsoRecipeSet &recipes,
                                          std::string *error = nullptr);
}
