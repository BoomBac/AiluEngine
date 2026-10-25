#include "Render/PsoRecipeArtifact.h"
#include <iostream>
#include <stdexcept>

using namespace Ailu::Render;

static void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static PsoRecipeArtifact MakeGraphicsRecipe()
{
    PsoRecipeArtifact recipe;
    recipe._logical_shader_uri = "shader://builtin/standard";
    recipe._shader_domain = "builtin";
    recipe._pass_or_kernel_name = "opaque";
    recipe._pass_or_kernel_index = 2;
    recipe._variant_identity = 0x1122334455667788ull;
    recipe._variant_keywords = {"USE_SKINNING", "USE_NORMAL_MAP"};
    recipe._artifact_fingerprint = {0x1234ull, 0x5678ull};
    recipe._artifact_content_revision = 9;
    recipe._state._canonical_bytes = {0x10, 0x20, 0x30, 0x40};
    recipe._source_pso_key = {0xabull, 0xcdull};
    recipe._usage_count = 7;
    recipe._last_seen_build = "build-42";
    return recipe;
}

int main()
{
    try
    {
        auto graphics = MakeGraphicsRecipe();
        auto duplicate = graphics;
        duplicate._variant_keywords = {"USE_NORMAL_MAP", "USE_SKINNING", "USE_SKINNING"};
        duplicate._source_pso_key = {0x01ull, 0x02ull};
        duplicate._usage_count = 5;
        duplicate._last_seen_build = "build-43";
        PsoRecipeArtifact compute;
        compute._pipeline_type = EPsoRecipePipelineType::kCompute;
        compute._logical_shader_uri = "shader://builtin/tonemap";
        compute._shader_domain = "builtin";
        compute._pass_or_kernel_name = "main";
        compute._variant_keywords = {"HDR"};
        compute._artifact_fingerprint = {0x99ull, 0xaaull};
        compute._state._canonical_bytes = {0x01, 0x02};
        PsoRecipeSet first{{compute, duplicate, graphics}};
        PsoRecipeSet second{{graphics, compute, duplicate}};
        std::vector<std::uint8_t> first_bytes;
        std::vector<std::uint8_t> second_bytes;
        std::string error;
        Require(SerializePsoRecipeSet(first, first_bytes, &error), error.c_str());
        Require(SerializePsoRecipeSet(second, second_bytes, &error), error.c_str());
        Require(first_bytes == second_bytes, "insertion order must not affect recipe bytes");
        Require(first_bytes.size() > 36u, "recipe must contain an explicit header and payload");
        Require(first_bytes[0] == 'P' && first_bytes[1] == 'S' && first_bytes[2] == 'O' && first_bytes[3] == 'R',
                "recipe magic");
        Require(HashPsoBytes(first_bytes) == PsoKey{0x4007d557a0e1fc27ull, 0x46b513d8cbec8659ull},
                "recipe golden serialization");

        PsoRecipeSet decoded;
        Require(DeserializePsoRecipeSet(first_bytes, decoded, &error), error.c_str());
        Require(decoded._records.size() == 2u, "duplicate recipe identity must merge");
        Require(decoded._records[0]._usage_count == 12u, "duplicate usage counts must merge");
        Require(decoded._records[0]._variant_keywords.size() == 2u, "variant keywords must canonicalize");
        std::vector<std::uint8_t> roundtrip_bytes;
        Require(SerializePsoRecipeSet(decoded, roundtrip_bytes, &error), error.c_str());
        Require(roundtrip_bytes == first_bytes, "roundtrip bytes must remain canonical");

        auto corrupted = first_bytes;
        corrupted.back() ^= 1u;
        Require(!DeserializePsoRecipeSet(corrupted, decoded, &error), "checksum corruption must be rejected");
        Require(!DeserializePsoRecipeSet(std::span<const std::uint8_t>(first_bytes.data(), first_bytes.size() - 1u),
                                         decoded, &error),
                "truncated recipe must be rejected");
        auto bad_version = first_bytes;
        bad_version[4] = 2u;
        Require(!DeserializePsoRecipeSet(bad_version, decoded, &error), "schema mismatch must be rejected");
        std::cout << "PsoRecipeSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "PsoRecipeSmoke FAIL: " << exception.what() << '\n';
        return 1;
    }
}
