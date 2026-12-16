#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include <set>
#include "BuildPipeline/ShaderCook.h"
#include "BuildPipeline/BuildPipeline.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Path.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/D3DShaderCompiler.h"
#include "Render/ShaderArtifactCache.h"
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <Windows.h>

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;

        bool WriteBytes(const fs::path &path, const void *bytes, size_t size)
        {
            fs::create_directories(path.parent_path());
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            return output.write(static_cast<const char *>(bytes), size).good();
        }

        String ReadText(const fs::path &path)
        {
            std::ifstream input(path, std::ios::binary);
            if (!input) throw std::runtime_error("shader input unreadable: " + path.string());
            return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        }

        void CookRayLibrary(const fs::path &source, const String &metadata, Vector<Render::CookedShaderVariant> &cooked,
                            const Vector<WString> &include_search_paths)
        {
            Vector<std::set<String>> groups;
            std::istringstream lines(metadata);
            String line;
            for (; std::getline(lines, line);)
            {
                if (!line.starts_with("#pragma multi_compile ")) continue;
                std::istringstream words(line);
                String word;
                words >> word >> word;
                auto &group = groups.emplace_back();
                while (words >> word) group.insert(word);
            }
            Render::ShaderVariantMgr manager;
            manager.BuildIndex(groups);
            Vector<std::set<String>> permutations(1);
            for (const auto &group : groups)
            {
                Vector<std::set<String>> next;
                for (const auto &keywords : permutations)
                    for (const auto &keyword : group)
                    {
                        auto selected = keywords;
                        if (keyword != "_") selected.insert(keyword);
                        next.push_back(std::move(selected));
                    }
                permutations = std::move(next);
            }
            for (const auto &keywords : permutations)
            {
                RHI::DX12::D3DShaderCompileDesc desc;
                desc._filename = source;
                desc._include_search_paths = include_search_paths;
                desc._target = Render::RenderConstants::kLibModel_6_3;
                desc._compile_mode = Render::EShaderCompileMode::kRelease;
                for (const auto &keyword : keywords) desc._keywords.push_back({keyword.c_str(), "1"});
                Render::CookedShaderVariant variant;
                variant._key._type = Render::EShaderArtifactType::kRayTracing;
                variant._key._source_path = ToChar(source.wstring());
                variant._key._backend = "dx12";
                variant._key._variant_hash = manager.GetVariantHash(keywords);
                Vector<Render::ShaderMacro> macros;
                for (const auto &keyword : keywords) macros.push_back({keyword, "1"});
                macros.push_back({"SHADER_DXC", "1"});
                macros.push_back({"AL_SHADER_INTEROP_CBUFFER_AS_STRUCT", "1"});
                wchar_t compiler_path[32768]{};
                GetModuleFileNameW(GetModuleHandleW(L"dxcompiler.dll"), compiler_path, 32768);
                macros.push_back({"AILU_DXC_CONTENT_HASH", std::to_string(Render::ShaderFileFingerprintCache::Get().GetContentHash(compiler_path))});
                variant._key._compile_config_hash = Render::HashCompileConfig("dx12", desc._target, desc._compile_mode, macros);
                Render::RayTracingShaderVariantArtifact artifact;
                auto &cache = Render::ShaderArtifactCache::Get();
                if (!cache.Load(variant._key, artifact))
                {
                    RHI::DX12::D3DShaderCompileOutput output;
                    if (!RHI::DX12::CompileDxcStage(desc, output) || !output._byte_code || !output._reflection_blob)
                        throw std::runtime_error("DXR library compilation failed: " + source.string());
                    artifact._header._type = Render::EShaderArtifactType::kRayTracing;
                    const auto *bytes = static_cast<const u8 *>(output._byte_code->GetBufferPointer());
                    artifact._library._byte_code.assign(bytes, bytes + output._byte_code->GetBufferSize());
                    bytes = static_cast<const u8 *>(output._reflection_blob->GetBufferPointer());
                    artifact._reflection_blob.assign(bytes, bytes + output._reflection_blob->GetBufferSize());
                    auto dependencies = output._include_files;
                    dependencies.insert(source.wstring());
                    for (const auto &dependency : dependencies)
                    {
                        const auto &fingerprint = Render::ShaderFileFingerprintCache::Get().GetFingerprint(dependency);
                        artifact._dependencies.push_back({dependency, fingerprint._file_size, fingerprint._last_write_time,
                            Render::ShaderFileFingerprintCache::Get().GetContentHash(dependency)});
                    }
                    if (!cache.Store(variant._key, artifact)) throw std::runtime_error("DXR cache write failed");
                    ++cache.Stats()._compiled_variant_count;
                }
                for (const auto &dependency : artifact._dependencies)
                    variant._key._compile_config_hash = (variant._key._compile_config_hash ^ dependency._content_hash) * 1099511628211ull;
                artifact._dependencies.clear();
                artifact._header._dependency_count = 0;
                artifact._header._source_fingerprint = 0;
                if (!Render::ShaderArtifactSerializer::Serialize(artifact, variant._bytes)) throw std::runtime_error("DXR serialization failed");
                cooked.push_back(std::move(variant));
            }
        }

        String ExtractMetadata(const String &source)
        {
            String metadata = "//ailu shader metadata v1\n";
            std::istringstream input(source);
            String line;
            bool active = false;
            while (std::getline(input, line))
            {
                line = StringUtils::Trim(line);
                if (line == "//info begin") active = true;
                if (active || line.starts_with("#pragma kernel") || line.starts_with("#pragma multi_compile"))
                    metadata += line + "\n";
                if (line == "//info end") active = false;
            }
            return metadata;
        }
    }

    bool CookPackageShaders(const WString &engine_root, const WString &project_root, const BuildGraphResult &graph,
                            const WString &output_root, Vector<PackageShaderRecord> &shaders, String &error, IBuildReporter *reporter, const String &build_id)
    {
        // The existing shader artifact cache path remains scoped to this synchronous build operation.
        struct CacheRestore
        {
            WString _cache = Application::GetAppCachePath();
            ~CacheRestore() { Application::SetAppCachePath(_cache); }
        } restore;
        const auto include_search_paths = RHI::DX12::GetEngineShaderIncludePaths(Path(engine_root));
        Application::SetAppCachePath((fs::path(output_root).parent_path().parent_path() / L"ShaderCache").wstring());
        try
        {
            Render::ShaderFileFingerprintCache::Get().Clear();
            std::map<String, fs::path> inputs;
            std::set<String> ray_inputs;
            const fs::path builtin_root = fs::path(engine_root) / L"Shaders";
            if (fs::is_directory(builtin_root))
                for (const auto &entry : fs::recursive_directory_iterator(builtin_root))
                {
                    if (!entry.is_regular_file() || entry.path().extension() != L".hlsl") continue;
                    const String source = ReadText(entry.path());
                    if (source.find("//info begin") == String::npos && source.find("#pragma kernel") == String::npos && source.find("[shader(") == String::npos) continue;
                    inputs.emplace("engine://" + entry.path().lexically_relative(engine_root).generic_string(), entry.path());
                }
            for (const auto &node : graph._nodes)
            {
                if (!node._package_required || (!node._type.ends_with("::Shader") && !node._type.ends_with("::ComputeShader") &&
                    !node._type.ends_with("::RayTracingShader"))) continue;
                const fs::path root = fs::absolute(node._domain == EAssetDomain::kEngine ? engine_root : project_root).lexically_normal();
                const String uri = ToChar(node._logical_path);
                const fs::path document = root / ToWChar(uri.substr(uri.find("://") + 3));
                for (const auto &input : node._build_inputs)
                {
                    fs::path source_root = root;
                    String source_scheme = node._domain == EAssetDomain::kEngine ? "engine://" : "project://";
                    const String input_text = PathUtils::ToUtf8(fs::path(input));
                    fs::path source;
                    if (input_text.find("://") != String::npos)
                    {
                        String source_uri;
                        if (!AssetStorage::NormalizeUri(input_text, source_uri) ||
                            (!source_uri.starts_with("engine://") && !source_uri.starts_with("project://")))
                            throw std::runtime_error("invalid shader input URI");
                        source_scheme = source_uri.starts_with("engine://") ? "engine://" : "project://";
                        const String source_relative = source_uri.substr(source_scheme.size());
                        source_root = fs::absolute(source_scheme == "engine://" ? engine_root : project_root).lexically_normal();
                        source = source_root / PathUtils::FromUtf8(source_relative);
                    }
                    else
                    {
                        source = (document.parent_path() / input).lexically_normal();
                        if (!fs::is_regular_file(source))
                            source = root / input;
                    }
                    source = source.lexically_normal();
                    String relative = PathUtils::ToUtf8(source.lexically_relative(source_root));
                    std::replace(relative.begin(), relative.end(), '\\', '/');
                    // Physical resolution only validates containment; logical shader keys retain the source alias used by runtime lookup.
                    const fs::path physical_source = fs::weakly_canonical(source);
                    const fs::path physical_root = fs::weakly_canonical(source_root);
                    String physical_relative = PathUtils::ToUtf8(physical_source.lexically_relative(physical_root));
                    std::replace(physical_relative.begin(), physical_relative.end(), '\\', '/');
                    if (!PackageManifestReader::IsSafeDataPath(relative) || !PackageManifestReader::IsSafeDataPath(physical_relative))
                        throw std::runtime_error("shader input escapes root");
                    const String logical_source = source_scheme + relative;
                    inputs.emplace(logical_source, source);
                    if (node._type.ends_with("::RayTracingShader"))
                        ray_inputs.insert(logical_source);
                }
            }
            wchar_t compiler_path[32768]{};
            GetModuleFileNameW(GetModuleHandleW(L"dxcompiler.dll"), compiler_path, 32768);
            const String compiler_hash = PackageManifestReader::HashFile(compiler_path);
            if (compiler_hash.empty()) throw std::runtime_error("cannot fingerprint loaded DXC compiler");
            shaders.clear();
            for (const auto &[logical_path, source_path] : inputs)
            {
                error = logical_path;
                if (reporter != nullptr)
                {
                    if (reporter->IsCancellationRequested()) throw std::runtime_error("shader cook canceled");
                    reporter->OnProgress(BuildProgressEvent{build_id, "Cook", shaders.size(), inputs.size(), {}, "Cooking shader " + logical_path});
                }
                const String source_text = ReadText(source_path);
                const String metadata = ExtractMetadata(source_text);
                const bool is_library = ray_inputs.contains(logical_path) ||
                    (metadata.find("//info begin") == String::npos && metadata.find("#pragma kernel") == String::npos && source_text.find("[shader(") != String::npos);
                // Bound authored permutations before the existing parser enumerates them.
                size_t variant_bound = 1;
                std::istringstream metadata_stream(metadata);
                String line;
                while (std::getline(metadata_stream, line))
                {
                    if (line == "//pass begin::" || line.starts_with("#pragma kernel")) variant_bound = 1;
                    const auto multi = line.find("multi_compile");
                    if (multi == String::npos) continue;
                    std::istringstream words(line.substr(multi + 13));
                    String word;
                    size_t count = 0;
                    while (words >> word) ++count;
                    if (!is_library && line.starts_with("#pragma") && count > 0) --count;
                    variant_bound *= std::max(size_t(1), count);
                    if (variant_bound > 256) throw std::runtime_error("shader exceeds 256 authored variants per pass/kernel: " + logical_path);
                }
                Vector<Render::CookedShaderVariant> cooked;
                if (metadata.find("//info begin") != String::npos)
                {
                    RHI::DX12::D3DShader shader(source_path.wstring(), &cooked, include_search_paths);
                }
                else if (metadata.find("#pragma kernel") != String::npos)
                {
                    RHI::DX12::D3DComputeShader shader(source_path.wstring(), &cooked, false, include_search_paths);
                }
                else if (!is_library)
                    throw std::runtime_error("unsupported shader metadata, explicit cook support required: " + logical_path);
                if (is_library)
                {
                    CookRayLibrary(source_path, metadata, cooked, include_search_paths);
                }
                if (cooked.empty()) throw std::runtime_error("no compiled variants: " + logical_path);
                PackageShaderRecord record;
                record._logical_path = logical_path;
                const Vector<u8> metadata_bytes(metadata.begin(), metadata.end());
                const u64 metadata_hash = Render::HashArtifactBytes(metadata_bytes);
                String packaged_metadata = metadata;
                for (auto &variant : cooked)
                {
                    auto &key = variant._key;
                    key._source_path = logical_path;
                    const Vector<u8> compiler_bytes(compiler_hash.begin(), compiler_hash.end());
                    key._compile_config_hash ^= Render::HashArtifactBytes(compiler_bytes) ^ metadata_hash;
                    // Replace the source-path key in the existing serialized envelope; keep the existing serializer authoritative.
                    auto rekey = [&](auto &artifact)
                    {
                        if (!Render::ShaderArtifactSerializer::Deserialize(variant._bytes, artifact)) throw std::runtime_error("invalid cooked artifact");
                        artifact._header._artifact_key = key.Hash();
                        if (!Render::ShaderArtifactSerializer::Serialize(artifact, variant._bytes)) throw std::runtime_error("cannot rekey cooked artifact");
                    };
                    if (key._type == Render::EShaderArtifactType::kGraphics) { Render::GraphicsShaderVariantArtifact artifact; rekey(artifact); }
                    else if (key._type == Render::EShaderArtifactType::kCompute) { Render::ComputeShaderVariantArtifact artifact; rekey(artifact); }
                    else { Render::RayTracingShaderVariantArtifact artifact; rekey(artifact); }
                    const String payload = std::format("Shaders/Artifacts/{:016x}.ashader", key.Hash());
                    if (!WriteBytes(fs::path(output_root) / payload, variant._bytes.data(), variant._bytes.size())) return false;
                    PackageShaderVariant entry;
                    entry._name = key._pass_or_kernel_name;
                    entry._type = static_cast<u32>(key._type);
                    entry._index = key._pass_or_kernel_index;
                    entry._variant = key._variant_hash;
                    entry._artifact_key = key.Hash();
                    entry._file = {payload, "shader_artifact", 0, {}};
                    entry._file._hash = PackageManifestReader::HashFile((fs::path(output_root) / payload).wstring(), &entry._file._size);
                    packaged_metadata += std::format("//cooked_variant {}:{}:{}:{}:{}\n", entry._type, entry._index, entry._name,
                        entry._variant, entry._artifact_key);
                    record._variants.push_back(std::move(entry));
                }
                const Vector<u8> packaged_metadata_bytes(packaged_metadata.begin(), packaged_metadata.end());
                const String metadata_path = std::format("Shaders/Metadata/{:016x}.ameta", Render::HashArtifactBytes(packaged_metadata_bytes));
                if (!WriteBytes(fs::path(output_root) / metadata_path, packaged_metadata.data(), packaged_metadata.size())) return false;
                record._metadata = {metadata_path, "shader_metadata", 0, {}};
                record._metadata._hash = PackageManifestReader::HashFile((fs::path(output_root) / metadata_path).wstring(), &record._metadata._size);
                shaders.push_back(std::move(record));
            }
            if (shaders.empty()) throw std::runtime_error("strict package has no declared shaders");
            error.clear();
            return true;
        }
        catch (const std::exception &exception)
        {
            error += ": " + String(exception.what());
            return false;
        }
    }
}
