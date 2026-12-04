#include "Render/PsoRecipeCache.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu::Render;

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static PsoRecipeArtifact MakeRecipe()
{
    PsoRecipeArtifact recipe;
    recipe._logical_shader_uri = "engine://Shaders/hlsl/standard.alasset";
    recipe._shader_domain = "engine";
    recipe._pass_or_kernel_name = "opaque";
    recipe._pass_or_kernel_index = 1u;
    recipe._variant_identity = 7u;
    recipe._variant_keywords = {"USE_NORMAL_MAP"};
    recipe._artifact_fingerprint = {0x12u, 0x34u};
    recipe._artifact_content_revision = 9u;
    recipe._state._canonical_bytes = {1u, 2u, 3u};
    recipe._source_pso_key = {0x56u, 0x78u};
    return recipe;
}

int main(int argc, char **argv)
{
    try
    {
        if ((argc == 3 || argc == 4) && std::string(argv[1]) == "--inspect")
        {
            const std::filesystem::path recipe_path = argv[2];
            PsoRecipeCache cache;
            Require(cache.Initialize(recipe_path.parent_path()), "inspect initialize");
            const auto snapshot = cache.Snapshot();
            const auto graphics_count = std::count_if(snapshot._records.begin(), snapshot._records.end(),
                                                      [](const auto &record)
                                                      {
                                                          return record._pipeline_type == EPsoRecipePipelineType::kGraphics;
                                                      });
            const auto compute_count = std::count_if(snapshot._records.begin(), snapshot._records.end(),
                                                     [](const auto &record)
                                                     {
                                                         return record._pipeline_type == EPsoRecipePipelineType::kCompute;
                                                     });
            std::cout << "PsoRecipeCacheSmoke INSPECT records=" << snapshot._records.size()
                      << " graphics=" << graphics_count << " compute=" << compute_count << '\n';
            Require(graphics_count > 0u && compute_count > 0u, "runtime capture must contain Graphics and Compute records");
            for (const auto &record : snapshot._records)
                Require(record._logical_shader_uri.find("://") != std::string::npos, "recipe URI must be logical");
            if (argc == 4)
            {
                const std::string expected_uri = argv[3];
                const bool matched = std::any_of(snapshot._records.begin(), snapshot._records.end(), [&](const auto &record)
                {
                    return record._logical_shader_uri == expected_uri;
                });
                Require(matched, "runtime capture must contain the exact expected logical shader URI");
                std::cout << "PsoRecipeCacheSmoke INSPECT URI hit=" << expected_uri << '\n';
            }
            std::cout << "PsoRecipeCacheSmoke INSPECT PASS\n";
            return 0;
        }
        if (argc == 4 && std::string(argv[1]) == "--mutate-artifact")
        {
            const std::filesystem::path input_path = argv[2];
            const std::filesystem::path output_path = argv[3];
            PsoRecipeCache cache;
            Require(cache.Initialize(input_path.parent_path()), "mutate initialize");
            auto recipes = cache.Snapshot();
            std::uint32_t compute_count = 0u;
            for (auto &record : recipes._records)
            {
                if (record._pipeline_type != EPsoRecipePipelineType::kCompute)
                    continue;
                record._artifact_fingerprint._low ^= 1u;
                ++compute_count;
            }
            Require(compute_count != 0u, "compute recipe required");
            Require(CanonicalizePsoRecipeSet(recipes), "mutate canonicalize");
            std::vector<std::uint8_t> bytes;
            std::string error;
            Require(SerializePsoRecipeSet(recipes, bytes, &error), error.c_str());
            std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            Require(output.good(), "mutate write");
            std::cout << "PsoRecipeCacheSmoke MUTATE_ARTIFACT PASS compute=" << compute_count << '\n';
            return 0;
        }
        if (argc == 5 && std::string(argv[1]) == "--inflate-native")
        {
            const std::filesystem::path input_path = argv[2];
            const std::filesystem::path output_path = argv[3];
            const auto target_count = static_cast<std::uint32_t>(std::stoul(argv[4]));
            Require(target_count >= 1000u && target_count <= 1200u, "native fixture supports 1000..1200 states");
            PsoRecipeCache cache;
            Require(cache.Initialize(input_path.parent_path()), "native fixture initialize");
            const auto captured = cache.Snapshot();
            const auto source = std::find_if(captured._records.begin(), captured._records.end(), [](const auto &record)
            {
                GraphicsPsoKeyDesc desc;
                return record._pipeline_type == EPsoRecipePipelineType::kGraphics &&
                    record._logical_shader_uri.ends_with("bloom.alasset") && record._pass_or_kernel_name == "Composite" &&
                    DeserializeCanonicalGraphicsPsoKeyDesc(record._state._canonical_bytes, desc) &&
                    desc._render_target_count == 1u &&
                    (desc._render_target_formats[0] == 10u || desc._render_target_formats[0] == 28u);
            });
            Require(source != captured._records.end(), "native fixture requires captured single-target Bloom Composite");
            PsoRecipeSet recipes;
            for (std::uint32_t index = 0; index < target_count; ++index)
            {
                auto record = *source;
                GraphicsPsoKeyDesc desc;
                Require(DeserializeCanonicalGraphicsPsoKeyDesc(record._state._canonical_bytes, desc), "native state decode");
                desc._blend[0]._blend_enable = true;
                desc._blend[0]._source_blend = 1u + index % 10u;
                desc._blend[0]._destination_blend = 1u + (index / 10u) % 10u;
                desc._rasterizer._cull_mode = 1u + (index / 100u) % 3u;
                desc._rasterizer._fill_mode = 2u + (index / 300u) % 2u;
                desc._depth_stencil._depth_enable = true;
                desc._depth_stencil._depth_write_mask = (index / 600u) % 2u;
                desc._depth_stencil._depth_function = 2u;
                desc._depth_stencil_format = 40u;
                record._state._canonical_bytes = SerializeCanonicalGraphicsPsoKeyDesc(desc);
                record._source_pso_key = ConstructPsoKey(desc);
                record._usage_count = 100000u - index;
                recipes._records.emplace_back(std::move(record));
            }
            std::vector<std::uint8_t> bytes;
            std::string error;
            Require(SerializePsoRecipeSet(recipes, bytes, &error), error.c_str());
            std::filesystem::create_directories(output_path.parent_path());
            std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            Require(output.good(), "native fixture write");
            std::cout << "PsoRecipeCacheSmoke INFLATE_NATIVE PASS records=" << recipes._records.size() << '\n';
            return 0;
        }
        if (argc == 5 && std::string(argv[1]) == "--inflate")
        {
            const std::filesystem::path input_path = argv[2];
            const std::filesystem::path output_path = argv[3];
            const auto target_count = static_cast<std::size_t>(std::stoul(argv[4]));
            PsoRecipeCache cache;
            Require(cache.Initialize(input_path.parent_path()), "inflate initialize");
            auto recipes = cache.Snapshot();
            Require(!recipes._records.empty(), "inflate requires a source recipe");
            Require(target_count >= recipes._records.size(), "inflate target must not shrink the source");
            const auto template_record = recipes._records.front();
            while (recipes._records.size() < target_count)
            {
                auto extra = template_record;
                const auto index = static_cast<std::uint32_t>(recipes._records.size());
                extra._pass_or_kernel_name = "budget_extra_" + std::to_string(index);
                extra._pass_or_kernel_index = index;
                extra._variant_identity += index;
                extra._artifact_fingerprint._low ^= index + 1u;
                extra._artifact_content_revision += index;
                extra._state._canonical_bytes.push_back(static_cast<std::uint8_t>(index));
                extra._usage_count = 0u;
                recipes._records.emplace_back(std::move(extra));
            }
            Require(CanonicalizePsoRecipeSet(recipes), "inflate canonicalize");
            std::vector<std::uint8_t> bytes;
            std::string error;
            Require(SerializePsoRecipeSet(recipes, bytes, &error), error.c_str());
            std::filesystem::create_directories(output_path.parent_path());
            std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            Require(output.good(), "inflate write");
            std::cout << "PsoRecipeCacheSmoke INFLATE PASS records=" << recipes._records.size() << '\n';
            return 0;
        }
        Require(argc == 2, "Usage: PsoRecipeCacheSmoke <library-root>");
        const std::filesystem::path root = std::filesystem::path(argv[1]) / "run";
        std::filesystem::create_directories(root);
        std::filesystem::remove(root / "recipes.bin");
        std::filesystem::remove(root / "recipes.bin.tmp");
        auto recipe = MakeRecipe();
        PsoRecipeCache cache;
        Require(cache.Initialize(root), "cache initialize");
        Require(cache.Capture(recipe), "first capture");
        Require(cache.Capture(recipe), "second capture");
        Require(cache.Capture(recipe), "third capture");
        Require(cache.GetStats()._flush_count == 0u, "capture must not write each draw");
        Require(cache.Flush(), "atomic flush");
        Require(std::filesystem::exists(root / "recipes.bin"), "published recipe file");
        Require(!std::filesystem::exists(root / "recipes.bin.tmp"), "temporary file must be replaced");

        PsoRecipeCache restored;
        Require(restored.Initialize(root), "restore initialize");
        const auto restored_snapshot = restored.Snapshot();
        Require(restored_snapshot._records.size() == 1u, "duplicate records must merge");
        Require(restored_snapshot._records[0]._usage_count == 3u, "usage count must survive restart");
        PsoRecipeCache package_cache;
        Require(package_cache.Initialize(root, false), "read-only package cache initializes");
        Require(package_cache.Snapshot()._records.empty(), "package cache must wait for manifest validation");
        Require(package_cache.LoadValidated(root / "recipes.bin"), "validated package records load");
        Require(package_cache.Capture(recipe) && package_cache.Flush(), "package capture remains memory-only");
        Require(package_cache.GetStats()._flush_count == 0u, "package must not rewrite manifest-covered data");
        PsoRecipeCache package_reopen;
        Require(package_reopen.Initialize(root), "package payload remains readable");
        Require(package_reopen.Snapshot()._records[0]._usage_count == 3u, "package payload bytes remain unchanged");

        {
            std::ofstream interrupted(root / "recipes.bin.tmp", std::ios::binary | std::ios::trunc);
            interrupted << "interrupted";
        }
        PsoRecipeCache interrupted_restore;
        Require(interrupted_restore.Initialize(root), "temporary file must not block load");
        Require(interrupted_restore.Snapshot()._records.size() == 1u, "previous file must survive temporary file");

        std::ifstream input(root / "recipes.bin", std::ios::binary | std::ios::ate);
        const auto file_size = static_cast<std::size_t>(input.tellg());
        std::vector<std::uint8_t> corrupted(file_size);
        input.seekg(0, std::ios::beg);
        input.read(reinterpret_cast<char *>(corrupted.data()), static_cast<std::streamsize>(corrupted.size()));
        input.close();
        corrupted.back() ^= 1u;
        std::ofstream output(root / "recipes.bin", std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char *>(corrupted.data()), static_cast<std::streamsize>(corrupted.size()));
        output.close();
        PsoRecipeCache corrupt_restore;
        Require(corrupt_restore.Initialize(root), "corrupt cache must not block startup");
        Require(corrupt_restore.GetStats()._load_failure_count == 1u, "corrupt cache diagnostic");
        Require(corrupt_restore.Snapshot()._records.empty(), "corrupt cache must be skipped");
        std::cout << "PsoRecipeCacheSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "PsoRecipeCacheSmoke FAIL: " << exception.what() << '\n';
        return 1;
    }
}
