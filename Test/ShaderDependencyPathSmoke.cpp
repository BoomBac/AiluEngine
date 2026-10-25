#include "Framework/Common/FileManager.h"
#include "Framework/Common/Path.h"
#include "Render/ShaderArtifactCache.h"
#include "Render/ShaderDependencyPath.h"
#include "Render/ShaderDependencyRegistry.h"

#include <chrono>
#include <filesystem>
#include <iostream>

namespace
{
    int s_failures = 0;

    void Expect(bool condition, const char *case_id, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << case_id << ": " << message << '\n';
            ++s_failures;
        }
    }
}

int main()
{
    namespace fs = std::filesystem;
    using namespace Ailu;

    const auto unique_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const Path fixture_root = fs::temp_directory_path() /
                              (L"AiluEngine_ShaderDependency_中文_😀_" + std::to_wstring(unique_id));
    const Path source_path = fixture_root / L"主着色器.hlsl";
    const Path include_path = fixture_root / L"包含目录" / L"共享.hlsli";
    FileManager::CreateDirectory(include_path.parent_path());

    const String source_text = "#include \"包含目录/共享.hlsli\"\n";
    const String include_text = "#define TEST_VALUE 1\n";
    Expect(FileManager::WriteFile(source_path, false, source_text) &&
               FileManager::WriteFile(include_path, false, include_text),
           "IMP-03", "Unicode shader dependency fixture can be written through native Path");

    const WString formatted_source = PathUtils::FormatFilePath(source_path.wstring());
    const WString formatted_include = PathUtils::FormatFilePath(include_path.wstring());
    const WString native_source_key = Render::NormalizeShaderDependencyPath(source_path);
    const WString wide_source_key = Render::NormalizeShaderDependencyPath(formatted_source);
    const WString native_include_key = Render::NormalizeShaderDependencyPath(include_path);
    const WString wide_include_key = Render::NormalizeShaderDependencyPath(formatted_include);
    Expect(native_source_key == wide_source_key && native_include_key == wide_include_key,
           "IMP-03", "native Path and legacy wide adapter produce the same dependency key");

    auto &fingerprints = Render::ShaderFileFingerprintCache::Get();
    fingerprints.Clear();
    const auto &source_fingerprint = fingerprints.GetFingerprint(formatted_source);
    const auto &include_fingerprint = fingerprints.GetFingerprint(formatted_include);
    Expect(source_fingerprint._exists && include_fingerprint._exists,
           "IMP-04", "Unicode shader files have valid fingerprints");
    Expect(fingerprints.GetContentHash(formatted_source) != 0u && fingerprints.GetContentHash(formatted_include) != 0u,
           "IMP-04", "Unicode shader dependency content hashes are readable");

    constexpr u64 kArtifactKey = 0x1234u;
    auto &registry = Render::ShaderDependencyRegistry::Get();
    registry.Unregister(kArtifactKey);
    registry.Register(kArtifactKey, {
        Render::ShaderArtifactDependency{formatted_source},
        Render::ShaderArtifactDependency{formatted_include},
    });
    const auto source_artifacts = registry.FindAffectedArtifacts(formatted_source);
    const auto include_artifacts = registry.FindAffectedArtifacts(formatted_include);
    Expect(source_artifacts.size() == 1u && source_artifacts.front() == kArtifactKey,
           "IMP-03", "root shader change finds the registered artifact");
    Expect(include_artifacts.size() == 1u && include_artifacts.front() == kArtifactKey,
           "IMP-03", "Unicode include change finds the registered artifact");
    registry.Unregister(kArtifactKey);
    fingerprints.Clear();

    FileManager::DeleteDirectory(fixture_root);
    Expect(!fs::exists(fixture_root), "IMP-03", "isolated shader dependency fixture is removed");

    if (s_failures == 0)
    {
        std::cerr << "ShaderDependencyPathSmoke: PASS\n";
        return 0;
    }

    std::cerr << "ShaderDependencyPathSmoke: " << s_failures << " failure(s)\n";
    return 1;
}
