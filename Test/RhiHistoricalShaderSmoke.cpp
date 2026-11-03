#include "Render/ShaderArtifact.h"
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;

template<typename artifact_t>
static bool CheckArtifact(const Vector<u8> &bytes)
{
    artifact_t artifact;
    if (!ShaderArtifactSerializer::Deserialize(bytes, artifact)) return false;
    Vector<u8> roundtrip;
    if (!ShaderArtifactSerializer::Serialize(artifact, roundtrip) || roundtrip != bytes)
        throw std::runtime_error("Historical shader metadata, bytecode and dependencies did not roundtrip byte exactly");
    return true;
}

int main(int argc, char **argv)
{
    try
    {
        if (argc != 3) throw std::invalid_argument("RhiHistoricalShaderSmoke <original-cache-root> <output.csv>");
        std::ofstream csv(argv[2]);
        csv << "source,bytes,type,result\n";
        u32 count = 0;
        u32 invalidated = 0;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(argv[1]))
        {
            if (!entry.is_regular_file() || entry.path().extension() != ".ashader") continue;
            std::ifstream input(entry.path(), std::ios::binary);
            if (!input) throw std::runtime_error("Historical shader input is unreadable");
            const Vector<u8> bytes(std::istreambuf_iterator<char>(input), {});
            if (bytes.size() < 9u) throw std::runtime_error("Historical shader header is truncated");
            u32 magic = 0, version = 0;
            std::memcpy(&magic, bytes.data(), sizeof(magic));
            std::memcpy(&version, bytes.data() + sizeof(magic), sizeof(version));
            if (magic != ShaderArtifactHeader::kMagic) throw std::runtime_error("Historical shader magic is invalid");
            if (version != ShaderArtifactHeader::kVersion)
            {
                EShaderArtifactInvalidReason reason = EShaderArtifactInvalidReason::kNone;
                GraphicsShaderVariantArtifact artifact;
                const bool loaded = ShaderArtifactSerializer::Deserialize(bytes, artifact, &reason);
                const bool rejected = !loaded && reason == EShaderArtifactInvalidReason::kArtifactVersionChanged;
                csv << entry.path().string() << ',' << bytes.size() << ',' << static_cast<u32>(bytes[8]) << ','
                    << (rejected ? "EXPECTED_VERSION_INVALIDATION" : "FAIL") << '\n' << std::flush;
                if (!rejected) throw std::runtime_error("Obsolete historical shader must explicitly invalidate before payload parsing");
                ++count;
                ++invalidated;
                continue;
            }
            const bool graphics = CheckArtifact<GraphicsShaderVariantArtifact>(bytes);
            const bool compute = CheckArtifact<ComputeShaderVariantArtifact>(bytes);
            const bool ray_tracing = CheckArtifact<RayTracingShaderVariantArtifact>(bytes);
            const bool passed = static_cast<u32>(graphics) + compute + ray_tracing == 1u;
            csv << entry.path().string() << ',' << bytes.size() << ',' << (graphics ? "graphics" : compute ? "compute" : "raytracing")
                << ',' << (passed ? "PASS" : "FAIL") << '\n' << std::flush;
            if (!passed) throw std::runtime_error("Historical shader must decode as exactly its original artifact kind");
            ++count;
        }
        if (count == 0 || !csv.good()) throw std::runtime_error("Historical shader coverage and output evidence are required");
        std::cout << "RhiHistoricalShaderSmoke PASS original_artifacts=" << count << " exact_roundtrips=" << count - invalidated
            << " expected_version_invalidations=" << invalidated << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "RhiHistoricalShaderSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
