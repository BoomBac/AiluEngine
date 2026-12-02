#include "pch.h"
#include "RHI/DX12/D3DStaticSamplers.h"
#include "RHI/Types/PipelineDesc.h"
//#include <atlcomcli.h>

#include "Framework/Common/Log.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Utils.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DPipelineCache.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/D3DShaderCompiler.h"
#include "RHI/DX12/D3DShaderReflectionUtils.h"
#include "RHI/DX12/D3DRootSignaturePool.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/ShaderArtifactCache.h"
#include "Render/ShaderDependencyPath.h"

#include <chrono>

#define SHADER_DXC 1

namespace Ailu::RHI::DX12
{
    namespace
    {
        Render::PsoCompileFuture<ComPtr<ID3D12PipelineState>> QueueComputePso(
            D3DContext &context, ComPtr<ID3DBlob> bytecode, ComPtr<ID3D12RootSignature> signature,
            Render::PsoKey key, WString source, String kernel, ShaderVariantHash variant,
            const Render::ShaderReflectionResourceMap &bindings)
        {
            const auto content = Render::HashPsoBytes({static_cast<const u8 *>(bytecode->GetBufferPointer()), bytecode->GetBufferSize()});
            ComputePipelineDesc pipeline;
            pipeline._shader = {EShaderStage::kCompute, content._low, content._high};
            pipeline._layout = Render::BuildResourceBindingLayout(bindings);
            if (const char *error = ValidatePipelineDesc(pipeline))
                throw std::invalid_argument(String("Invalid compute pipeline: ") + error);
            ComPtr<ID3D12Device> device = context.GetDevice();
            auto *cache = context.GetPipelineCache();
            const bool asynchronous = context.IsAsyncPsoCompilationEnabled();
            auto future = context.GetPsoCompiler().Submit(Render::EPsoCompileType::kCompute,
                [device, cache, bytecode, signature, key, source = std::move(source), kernel = std::move(kernel), variant]
            {
                const auto begin = std::chrono::steady_clock::now();
                //LOG_INFO(L"[PsoCompile] Compute begin shader={} kernel={} variant={}", source, ToWChar(kernel), variant);
                D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = signature.Get();
                desc.CS = {bytecode->GetBufferPointer(), bytecode->GetBufferSize()};
                ComPtr<ID3D12PipelineState> pso;
                const bool hit = cache != nullptr && cache->TryLoadCompute(key, desc, pso.GetAddressOf());
                const HRESULT result = hit ? S_OK : device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso));
                if (SUCCEEDED(result) && !hit && cache != nullptr) 
                    cache->StoreCompute(key, pso.Get());
                // LOG_INFO(L"[PsoCompile] Compute end shader={} kernel={} variant={} source={} ms={} hr={}",
                //          source, ToWChar(kernel), variant, hit ? L"driver_cache" : L"native",
                //          std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count(), static_cast<u32>(result));
                ThrowIfFailed(result);
                return pso;
            }, asynchronous);
            if (!asynchronous) future.Get();
            return future;
        }

        String ResolveComputeRecipeUri(const WString &source_path, Object *shader)
        {
            String logical_uri = ResourceMgr::Get().GetAssetPath(shader);
            if (!logical_uri.empty())
                return logical_uri;
            Path asset_path(source_path);
            for (const auto extension : {L".alasset", L".alcp"})
            {
                asset_path.replace_extension(extension);
                logical_uri = ResourceMgr::GetAssetUri(asset_path);
                if (!logical_uri.empty() && FileManager::Exist(ResourceMgr::GetResSysPath(logical_uri)))
                    return logical_uri;
            }
            return {};
        }

        Render::PsoKey HashComputeArtifactIdentity(std::span<const u8> root_signature,
                                                   std::span<const u8> bytecode,
                                                   const Vector3UInt &thread_group_size)
        {
            Vector<u8> artifact_identity;
            const auto append_u32 = [&artifact_identity](u32 value)
            {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    artifact_identity.emplace_back(static_cast<u8>(value >> shift));
            };
            append_u32(static_cast<u32>(root_signature.size()));
            artifact_identity.insert(artifact_identity.end(), root_signature.begin(), root_signature.end());
            append_u32(static_cast<u32>(bytecode.size()));
            artifact_identity.insert(artifact_identity.end(), bytecode.begin(), bytecode.end());
            append_u32(thread_group_size.x);
            append_u32(thread_group_size.y);
            append_u32(thread_group_size.z);
            return Render::HashPsoBytes(artifact_identity);
        }

        void CaptureComputeRecipe(const String &logical_uri, const String &kernel_name, u16 kernel_index,
                                  ShaderVariantHash variant_hash, const std::set<String> &keywords,
                                  const Vector<u8> &root_signature, const Vector<u8> &bytecode,
                                  const Vector3UInt &thread_group_size, const Render::PsoKey &source_key)
        {
            if (logical_uri.empty())
                return;
            Vector<u8> canonical_state;
            const auto append_u32 = [](Vector<u8> &bytes, u32 value)
            {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    bytes.emplace_back(static_cast<u8>(value >> shift));
            };
            append_u32(canonical_state, 0u);
            append_u32(canonical_state, static_cast<u32>(D3D12_PIPELINE_STATE_FLAG_NONE));
            append_u32(canonical_state, thread_group_size.x);
            append_u32(canonical_state, thread_group_size.y);
            append_u32(canonical_state, thread_group_size.z);

            Render::PsoRecipeArtifact recipe;
            recipe._pipeline_type = Render::EPsoRecipePipelineType::kCompute;
            recipe._logical_shader_uri = logical_uri;
            const auto scheme_end = logical_uri.find("://");
            recipe._shader_domain = scheme_end == String::npos ? "engine" : logical_uri.substr(0, scheme_end);
            recipe._pass_or_kernel_name = kernel_name;
            recipe._pass_or_kernel_index = kernel_index;
            recipe._variant_identity = variant_hash;
            for (const auto &keyword : keywords)
                recipe._variant_keywords.emplace_back(keyword);
            recipe._artifact_fingerprint = HashComputeArtifactIdentity(root_signature, bytecode, thread_group_size);
            recipe._artifact_content_revision = Render::HashArtifactBytes(bytecode);
            recipe._state._canonical_bytes = std::move(canonical_state);
            recipe._source_pso_key = source_key;
            recipe._usage_count = 1u;
            Render::GraphicsPipelineStateMgr::Get().CaptureComputeRecipe(recipe);
        }
    }

    static D3D12_PRIMITIVE_TOPOLOGY ConvertTopologyToType(D3D12_PRIMITIVE_TOPOLOGY_TYPE type)
    {
        switch (type)
        {
            case D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE:
                return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            case D3D12_PRIMITIVE_TOPOLOGY_TYPE::D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE:
                return D3D12_PRIMITIVE_TOPOLOGY::D3D10_PRIMITIVE_TOPOLOGY_LINELIST;
            default:
                return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }
        return D3D12_PRIMITIVE_TOPOLOGY::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }

    static EShaderDateType GetShaderDataType(DXGI_FORMAT dx_format)
    {
        switch (dx_format)
        {
            case DXGI_FORMAT_R32G32B32_FLOAT:
                return EShaderDateType::kFloat3;
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
                return EShaderDateType::kFloat4;
            case DXGI_FORMAT_R32G32_FLOAT:
                return EShaderDateType::kFloat2;
        }
        AL_ASSERT_MSG(false, "Unsupported DXGI_FORMAT to ShaderDataType!");
        //LOG_ERROR("Unsupported DXGI_FORMAT to ShaderDataType!");
        return EShaderDateType::kBool;
    }


    static ComPtr<ID3DBlob> CreateBlobFromBytes(const Vector<u8> &bytes)
    {
        if (bytes.empty())
            return nullptr;
        ComPtr<ID3DBlob> blob;
        if (FAILED(D3DCreateBlob(bytes.size(), blob.GetAddressOf())))
            return nullptr;
        std::memcpy(blob->GetBufferPointer(), bytes.data(), bytes.size());
        return blob;
    }

    static Vector<Render::ShaderMacro> ConvertShaderMacros(const Vector<D3D_SHADER_MACRO> &macros)
    {
        Vector<Render::ShaderMacro> result;
        for (const auto &macro : macros)
        {
            if (macro.Name == nullptr)
                continue;
            result.emplace_back(Render::ShaderMacro{macro.Name, macro.Definition == nullptr ? "1" : macro.Definition});
        }
        return result;
    }

    static Render::ShaderArtifactKey BuildShaderArtifactKey(Render::EShaderArtifactType type, const WString &source_path,
                                                             const String &pass_or_kernel_name, u16 index,
                                                             ShaderVariantHash variant_hash, const String &shader_model,
                                                             const Vector<D3D_SHADER_MACRO> &macros, Render::EShaderCompileMode compile_mode = Render::kRuntimeShaderCompileMode)
    {
        auto shader_macros = ConvertShaderMacros(macros);
        shader_macros.emplace_back(Render::ShaderMacro{"SHADER_DXC", "1"});
        // Root-signature ABI participates in the artifact key even when shader source is unchanged.
        shader_macros.emplace_back(Render::ShaderMacro{"AILU_SAMPLER_BINDING_VERSION", "1"});
        const WString packaged_shader_interop = PathUtils::ResolveRelPath(L"../ShaderInterop.h", PathUtils::Parent(source_path)).wstring();
        if (FileManager::Exist(packaged_shader_interop))
            shader_macros.emplace_back(Render::ShaderMacro{"AL_PACKAGE_SHADER_INTEROP", "1"});
        Render::ShaderArtifactKey key;
        key._type = type;
        key._source_path = ToChar(PathUtils::FormatFilePath(source_path));
        key._pass_or_kernel_name = pass_or_kernel_name;
        key._pass_or_kernel_index = index;
        key._variant_hash = variant_hash;
        key._backend = "dx12";
        key._shader_artifact_version = Render::kShaderArtifactVersion;
        key._shader_abi_version = Render::kShaderAbiVersion;
        key._compiler_version = Render::kDxcCompilerVersion;
        if (compile_mode == Render::EShaderCompileMode::kRelease)
        {
            wchar_t compiler_path[32768]{};
            if (GetModuleFileNameW(GetModuleHandleW(L"dxcompiler.dll"), compiler_path, 32768))
                shader_macros.push_back({"AILU_DXC_CONTENT_HASH", std::to_string(Render::ShaderFileFingerprintCache::Get().GetContentHash(compiler_path))});
        }
        key._compile_config_hash = Render::HashCompileConfig(key._backend, shader_model,
                                                              compile_mode,
                                                              shader_macros);
        return key;
    }

    template<typename Artifact>
    static bool ExportCookedArtifact(const Render::ShaderArtifactKey &key, Artifact artifact, Vector<Render::CookedShaderVariant> &cooked)
    {
        Render::CookedShaderVariant output;
        output._key = key;
        for (const auto &dependency : artifact._dependencies)
            output._key._compile_config_hash = (output._key._compile_config_hash ^ dependency._content_hash) * 1099511628211ull;
        artifact._header._artifact_key = output._key.Hash();
        artifact._dependencies.clear();
        artifact._header._dependency_count = 0;
        artifact._header._source_fingerprint = 0;
        for (auto &binding : artifact._bindings) binding._property_id = Render::kInvalidShaderPropertyId;
        std::sort(artifact._bindings.begin(), artifact._bindings.end(), [](const auto &left, const auto &right) { return left._name < right._name; });
        if (!Render::ShaderArtifactSerializer::Serialize(artifact, output._bytes)) return false;
        cooked.push_back(std::move(output));
        return true;
    }

    static Render::ShaderResourceBindingArtifact MakeBindingArtifact(const String &name,
                                                                       const ShaderBindResourceInfo &info)
    {
        Render::ShaderResourceBindingArtifact binding;
        binding._name = name;
        binding._property_id = info._property_id;
        binding._resource_type = static_cast<u32>(info._res_type);
        binding._bind_slot = info._bind_slot;
        binding._register_space = info._register_space;
        binding._descriptor_count = info._descriptor_count;
        binding._push_constant_size = info._push_constant_size;
        binding._stage_flags = info._stage_flags;
        binding._bind_flag = info._bind_flag;
        binding._array_size = info._array_size;
        binding._constant_buffer_size = info._cbuf_size;
        if (info._res_type & EBindResDescType::kCBufferAttribute)
        {
            binding._buffer_offset = ShaderBindResourceInfo::GetVariableOffset(info);
            binding._buffer_size = ShaderBindResourceInfo::GetVariableSize(info);
            binding._root_constant_buffer_name = info._p_root_cbuf == nullptr ? String{} : info._p_root_cbuf->_name;
        }
        else
        {
            binding._resource_slot = info._res_slot;
        }
        return binding;
    }

    static void AppendArtifactDependencies(const std::set<WString> &paths,
                                           Vector<Render::ShaderArtifactDependency> &dependencies)
    {
        std::set<WString> unique_paths;
        for (const auto &path : paths)
        {
            const WString normalized_path = Render::NormalizeShaderDependencyPath(path);
            if (normalized_path.empty() || !unique_paths.insert(normalized_path).second)
                continue;
            const auto &fingerprint = Render::ShaderFileFingerprintCache::Get().GetFingerprint(normalized_path);
            if (!fingerprint._exists)
                continue;
            const u64 content_hash = Render::ShaderFileFingerprintCache::Get().GetContentHash(normalized_path);
            dependencies.emplace_back(Render::ShaderArtifactDependency{normalized_path, fingerprint._file_size,
                                                                       fingerprint._last_write_time, content_hash});
        }
    }

    static void MoveSourceDependencyFirst(const WString &source_path,
                                          Vector<Render::ShaderArtifactDependency> &dependencies)
    {
        const WString normalized_source_path = Render::NormalizeShaderDependencyPath(source_path);
        const auto source_it = std::find_if(dependencies.begin(), dependencies.end(), [&](const auto &dependency)
        {
            return dependency._path == normalized_source_path;
        });
        if (source_it != dependencies.end() && source_it != dependencies.begin())
            std::iter_swap(dependencies.begin(), source_it);
    }

    static bool FillBindingInfo(const Render::ShaderResourceBindingArtifact &artifact,
                                ShaderBindResourceInfo &info)
    {
        if (artifact._bind_slot > 255u || artifact._array_size > UINT8_MAX || artifact._buffer_offset > UINT16_MAX || artifact._buffer_size > UINT16_MAX)
            throw std::invalid_argument("Shader artifact binding exceeds legacy adapter range");
        info._p_root_cbuf = nullptr;
        info._res_type = static_cast<EBindResDescType>(artifact._resource_type);
        info._bind_slot = static_cast<u8>(artifact._bind_slot);
        info._name = artifact._name;
        info._property_id = ShaderPropertyRegistry::Get().Intern(info._name);
        info._register_space = artifact._register_space;
        info._descriptor_count = artifact._descriptor_count;
        info._push_constant_size = artifact._push_constant_size;
        info._stage_flags = artifact._stage_flags;
        info._bind_flag = artifact._bind_flag;
        info._array_size = static_cast<u8>(artifact._array_size);
        info._cbuf_size = artifact._constant_buffer_size;
        if (info._res_type & EBindResDescType::kCBufferAttribute)
        {
            info._cbuf_member_offset = (artifact._buffer_offset << 16u) | (artifact._buffer_size & 0xffffu);
        }
        else
        {
            info._res_slot = artifact._resource_slot;
        }
        return true;
    }

    static void HydrateBindingMap(const Vector<Render::ShaderResourceBindingArtifact> &bindings,
                                  ShaderReflectionResourceMap &bind_res_infos)
    {
        bind_res_infos.clear();
        for (const auto &binding : bindings)
        {
            ShaderBindResourceInfo info;
            FillBindingInfo(binding, info);
            if (!bind_res_infos.emplace(binding._name, std::move(info)).second)
                throw std::invalid_argument("Shader artifact contains duplicate binding names");
        }
        for (const auto &binding : bindings)
        {
            if (binding._root_constant_buffer_name.empty())
                continue;
            auto binding_it = bind_res_infos.find(binding._name);
            auto root_it = bind_res_infos.find(binding._root_constant_buffer_name);
            if (binding_it != bind_res_infos.end() && root_it != bind_res_infos.end())
                binding_it->second._p_root_cbuf = &root_it->second;
            else
                throw std::invalid_argument("Shader artifact references a missing root constant buffer");
        }
        ShaderReflectionUtils::ValidateRootBindings(bind_res_infos);
        bool occupied_slots[32]{};
        for (const auto &[name, info] : bind_res_infos)
        {
            if ((info._res_type & EBindResDescType::kCBufferAttribute) ||
                (info._res_type == EBindResDescType::kSampler && name != "g_material_samplers"))
                continue;
            if (info._bind_slot >= 32u || occupied_slots[info._bind_slot])
                throw std::invalid_argument("Shader artifact has an invalid or duplicate native root slot");
            occupied_slots[info._bind_slot] = true;
        }
    }

    static void ParserBindResourceAddiInfo(HashMap<String, ShaderBindResourceInfo> &bind_res_infos, String line, bool is_in_cbuf_scope)
    {
        line = line.find(";") != line.npos ? line.substr(0, line.find_first_of(";") + 1) : line;
        if (su::BeginWith(line, "Texture2D"))
        {
            size_t name_begin = line.find_first_of("D") + 1;
            size_t name_end = line.find_first_of(":") - 1;
            String tex_name = line.substr(name_begin, name_end - name_begin);
        }
        else if (su::BeginWith(line, "TextureCube"))
        {
            size_t name_begin = line.find_last_of("e") + 1;
            size_t name_end = line.find_first_of(":") - 1;
            String tex_name = line.substr(name_begin, name_end - name_begin);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kCubeMap;
            }
        }
        else if (su::BeginWith(line, "TEXTURECUBE"))
        {
            size_t name_begin = line.find_first_of("(") + 1;
            size_t name_end = line.find_last_of(",");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kCubeMap;
            }
        }
        else if (su::BeginWith(line, "Texture3D"))
        {
            auto eol = line.find_first_of("<") == line.length() ? "D" : ">";
            size_t name_begin = line.find_first_of(eol) + 1;
            size_t name_end = line.find_first_of(";");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            su::RemoveSpaces(tex_name);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kTexture3D;
            }
        }
        else if (su::BeginWith(line, "TEXTURE3D"))
        {
            size_t name_begin = line.find_first_of("(") + 1;
            size_t name_end = line.find_first_of(")");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kTexture3D;
            }
        }
        else if (su::BeginWith(line, "RWTexture3D"))
        {
            auto eol = line.find_first_of("<") == line.length() ? "D" : ">";
            size_t name_begin = line.find_first_of(eol) + 1;
            size_t name_end = line.find_first_of(";");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            su::RemoveSpaces(tex_name);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kRWTexture3D;
            }
        }
        else if (su::BeginWith(line, "RWTEXTURE3D"))//RWTEXTURE3D(_OutNoise3D,float4)
        {
            size_t name_begin = line.find_first_of('(') + 1;
            size_t name_end = line.find_first_of(",");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            su::RemoveSpaces(tex_name);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kRWTexture3D;
            }
        }
        else if (su::BeginWith(line, "RWBuffer"))
        {
            auto eol = line.find_first_of("<") == line.length() ? "r" : ">";
            size_t name_begin = line.find_first_of(eol) + 1;
            size_t name_end = line.find_first_of(";");
            String tex_name = line.substr(name_begin, name_end - name_begin);
            su::RemoveSpaces(tex_name);
            auto it = bind_res_infos.find(tex_name);
            if (it != bind_res_infos.end())
            {
                it->second._res_type = EBindResDescType::kRWBuffer;
            }
        }
        else if (su::BeginWith(line, "uint"))
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                u8 array_size = matches[3].str().empty() ? 0u : (u8) std::stoi(matches[3].str().substr(1, matches[3].str().size() - 2));
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    c._array_size = array_size;
                    if (type_name == "uint4" || type_name == "uint3" || type_name == "uint2")
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferUInts);
                    else
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferUInt);
                }
            }
        }
        else if (su::BeginWith(line, "int"))
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                u8 array_size = matches[3].str().empty() ? 0u : (u8) std::stoi(matches[3].str().substr(1, matches[3].str().size() - 2));
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    c._array_size = array_size;
                    if (type_name == "int4" || type_name == "int3" || type_name == "int2")
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferInts);
                    else
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferInt);
                }
            }
        }
        else if (su::BeginWith(line, "float") && !su::BeginWith(line, "float4x4"))
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                u8 array_size = matches[3].str().empty() ? 0u : (u8) std::stoi(matches[3].str().substr(1, matches[3].str().size() - 2));
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    if (type_name == "float")
                    {
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute |
                                                          (array_size > 1u ? EBindResDescType::kCBufferFloats :
                                                                             EBindResDescType::kCBufferFloat));
                    }
                    else
                    {
                        c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute |
                                                          EBindResDescType::kCBufferFloats);
                    }
                    c._array_size = array_size;
                }
            }
        }
        else if (su::BeginWith(line, "bool"))
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferBool);
                }
            }
        }
        else if (su::BeginWith(line, "float4x4"))
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                u8 array_size = matches[3].str().empty() ? 0u : (u8) std::stoi(matches[3].str().substr(1, matches[3].str().size() - 2));
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferMatrix);
                    c._array_size = array_size;
                }
            }
        }
        else if (line.find("[") != line.npos && is_in_cbuf_scope)//cbuf内结构体解析支持
        {
            std::regex pattern(R"(^(\w+)\s+(\w+)\s*(\[\d*\])?\s*;)");
            std::smatch matches;
            if (std::regex_match(line, matches, pattern))
            {
                const auto &type_name = matches[1].str();
                const auto &value_name = matches[2].str();
                u8 array_size = matches[3].str().empty() ? 0u : (u8) std::stoi(matches[3].str().substr(1, matches[3].str().size() - 2));
                auto it = bind_res_infos.find(value_name);
                if (it != bind_res_infos.end())
                {
                    auto &c = it->second;
                    c._res_type = (EBindResDescType) (EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferFloats);
                    c._array_size = array_size;
                }
            }
        }
        else
        {
        };
    }

    static bool IsValidMacroName(const String &s)
    {
        if (s.empty()) return false;
        if (!(isalpha(s[0]) || s[0] == '_')) return false;
        for (char c: s)
            if (!(isalnum(c) || c == '_'))
                return false;
        return true;
    }


    static Vector<D3D_SHADER_MACRO> ConstructVariantMarcos(const std::set<String> &kw_seqs)
    {
        Vector<D3D_SHADER_MACRO> v;
        for (const auto &kw: Shader::GetPreDefinedMacros())
            v.emplace_back(D3D_SHADER_MACRO{kw.c_str(), "1"});
        for (auto &kw: kw_seqs)
        {
            if (kw != "_")
            {
                v.emplace_back(D3D_SHADER_MACRO{kw.c_str(), "1"});
            }
        }
        v.emplace_back(D3D_SHADER_MACRO{NULL, NULL});
        for (auto &m: v)
        {
            if (m.Name)
            {
                if (!IsValidMacroName(m.Name))
                {
                    LOG_ERROR("Invalid macro name in shader variant: {}", m.Name);
                }
            }
        }

        return v;
    }

#pragma endregion

#pragma region D3DShader
    D3DShader::D3DShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked) : Shader(sys_path, cooked == nullptr), _cooked(cooked)
    {
        if (_cooked == nullptr)
        {
            if (!Compile() && Render::ShaderArtifactCache::Get().IsPackageStrict())
                throw std::runtime_error("PACKAGE_SHADER_VARIANT_FAILED: " + ToChar(sys_path));
        }
        else
        {
            for (u16 index = 0; index < _passes.size(); ++index)
                for (const auto &[variant, value] : _passes[index]._variants)
                    if (!RHICompileImpl(index, variant, Render::EShaderCompilePolicy::kUseArtifact))
                        throw std::runtime_error("SHADER_COOK_FAILED: " + ToChar(sys_path));
        }
    }
    D3DShader::~D3DShader()
    {
    }

    void D3DShader::GenerateInternalPSO(u16 pass_index, ShaderVariantHash variant_hash,
                                        Vector<u8> *serialized_signature)
    {
        AL_ASSERT(pass_index < _passes.size());
        AL_ASSERT(_passes[pass_index]._variants.contains(variant_hash));
        AL_ASSERT(pass_index < _pass_elements.size());
        AL_ASSERT(_pass_elements[pass_index]._variants.contains(variant_hash));
        D3D12_FEATURE_DATA_ROOT_SIGNATURE featureData = {};
        featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_1;
        auto device = _cooked == nullptr ? static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice() : nullptr;
        if (device != nullptr && FAILED(device->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &featureData, sizeof(featureData)))) { featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_0; }
        CD3DX12_DESCRIPTOR_RANGE1 ranges[32]{};
        auto& rootParameters = _pass_elements[pass_index]._variants[variant_hash]._root_parameters;
        rootParameters.resize(32);
        int cbuf_mask = 0, texture_count = 0;
        auto &pass_variant = _passes[pass_index]._variants[variant_hash];
        auto &variant_bind_res_info = pass_variant._bind_res_infos;
        if (const auto primitive = variant_bind_res_info.find(RenderConstants::kCBufNamePrimitiveDraw); primitive != variant_bind_res_info.end())
            primitive->second._push_constant_size = 16u;
        ShaderReflectionUtils::ValidateRootBindings(variant_bind_res_info, true);
        for (auto it = variant_bind_res_info.begin(); it != variant_bind_res_info.end(); it++)
        {
            auto &desc = it->second;//if (desc._res_type == EBindResDescType::kCBufferAttribute) continue;
            if (desc._res_type == EBindResDescType::kConstBuffer)
            {
                if (desc._name == RenderConstants::kCBufNamePrimitiveDraw) cbuf_mask |= 0x01;
                else if (desc._name == RenderConstants::kCBufNamePerObject) cbuf_mask |= 0x10;
                else if (desc._name == RenderConstants::kCBufNamePerMaterial)
                    cbuf_mask |= 0x02;
                else if (desc._name == RenderConstants::kCBufNamePerCamera)
                    cbuf_mask |= 0x04;
                else if (desc._name == RenderConstants::kCBufNamePerScene)
                    cbuf_mask |= 0x08;
            }
        }
        u8 root_param_index = 0;
        if (cbuf_mask & 0x01)
        {
            variant_bind_res_info[RenderConstants::kCBufNamePrimitiveDraw]._bind_slot = root_param_index;
            rootParameters[root_param_index++].InitAsConstants(4u, 0u);
        }
        else if (cbuf_mask & 0x10)
        {
            variant_bind_res_info[RenderConstants::kCBufNamePerObject]._bind_slot = root_param_index;
            rootParameters[root_param_index++].InitAsConstantBufferView(0u);
        }
        if (cbuf_mask & 0x02)
        {
            variant_bind_res_info[RenderConstants::kCBufNamePerMaterial]._bind_slot = root_param_index;
            pass_variant._per_mat_buf_bind_slot = root_param_index;
            rootParameters[root_param_index++].InitAsConstantBufferView(1u);
        }
        if (cbuf_mask & 0x04)
        {
            variant_bind_res_info[RenderConstants::kCBufNamePerCamera]._bind_slot = root_param_index;
            pass_variant._per_pass_buf_bind_slot = root_param_index;
            rootParameters[root_param_index++].InitAsConstantBufferView(3u);
        }
        if (cbuf_mask & 0x08)
        {
            variant_bind_res_info[RenderConstants::kCBufNamePerScene]._bind_slot = root_param_index;
            pass_variant._per_frame_buf_bind_slot = root_param_index;
            rootParameters[root_param_index++].InitAsConstantBufferView(2u);
        }
        const auto append_bindless_table = [&](const char *name, D3D12_DESCRIPTOR_RANGE_TYPE type, u32 capacity)
        {
            const auto it = variant_bind_res_info.find(name);
            if (it == variant_bind_res_info.end())
                return;
            AL_ASSERT(root_param_index < 32u);
            auto &desc = it->second;
            const auto flags = type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER
                ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE
                : D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
            ranges[root_param_index].Init(type, capacity, desc._res_slot, desc._register_space, flags);
            rootParameters[root_param_index].InitAsDescriptorTable(1u, &ranges[root_param_index]);
            desc._bind_slot = root_param_index++;
        };
        append_bindless_table("g_material_samplers", D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, D3DDescriptorMgr::kSamplerCapacity);
        append_bindless_table("g_bindless_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
                              GPUVisibleDescriptorAllocator::kBindlessSRVCapacity);
        append_bindless_table("g_bindless_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
                              GPUVisibleDescriptorAllocator::kBindlessSRVCapacity);
        append_bindless_table("g_bindless_rw_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                              GPUVisibleDescriptorAllocator::kBindlessUAVCapacity);
        append_bindless_table("g_bindless_rw_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                              GPUVisibleDescriptorAllocator::kBindlessUAVCapacity);
        for (auto it = variant_bind_res_info.begin(); it != variant_bind_res_info.end(); it++)
        {
            auto &desc = it->second;
            if (desc._name == "g_material_samplers" || desc._name == "g_bindless_texture2d" ||
                desc._name == "g_bindless_buffer" || desc._name == "g_bindless_rw_texture2d" ||
                desc._name == "g_bindless_rw_buffer")
                continue;
            switch (desc._res_type)
            {
                case EBindResDescType::kSampler:
                {
                    if (desc._name != "g_material_samplers") break;
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, D3DDescriptorMgr::kSamplerCapacity,
                        desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index++;
                }
                break;
                case EBindResDescType::kTexture2D:
                case EBindResDescType::kTexture3D:
                case EBindResDescType::kCubeMap:
                {
                    ++texture_count;
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index;
                    ++root_param_index;
                }
                break;
                case EBindResDescType::kUAVTexture2D:
                case EBindResDescType::kRWTexture3D:
                case EBindResDescType::kRWBuffer:
                {
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index;
                    ++root_param_index;
                }
                break;
                case EBindResDescType::kBuffer:
                {
                    ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                    rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                    desc._bind_slot = root_param_index;
                    ++root_param_index;
                }
                break;
                default:
                    break;
            }
        }
        D3D12_ROOT_SIGNATURE_FLAGS rootSignatureFlags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS;
        if (_pass_elements[pass_index]._variants[variant_hash]._p_gblob == nullptr) rootSignatureFlags |= D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
        CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDesc;
        auto samplers = GetStaticSamplers();
        rootSignatureDesc.Init_1_1(root_param_index, rootParameters.data(), static_cast<UINT>(samplers.size()), samplers.data(), rootSignatureFlags);
        ComPtr<ID3DBlob> signature;
        ComPtr<ID3DBlob> error;
        auto hr = D3DX12SerializeVersionedRootSignature(&rootSignatureDesc, featureData.HighestVersion, &signature, &error);
        if (error) { LOG_ERROR("Root signature error: {}", (const char *) error->GetBufferPointer()); }
        ThrowIfFailed(hr);
        Vector<u8> signature_bytes(signature->GetBufferSize());
        std::memcpy(signature_bytes.data(), signature->GetBufferPointer(), signature_bytes.size());
        ShaderReflectionUtils::ValidateNativeBindingLayout(signature_bytes, variant_bind_res_info, samplers, rootSignatureFlags);
        if (serialized_signature != nullptr)
            *serialized_signature = signature_bytes;
        if (_cooked != nullptr)
            return;
        _pass_elements[pass_index]._variants[variant_hash]._p_sig =
            D3DRootSignaturePool::Get().GetOrCreate(signature_bytes);
        ThrowIfFailed(_pass_elements[pass_index]._variants[variant_hash]._p_sig != nullptr ? S_OK : E_FAIL);
    }

    bool D3DShader::RHICompileImpl(u16 pass_index, ShaderVariantHash variant_hash, Render::EShaderCompilePolicy policy)
    {
        std::lock_guard lock(_compile_mutex);
        if (pass_index >= _passes.size() || !_passes[pass_index]._variants.contains(variant_hash))
            return false;
        if (!_is_pass_elements_init.load())
        {
            Reset();
            _is_pass_elements_init.store(true);
        }
        auto &pass = _passes[pass_index];
        auto &element = _pass_elements[pass_index]._variants[variant_hash];
        auto &variant = pass._variants[variant_hash];
        auto previous_element = element;
        auto previous_variant = variant;
        for (auto &[name, binding] : previous_variant._bind_res_infos)
        {
            if ((binding._res_type & EBindResDescType::kCBufferAttribute) && binding._p_root_cbuf != nullptr)
            {
                const auto root = previous_variant._bind_res_infos.find(binding._p_root_cbuf->_name);
                binding._p_root_cbuf = root == previous_variant._bind_res_infos.end() ? nullptr : &root->second;
            }
            else
                binding._p_root_cbuf = nullptr;
        }
        auto previous_sources = pass._source_files;
        const auto previous_retired_count = _retired_binding_layouts.size();
        const auto restore = [&]
        {
            element = std::move(previous_element);
            variant = std::move(previous_variant);
            pass._source_files = std::move(previous_sources);
            _retired_binding_layouts.resize(previous_retired_count);
        };
        try
        {
            const bool succeeded = CompileGraphicsVariant(pass_index, variant_hash, policy);
            if (!succeeded) restore();
            return succeeded;
        }
        catch (...)
        {
            restore();
            throw;
        }
    }

    bool D3DShader::CompileGraphicsVariant(u16 pass_index, ShaderVariantHash variant_hash,
                                           Render::EShaderCompilePolicy policy)
    {
        const bool is_load_cache = _cooked == nullptr && policy == Render::EShaderCompilePolicy::kUseArtifact;
        const auto compile_mode =
            _cooked != nullptr ? Render::EShaderCompileMode::kRelease : Render::kRuntimeShaderCompileMode;
        auto &pass = _passes[pass_index];
        const auto keyword_defines = ConstructVariantMarcos(pass._variants[variant_hash]._active_keywords);
        const auto key = BuildShaderArtifactKey(Render::EShaderArtifactType::kGraphics, _src_file_path, pass._name,
                                                pass_index, variant_hash, "vs6.1|ps6.1|gs6.1", keyword_defines, compile_mode);
        auto &artifact_cache = Render::ShaderArtifactCache::Get();
        Render::GraphicsShaderVariantArtifact artifact;
        Render::EShaderArtifactInvalidReason reason = Render::EShaderArtifactInvalidReason::kNone;
        if (_cooked != nullptr && artifact_cache.Load(key, artifact, &reason))
            return ExportCookedArtifact(key, artifact, *_cooked);
        if (is_load_cache && artifact_cache.Load(key, artifact, &reason) && HydrateGraphicsVariant(pass_index, variant_hash, artifact))
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ShaderVariant READY shader={} pass={} variant={} source=artifact reason={}", _name, pass_index,
                     variant_hash, Render::ShaderArtifactInvalidReasonToString(reason));
            return true;
        }
        if (artifact_cache.IsPackageStrict())
            throw std::runtime_error("PACKAGE_SHADER_VARIANT_MISSING_OR_CORRUPT: " + key._source_path + ":" + key._pass_or_kernel_name + ":" + std::to_string(variant_hash));
        if (is_load_cache && artifact_cache.WaitForCompile(key) &&
            artifact_cache.Load(key, artifact, &reason) && HydrateGraphicsVariant(pass_index, variant_hash, artifact))
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ShaderVariant READY shader={} pass={} variant={} source=artifact reason={}", _name, pass_index,
                     variant_hash, Render::ShaderArtifactInvalidReasonToString(reason));
            return true;
        }

        artifact_cache.BeginCompile(key);
        bool succeed = false;
        bool used_artifact = false;
        try
        {
            if (is_load_cache && artifact_cache.Load(key, artifact, &reason) && HydrateGraphicsVariant(pass_index, variant_hash, artifact))
            {
                succeed = true;
                used_artifact = true;
            }
            else
            {
                ComPtr<ID3DBlob> tmp_p_vblob;
                ComPtr<ID3DBlob> tmp_p_pblob;
                ComPtr<ID3DBlob> tmp_p_gblob;
                ComPtr<ID3D12ShaderReflection> tmp_p_vreflect, tmp_p_preflect, tmp_p_greflect;
                std::set<WString> dependency_files = pass._source_files;
                bool compile_succeed = true;
#ifdef SHADER_DXC
                compile_succeed &= CreateFromFileDXC(pass._vert_src_file, pass._vert_entry, RenderConstants::kVSModel_6_1,
                                                      keyword_defines, tmp_p_vblob, tmp_p_vreflect, dependency_files, false, compile_mode);
                compile_succeed &= CreateFromFileDXC(pass._pixel_src_file, pass._pixel_entry, RenderConstants::kPSModel_6_1,
                                                      keyword_defines, tmp_p_pblob, tmp_p_preflect, dependency_files, false, compile_mode);
                if (!pass._geometry_entry.empty())
                    compile_succeed &= CreateFromFileDXC(pass._geom_src_file, pass._geometry_entry, RenderConstants::kGSModel_6_1,
                                                          keyword_defines, tmp_p_gblob, tmp_p_greflect, dependency_files, false, compile_mode);
#else
                compile_succeed &= CreateFromFileFXC(pass._vert_src_file, pass._vert_entry, RenderConstants::kVSModel_5_0,
                                                      keyword_defines, tmp_p_vblob, tmp_p_vreflect, dependency_files, false);
                compile_succeed &= CreateFromFileFXC(pass._pixel_src_file, pass._pixel_entry, RenderConstants::kPSModel_5_0,
                                                      keyword_defines, tmp_p_pblob, tmp_p_preflect, dependency_files, false);
                if (!pass._geometry_entry.empty())
                    compile_succeed &= CreateFromFileFXC(pass._geom_src_file, pass._geometry_entry, RenderConstants::kGSModel_5_0,
                                                          keyword_defines, tmp_p_gblob, tmp_p_greflect, dependency_files, false);
#endif
                if (compile_succeed && tmp_p_vreflect != nullptr && tmp_p_preflect != nullptr)
                {
                    auto &element = _pass_elements[pass_index]._variants[variant_hash];
                    element = D3DShaderElement::D3DVariantElement();
                    element._p_vblob = tmp_p_vblob;
                    element._p_pblob = tmp_p_pblob;
                    element._p_gblob = tmp_p_gblob;
                    element._keyword_defines = keyword_defines;
                    pass._source_files = Render::NormalizeShaderDependencyPaths(dependency_files);
                    LoadShaderReflection(pass_index, variant_hash, tmp_p_vreflect.Get(), tmp_p_preflect.Get(), tmp_p_greflect.Get());
                    Render::GraphicsShaderVariantArtifact new_artifact;
                    GenerateInternalPSO(pass_index, variant_hash, &new_artifact._root_signature_blob);
                    BuildBindingLayout(pass_index, variant_hash);
                    BuildGraphicsArtifact(pass_index, variant_hash, keyword_defines, key, new_artifact);
                    new_artifact._header._type = Render::EShaderArtifactType::kGraphics;
                    new_artifact._header._artifact_key = key.Hash();
                    new_artifact._root_signature_hash = Render::HashArtifactBytes(new_artifact._root_signature_blob);
                    artifact_cache.Store(key, new_artifact);
                    if (_cooked != nullptr && !ExportCookedArtifact(key, new_artifact, *_cooked))
                        throw std::runtime_error("SHADER_COOK_SERIALIZE_FAILED");
                    if (_cooked == nullptr)
                        PublishGraphicsSnapshot(pass_index, variant_hash, new_artifact);
                    ++artifact_cache.Stats()._compiled_variant_count;
                    succeed = true;
                }
            }
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Compile shader {} failed: {}", _name, error.what());
            succeed = false;
        }
        artifact_cache.EndCompile(key);
        if (succeed)
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ShaderVariant READY shader={} pass={} variant={} source={} reason={}", _name, pass_index, variant_hash,
                      used_artifact ? "artifact" : "compile", Render::ShaderArtifactInvalidReasonToString(reason));
        }
        return succeed;
    }

    bool D3DShader::HydrateGraphicsVariant(u16 pass_index, ShaderVariantHash variant_hash,
                                           const Render::GraphicsShaderVariantArtifact &artifact)
    {
        if (artifact._root_signature_blob.empty() || artifact._vertex_shader._byte_code.empty() ||
            artifact._pixel_shader._byte_code.empty())
            return false;
        auto &pass = _passes[pass_index];
        auto &pass_variant = _passes[pass_index]._variants[variant_hash];
        auto &element = _pass_elements[pass_index]._variants[variant_hash];
        ShaderReflectionResourceMap hydrated_bindings;
        HydrateBindingMap(artifact._bindings, hydrated_bindings);
        ShaderReflectionUtils::ValidateRootBindings(hydrated_bindings, true);
        auto signature_flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                               D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS;
        if (artifact._geometry_shader._byte_code.empty()) signature_flags |= D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
        ShaderReflectionUtils::ValidateNativeBindingLayout(artifact._root_signature_blob, hydrated_bindings, GetStaticSamplers(), signature_flags);
        element = D3DShaderElement::D3DVariantElement();
        element._p_vblob = CreateBlobFromBytes(artifact._vertex_shader._byte_code);
        element._p_pblob = CreateBlobFromBytes(artifact._pixel_shader._byte_code);
        element._p_gblob = CreateBlobFromBytes(artifact._geometry_shader._byte_code);
        element._p_sig = D3DRootSignaturePool::Get().GetOrCreate(artifact._root_signature_blob);
        if (element._p_vblob == nullptr || element._p_pblob == nullptr || element._p_sig == nullptr)
            return false;
        pass_variant._bind_res_infos.swap(hydrated_bindings);
        pass._source_files.clear();
        for (const auto &dependency : artifact._dependencies)
            pass._source_files.insert(Render::NormalizeShaderDependencyPath(dependency._path));
        pass_variant._vertex_input_num = static_cast<u8>(artifact._vertex_input_layout.size());
        pass_variant._pipeline_input_layout = VertexBufferLayout(artifact._vertex_input_layout, true);
        for (u32 index = 0u; index < artifact._vertex_input_layout.size() && index < RenderConstants::kMaxVertexAttrNum; ++index)
        {
            const auto &layout = artifact._vertex_input_layout[index];
            element._vertex_input_layout[index] = D3D12_INPUT_ELEMENT_DESC{
                RenderConstants::GetVertexSemanticName(layout._semantic),
                RenderConstants::GetVertexSemanticIndex(layout._semantic),
                D3DConvertUtils::GetGXGIFormatByShaderDataType(layout.Type), index, layout.Offset,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        }
        pass_variant._per_mat_buf_bind_slot = artifact._per_material_slot;
        pass_variant._per_pass_buf_bind_slot = artifact._per_camera_slot;
        pass_variant._per_frame_buf_bind_slot = artifact._per_scene_slot;
        element._root_parameters.clear();
        BuildBindingLayout(pass_index, variant_hash);
        PublishGraphicsSnapshot(pass_index, variant_hash, artifact);
        return true;
    }

    void D3DShader::PublishGraphicsSnapshot(u16 pass_index, ShaderVariantHash variant_hash,
                                            const Render::GraphicsShaderVariantArtifact &artifact)
    {
        const auto &pass = _passes[pass_index];
        const auto &variant = pass._variants.at(variant_hash);
        const auto &element = _pass_elements[pass_index]._variants.at(variant_hash);
        auto snapshot = MakeRef<D3DGraphicsShaderSnapshot>();
        snapshot->_content = Render::BuildGraphicsShaderContentIdentity(artifact);
        snapshot->_vertex_shader = element._p_vblob;
        snapshot->_pixel_shader = element._p_pblob;
        snapshot->_geometry_shader = element._p_gblob;
        snapshot->_root_signature = element._p_sig;
        if (snapshot->_vertex_shader == nullptr || snapshot->_root_signature == nullptr)
            throw std::runtime_error("Cannot publish incomplete graphics Shader snapshot");
        // Hydration also rebases cbuffer member links into the snapshot's own map.
        HydrateBindingMap(artifact._bindings, snapshot->_bindings);
        const bool has_buffers = std::any_of(snapshot->_bindings.begin(), snapshot->_bindings.end(), [](const auto &entry)
        {
            return entry.second._res_type == EBindResDescType::kBuffer || entry.second._res_type == EBindResDescType::kRWBuffer;
        });
        if (has_buffers)
        {
            ComPtr<IDxcUtils> utils;
            ThrowIfFailed(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)));
            const auto append_null_buffer_types = [&](ID3DBlob *bytecode)
            {
                if (bytecode == nullptr) return;
                const DxcBuffer data{bytecode->GetBufferPointer(), bytecode->GetBufferSize(), 0u};
                ComPtr<ID3D12ShaderReflection> reflection;
                if (FAILED(utils->CreateReflection(&data, IID_PPV_ARGS(&reflection)))) return;
                D3D12_SHADER_DESC desc{};
                ThrowIfFailed(reflection->GetDesc(&desc));
                for (u32 index = 0u; index < desc.BoundResources; ++index)
                {
                    D3D12_SHADER_INPUT_BIND_DESC binding{};
                    ThrowIfFailed(reflection->GetResourceBindingDesc(index, &binding));
                    if (binding.BindCount != 1u) continue;
                    ENullBufferType type = ENullBufferType::kUnsupported;
                    switch (binding.Type)
                    {
                    case D3D_SIT_STRUCTURED: case D3D_SIT_UAV_RWSTRUCTURED: case D3D_SIT_UAV_APPEND_STRUCTURED:
                    case D3D_SIT_UAV_CONSUME_STRUCTURED: case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                        type = ENullBufferType::kStructured; break;
                    case D3D_SIT_BYTEADDRESS: case D3D_SIT_UAV_RWBYTEADDRESS:
                        type = ENullBufferType::kRaw; break;
                    case D3D_SIT_TEXTURE: case D3D_SIT_UAV_RWTYPED:
                        if (binding.Dimension != D3D_SRV_DIMENSION_BUFFER) break;
                        if (binding.ReturnType == D3D_RETURN_TYPE_UINT) type = ENullBufferType::kUint;
                        else if (binding.ReturnType == D3D_RETURN_TYPE_SINT) type = ENullBufferType::kSint;
                        else if (binding.ReturnType == D3D_RETURN_TYPE_FLOAT || binding.ReturnType == D3D_RETURN_TYPE_UNORM ||
                                 binding.ReturnType == D3D_RETURN_TYPE_SNORM) type = ENullBufferType::kFloat;
                        break;
                    default: break;
                    }
                    if (type != ENullBufferType::kUnsupported) snapshot->_null_buffer_types.insert_or_assign(binding.Name, type);
                }
            };
            append_null_buffer_types(snapshot->_vertex_shader.Get());
            append_null_buffer_types(snapshot->_pixel_shader.Get());
            append_null_buffer_types(snapshot->_geometry_shader.Get());
        }
        snapshot->_keywords = variant._active_keywords;
        snapshot->_vertex_layout = variant._pipeline_input_layout;
        snapshot->_blend_state = pass._pipeline_blend_state;
        snapshot->_raster_state = pass._pipeline_raster_state;
        snapshot->_depth_stencil_state = pass._pipeline_ds_state;
        snapshot->_topology = pass._pipeline_topology;
        snapshot->_blend_state.Hash(BlendState::_s_hash_obj.GenHash(snapshot->_blend_state));
        snapshot->_raster_state.Hash(RasterizerState::_s_hash_obj.GenHash(snapshot->_raster_state));
        snapshot->_depth_stencil_state.Hash(DepthStencilState::_s_hash_obj.GenHash(snapshot->_depth_stencil_state));
        snapshot->_pass_name = pass._name;
        const auto &layouts = variant._pipeline_input_layout.GetBufferDesc();
        if (variant._vertex_input_num > layouts.size() ||
            variant._vertex_input_num > RenderConstants::kMaxVertexAttrNum)
            throw std::runtime_error("Invalid graphics Shader input layout");
        for (u32 index = 0; index < variant._vertex_input_num; ++index)
        {
            auto desc = element._vertex_input_layout[index];
            desc.SemanticName = RenderConstants::GetVertexSemanticName(layouts[index]._semantic);
            desc.SemanticIndex = RenderConstants::GetVertexSemanticIndex(layouts[index]._semantic);
            desc.InputSlot = layouts[index].Stream;
            snapshot->_input_layout.push_back(desc);
        }
        std::unique_lock lock(_snapshot_mutex);
        static std::atomic<u64> s_next_snapshot_id{1u};
        snapshot->_runtime_id = s_next_snapshot_id.fetch_add(1u, std::memory_order_relaxed);
        snapshot->_revision = ++_snapshot_revision;
        _graphics_snapshots.insert_or_assign(std::make_pair(pass_index, variant_hash), std::move(snapshot));
    }

    Ref<const D3DGraphicsShaderSnapshot> D3DShader::CaptureGraphicsSnapshot(
        u16 pass_index, ShaderVariantHash variant_hash) const
    {
        std::shared_lock lock(_snapshot_mutex);
        const auto it = _graphics_snapshots.find(std::make_pair(pass_index, variant_hash));
        return it == _graphics_snapshots.end() ? nullptr : it->second;
    }

    bool D3DShader::PreProcessShader()
    {
        std::lock_guard compile_lock(_compile_mutex);
        if (!Shader::PreProcessShader()) return false;
        // Preserve only matching logical passes/keyword sets when preprocessing reorders their numeric indices.
        std::unique_lock snapshot_lock(_snapshot_mutex);
        decltype(_graphics_snapshots) reindexed;
        for (u16 pass_index = 0; pass_index < _passes.size(); ++pass_index)
        {
            const auto &pass = _passes[pass_index];
            for (const auto &[variant_hash, variant] : pass._variants)
            {
                for (const auto &[old_key, snapshot] : _graphics_snapshots)
                {
                    if (snapshot->_pass_name == pass._name && snapshot->_keywords == variant._active_keywords)
                    {
                        reindexed.emplace(std::make_pair(pass_index, variant_hash), snapshot);
                        break;
                    }
                }
            }
        }
        _graphics_snapshots.swap(reindexed);
        return true;
    }

    void D3DShader::BuildGraphicsArtifact(u16 pass_index, ShaderVariantHash variant_hash,
                                          const Vector<D3D_SHADER_MACRO> &keyword_defines,
                                          const Render::ShaderArtifactKey &key,
                                          Render::GraphicsShaderVariantArtifact &artifact) const
    {
        (void) keyword_defines;
        const auto &pass = _passes[pass_index];
        const auto &pass_variant = pass._variants.at(variant_hash);
        const auto &element = _pass_elements[pass_index]._variants.at(variant_hash);
        artifact._header._type = Render::EShaderArtifactType::kGraphics;
        artifact._header._artifact_key = key.Hash();
        artifact._vertex_shader._byte_code.assign(static_cast<const u8 *>(element._p_vblob->GetBufferPointer()),
                                                  static_cast<const u8 *>(element._p_vblob->GetBufferPointer()) + element._p_vblob->GetBufferSize());
        artifact._pixel_shader._byte_code.assign(static_cast<const u8 *>(element._p_pblob->GetBufferPointer()),
                                                 static_cast<const u8 *>(element._p_pblob->GetBufferPointer()) + element._p_pblob->GetBufferSize());
        if (element._p_gblob != nullptr)
            artifact._geometry_shader._byte_code.assign(static_cast<const u8 *>(element._p_gblob->GetBufferPointer()),
                                                        static_cast<const u8 *>(element._p_gblob->GetBufferPointer()) + element._p_gblob->GetBufferSize());
        artifact._vertex_input_layout.assign(pass_variant._pipeline_input_layout.GetBufferDesc().begin(),
                                             pass_variant._pipeline_input_layout.GetBufferDesc().end());
        for (const auto &[name, info] : pass_variant._bind_res_infos)
            artifact._bindings.emplace_back(MakeBindingArtifact(name, info));
        artifact._per_material_slot = pass_variant._per_mat_buf_bind_slot;
        artifact._per_camera_slot = pass_variant._per_pass_buf_bind_slot;
        artifact._per_scene_slot = pass_variant._per_frame_buf_bind_slot;
        std::set<WString> dependency_files = pass._source_files;
        dependency_files.insert(_src_file_path);
        dependency_files.insert(pass._vert_src_file);
        dependency_files.insert(pass._pixel_src_file);
        if (!pass._geom_src_file.empty())
            dependency_files.insert(pass._geom_src_file);
        AppendArtifactDependencies(dependency_files, artifact._dependencies);
        MoveSourceDependencyFirst(_src_file_path, artifact._dependencies);
    }

    void D3DShader::LoadAdditionalShaderReflection(const WString &sys_path, u16 pass_index, ShaderVariantHash variant_hash)
    {
        using namespace std;
        namespace su = StringUtils;
        namespace fs = std::filesystem;
        ifstream src(sys_path, ios::in);
        string line;
        vector<string> lines;
        List<WString> cur_file_head_files{};
        WString parent_path = su::SubStrRange(_src_file_path, 0, _src_file_path.find_last_of(L"/"));
        bool is_in_cbuf_scope = false;//为了支持cbuffer中对于结构体数组的解析
        while (getline(src, line))
        {
            line = su::Trim(line);
            if (su::BeginWith(line, "//"))
            {
                lines.emplace_back(line);
                continue;
            }
            if (su::BeginWith(line, "CBUFFER_START"))
                is_in_cbuf_scope = true;
            if (su::BeginWith(line, "CBUFFER_END") && is_in_cbuf_scope)
                is_in_cbuf_scope = false;
            ParserBindResourceAddiInfo(_passes[pass_index]._variants[variant_hash]._bind_res_infos, line, is_in_cbuf_scope);
            lines.emplace_back(line);
        }
        src.close();
        fs::path src_path(sys_path);
        fs::path pwd = src_path.parent_path();
        for (auto &head_file: cur_file_head_files)
        {
            fs::path temp = pwd;
            temp.append(head_file);
            LoadAdditionalShaderReflection(temp.wstring(), pass_index, variant_hash);
        }
    }

    std::pair<D3D12_INPUT_ELEMENT_DESC *, u8> D3DShader::GetVertexInputLayout(u16 pass_index, ShaderVariantHash variant_hash)
    {
        return std::make_pair(_pass_elements[pass_index]._variants[variant_hash]._vertex_input_layout, _passes[pass_index]._variants[variant_hash]._vertex_input_num);
    }

    void D3DShader::Reset()
    {
        //_pass_elements.clear();
        _pass_elements.resize(_passes.size());
        //for (int i = 0; i < _passes.size(); i++)
        //{
        //	_pass_elements[i] = D3DShaderElement();
        //	//if (_pass_elements[i]._p_vblob != nullptr) _pass_elements[i]._p_vblob.Reset();
        //	//if (_pass_elements[i]._p_pblob != nullptr) _pass_elements[i]._p_pblob.Reset();
        //	//if (_pass_elements[i]._p_v_reflection != nullptr) _pass_elements[i]._p_v_reflection.Reset();
        //	//if (_pass_elements[i]._p_p_reflection != nullptr) _pass_elements[i]._p_p_reflection.Reset();
        //	//memset(_pass_elements[i]._vertex_input_layout, 0, sizeof(D3D12_INPUT_ELEMENT_DESC) * RenderConstants::kMaxVertexAttrNum);
        //	//_passes[i]._vertex_input_num = 0u;
        //	_passes[i]._pipeline_topology = ETopology::kTriangle;
        //}
    }
    void D3DShader::LoadShaderReflection(u16 pass_index, ShaderVariantHash variant_hash, ID3D12ShaderReflection *ref_vs, ID3D12ShaderReflection *ref_ps,
                                       ID3D12ShaderReflection *ref_gs)
    {
        AL_ASSERT(pass_index < _passes.size());
        auto &pass = _passes[pass_index];
        AL_ASSERT(pass._variants.contains(variant_hash));
        auto &pass_variant = pass._variants[variant_hash];
        D3D12_SHADER_DESC desc{};
        //parser vs reflecton
        {
            ref_vs->GetDesc(&desc);
            if (desc.InputParameters > 10)
            {
                AL_ASSERT_MSG(false, "LayoutDesc count must less than 10");
                return;
            }
            Vector<VertexBufferLayoutDesc> vb_input_desc{};
            for (u32 i = 0u; i < desc.InputParameters; i++)
            {
                D3D12_SIGNATURE_PARAMETER_DESC input_desc{};
                ref_vs->GetInputParameterDesc(i, &input_desc);
                const EVertexSemantic semantic = Render::RenderConstants::GetVertexSemantic(input_desc.SemanticName,
                                                                                               static_cast<u8>(input_desc.SemanticIndex));
                EShaderDateType data_type = D3DConvertUtils::GetShaderDataType(semantic, input_desc.Mask);
                if (data_type != EShaderDateType::kNone)
                {
                    const u32 layout_index = static_cast<u32>(vb_input_desc.size());
                    _pass_elements[pass_index]._variants[variant_hash]._vertex_input_layout[layout_index] =
                        D3D12_INPUT_ELEMENT_DESC{Render::RenderConstants::GetVertexSemanticName(semantic),
                                                  Render::RenderConstants::GetVertexSemanticIndex(semantic),
                                                  D3DConvertUtils::GetGXGIFormatByShaderDataType(data_type), input_desc.Register, 0,
                                                  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
                    vb_input_desc.emplace_back(semantic, data_type, input_desc.Register);
                }
                else if (semantic != EVertexSemantic::kVertexIndex && semantic != EVertexSemantic::kInstanceID)
                {
                    LOG_WARNING("LoadShaderReflection {} skip input element: {}", _name, input_desc.SemanticName);
                }
            }
            pass_variant._vertex_input_num = (u8) vb_input_desc.size();
            pass_variant._pipeline_input_layout = VertexBufferLayout(vb_input_desc);
            pass_variant._bind_res_infos.clear();
            ShaderReflectionUtils::AppendShaderResources(ref_vs, pass_variant._bind_res_infos, true, EShaderStage::kVertex);
        }
        //parser ps reflecton
        {
            ref_ps->GetDesc(&desc);
            ShaderReflectionUtils::AppendShaderResources(ref_ps, pass_variant._bind_res_infos, true, EShaderStage::kPixel);
        }
        ShaderReflectionUtils::AppendShaderResources(ref_gs, pass_variant._bind_res_infos, true, EShaderStage::kGeometry);
        //parser additon info
        LoadAdditionalShaderReflection(_src_file_path, pass_index, variant_hash);
        //for (auto &p: pass._source_files)
        //    LoadAdditionalShaderReflection(p, pass_index, variant_hash);
    }

    void D3DShader::Bind(RHICommandBuffer *cmd, u16 pass_index, ShaderVariantHash variant_hash)
    {
        Shader::Bind(cmd, pass_index, variant_hash);
    }

    void *D3DShader::GetByteCode(EShaderType type, u16 pass_index, ShaderVariantHash variant_hash)
    {
        switch (type)
        {
            case EShaderType::kVertex:
                return reinterpret_cast<void *>(_pass_elements[pass_index]._variants[variant_hash]._p_vblob.Get());
            case EShaderType::kPixel:
                return reinterpret_cast<void *>(_pass_elements[pass_index]._variants[variant_hash]._p_pblob.Get());
            case EShaderType::kGeometry:
                return reinterpret_cast<void *>(_pass_elements[pass_index]._variants[variant_hash]._p_gblob.Get());
        }
        return nullptr;
    }

    ID3D12RootSignature *D3DShader::GetSignature(u16 pass_index, ShaderVariantHash variant_hash)
    {
        return _pass_elements[pass_index]._variants[variant_hash]._p_sig.Get();
    }

    CpuPayloadUsage D3DShader::GetCpuPayloadUsage() const
    {
        // Published snapshots retain the same blobs as the variant elements. Read only the published side to avoid
        // racing compilation or waiting for an entire compile; shared blob references are counted once.
        std::shared_lock lock(_snapshot_mutex);
        std::set<const ID3DBlob *> blobs;
        auto usage = Shader::GetCpuPayloadUsage();
        const auto add_blob = [&](const ComPtr<ID3DBlob> &blob)
        {
            if (blob != nullptr && blobs.insert(blob.Get()).second) usage.AddBytes(blob->GetBufferSize(), blob->GetBufferSize());
        };
        for (const auto &[key, snapshot] : _graphics_snapshots)
        {
            add_blob(snapshot->_vertex_shader);
            add_blob(snapshot->_pixel_shader);
            add_blob(snapshot->_geometry_shader);
        }
        return usage;
    }

    CpuPayloadUsage D3DComputeShader::GetCpuPayloadUsage() const
    {
        auto usage = ComputeShader::GetCpuPayloadUsage();
        std::lock_guard lock(_ele_lock);
        std::set<const ID3DBlob *> blobs;
        for (const auto &kernel : _elements)
            for (const auto &[variant_hash, variant] : kernel._variants)
            {
                if (variant._p_blob != nullptr && blobs.insert(variant._p_blob.Get()).second)
                {
                    usage.AddBytes(variant._p_blob->GetBufferSize(), variant._p_blob->GetBufferSize());
                }
                usage.AddVector(variant._root_signature_blob);
            }
        return usage;
    }

    Vector<CD3DX12_ROOT_PARAMETER1> &D3DShader::GetRootParameters(u16 pass_index, ShaderVariantHash variant_hash)
    {
        return _pass_elements[pass_index]._variants[variant_hash]._root_parameters;
    }

#pragma endregion

#pragma region D3DComputeShader
    //-------------------------------------------------------------------------------D3DComputeShader---------------------------------------------------------------------------
    D3DComputeShader::D3DComputeShader(const WString &sys_path, Vector<Render::CookedShaderVariant> *cooked,
                                       bool defer_compile) : ComputeShader(sys_path), _cooked(cooked)
    {
        if (_cooked == nullptr)
        {
            if (!defer_compile && !Compile() && Render::ShaderArtifactCache::Get().IsPackageStrict())
                throw std::runtime_error("PACKAGE_SHADER_VARIANT_FAILED: " + ToChar(sys_path));
        }
        else
        {
            for (u16 index = 0; index < _kernels.size(); ++index)
                for (const auto &[variant, value] : _kernels[index]._variants)
                    if (!RHICompileImpl(index, variant, Render::EShaderCompilePolicy::kUseArtifact))
                        throw std::runtime_error("SHADER_COOK_FAILED: " + ToChar(sys_path));
        }
    }

    Render::EShaderVariantState D3DComputeShader::GetKernelVariantCompilationState(Render::ComputeShaderKernelId kernel,
                                                                                 ShaderVariantHash variant_hash) const
    {
        using Render::EShaderVariantState;
        if (!IsKernelValid(kernel)) return EShaderVariantState::kNotReady;
        std::lock_guard lock(_ele_lock);
        const auto &variants = _elements[ResolveKernelIndex(kernel)]._variants;
        const auto variant = variants.find(variant_hash);
        if (variant == variants.end() || !variant->second._pso_future.IsValid()) return EShaderVariantState::kNotReady;
        const auto &future = variant->second._pso_future;
        if (!future.IsReady()) return EShaderVariantState::kCompiling;
        try { future.Get(); return EShaderVariantState::kReady; }
        catch (const std::exception &) { return EShaderVariantState::kError; }
    }

    bool D3DComputeShader::GetKernelVariantArtifactFingerprint(Render::ComputeShaderKernelId kernel,
                                                               ShaderVariantHash variant_hash,
                                                               Render::PsoKey &fingerprint) const
    {
        if (!IsKernelValid(kernel))
            return false;
        const auto kernel_index = ResolveKernelIndex(kernel);
        std::lock_guard lock(_ele_lock);
        const auto variant = _elements[kernel_index]._variants.find(variant_hash);
        if (variant == _elements[kernel_index]._variants.end() || variant->second._p_blob == nullptr ||
            variant->second._root_signature_blob.empty())
            return false;
        fingerprint = variant->second._artifact_fingerprint;
        return true;
    }

    void D3DComputeShader::Bind(RHICommandBuffer *cmd, Render::ComputeShaderKernelId kernel)
    {
        if (!_is_valid || !IsKernelValid(kernel))
        {
            LOG_WARNING("ComputeShader or kernel id is not valid!");
            return;
        }
        const auto kernel_index = ResolveKernelIndex(kernel);
        ComputeShader::Bind(cmd, kernel);
        AL_ASSERT(!_bind_state.empty());
        std::unique_lock lock(_state_mutex);
        auto &cur_state = _bind_state.front();
        if (_variant_state[kernel_index][cur_state._variant_hash] != EShaderVariantState::kReady)
            return;
        auto command_buffer = static_cast<D3DCommandBuffer *>(cmd);
        auto d3dcmd = command_buffer->NativeCmdList();
        auto &d3d_ele = _elements[kernel_index]._variants[cur_state._variant_hash];
        auto &cs_ele = _kernels[kernel_index]._variants[cur_state._variant_hash];
        const auto &pso = d3d_ele._pso_future.Get();
        if (g_engine_config.CaptureRecipe)
            std::call_once(*d3d_ele._recipe_once, [&] { if (d3d_ele._capture_recipe) d3d_ele._capture_recipe(); });
        command_buffer->SetComputePipelineState(pso.Get());
        d3dcmd->SetComputeRootSignature(d3d_ele._p_sig.Get());
        if (d3d_ele._material_sampler_slot != static_cast<u16>(-1))
        {
            command_buffer->SetDescriptorHeap(D3DDescriptorMgr::Get().GetBindHeap(), 1024u);
            d3dcmd->SetComputeRootDescriptorTable(d3d_ele._material_sampler_slot, D3DDescriptorMgr::Get().GetSamplerTable());
        }
        for (u16 i = 0; i <= cur_state._max_bind_slot; i++)
        {
            auto it = std::find_if(cs_ele._bind_res_infos.begin(), cs_ele._bind_res_infos.end(), [&](const auto &it) -> bool
                                   { return it.second._bind_slot == i; });
            if (it != cs_ele._bind_res_infos.end())
            {
                auto &bind_info = it->second;
                auto &view_info = cur_state._bind_params[bind_info._bind_slot];
                GpuResource *bind_res = cur_state._bind_res[bind_info._bind_slot];
                if (bind_res == nullptr)
                    continue;
                if (bind_info._res_type == EBindResDescType::kTexture2D ||
                    bind_info._res_type == EBindResDescType::kCubeMap)
                {
                    auto tex = static_cast<Texture *>(bind_res);
                    u16 view_index = view_info._view_index;
                    if (view_index == static_cast<u16>(-1))
                    {
                        view_index = bind_info._res_type == EBindResDescType::kCubeMap &&
                                     view_info._face == static_cast<u16>(ECubemapFace::kUnknown)
                                         ? Texture::kMainSRVIndex
                                         : tex->CalculateViewIndex(Texture::ETextureViewType::kSRV,
                                                                    static_cast<ECubemapFace>(view_info._face),
                                                                    view_info._mipmap, 0u);
                    }
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._params._texture_binder._sub_res = view_info._sub_res;
                    params._params._texture_binder._view_idx = view_index;
                    params._slot = bind_info._bind_slot;
                    tex->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kUAVTexture2D)
                {
                    auto tex = static_cast<Texture *>(bind_res);
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._params._texture_binder._sub_res = view_info._sub_res;
                    params._params._texture_binder._view_idx = tex->CalculateViewIndex(Texture::ETextureViewType::kUAV, static_cast<ECubemapFace>(view_info._face), view_info._mipmap, 0);
                    params._slot = bind_info._bind_slot;
                    tex->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kTexture3D)
                {
                    auto tex = static_cast<Texture3D *>(bind_res);
                    u16 view_index = view_info._view_index == (u16) -1 ? tex->CalculateViewIndex(Texture::ETextureViewType::kSRV, static_cast<ECubemapFace>(view_info._face), view_info._mipmap, view_info._slice) : view_info._view_index;
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._params._texture_binder._sub_res = view_info._sub_res;
                    params._params._texture_binder._view_idx = view_index;
                    params._slot = bind_info._bind_slot;
                    tex->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kRWTexture3D)
                {
                    auto tex = static_cast<Texture3D *>(bind_res);
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._params._texture_binder._sub_res = view_info._sub_res;
                    params._params._texture_binder._view_idx = tex->CalculateViewIndex(Texture::ETextureViewType::kUAV, static_cast<ECubemapFace>(view_info._face), view_info._mipmap, view_info._slice);
                    params._slot = bind_info._bind_slot;
                    tex->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kRWBuffer)
                {
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._slot = bind_info._bind_slot;
                    params._is_random_access = true;
                    bind_res->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kBuffer)
                {
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._slot = bind_info._bind_slot;
                    bind_res->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kConstBuffer)
                {
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._slot = bind_info._bind_slot;
                    bind_res->Bind(cmd, params);
                }
                else if (bind_info._res_type == EBindResDescType::kAccelerationStructure)
                {
                    BindParams params;
                    params._is_compute_pipeline = true;
                    params._slot = bind_info._bind_slot;
                    bind_res->Bind(cmd, params);
                }
                else
                {
                    AL_ASSERT(false);
                }
            }
        }
        const auto bindless_srv_base = D3DDescriptorMgr::Get().GetBindlessSRVBaseGpuHandle();
        const auto bindless_uav_base = D3DDescriptorMgr::Get().GetBindlessUAVBaseGpuHandle();
        if (d3d_ele._has_bindless_texture2d)
            d3dcmd->SetComputeRootDescriptorTable(d3d_ele._bindless_texture_slot, bindless_srv_base);
        if (d3d_ele._has_bindless_buffer)
            d3dcmd->SetComputeRootDescriptorTable(d3d_ele._bindless_buffer_slot, bindless_srv_base);
        if (d3d_ele._has_bindless_rw_texture2d)
            d3dcmd->SetComputeRootDescriptorTable(d3d_ele._bindless_rw_texture_slot, bindless_uav_base);
        if (d3d_ele._has_bindless_rw_buffer)
            d3dcmd->SetComputeRootDescriptorTable(d3d_ele._bindless_rw_buffer_slot, bindless_uav_base);
        _bind_state.pop();
        //d3dcmd->Dispatch(thread_group_x, thread_group_y, thread_group_z);
    }

    void D3DComputeShader::Bind(RHICommandBuffer *cmd, Render::ComputeShaderKernelId kernel,
                                const Render::ComputeDispatchSnapshot &snapshot)
    {
        if (!_is_valid || !IsKernelValid(kernel) || !snapshot._is_ready)
            return;
        const auto kernel_index = ResolveKernelIndex(kernel);
        auto d3dcmd = static_cast<D3DCommandBuffer *>(cmd);
        auto native_cmd = d3dcmd->NativeCmdList();
        auto &d3d_ele = _elements[kernel_index]._variants[snapshot._variant_hash];
        auto &cs_ele = _kernels[kernel_index]._variants[snapshot._variant_hash];
        const auto &pso = d3d_ele._pso_future.Get();
        if (g_engine_config.CaptureRecipe)
            std::call_once(*d3d_ele._recipe_once, [&] { if (d3d_ele._capture_recipe) d3d_ele._capture_recipe(); });
        d3dcmd->SetComputePipelineState(pso.Get());
        native_cmd->SetComputeRootSignature(d3d_ele._p_sig.Get());
        if (d3d_ele._material_sampler_slot != static_cast<u16>(-1))
        {
            d3dcmd->SetDescriptorHeap(D3DDescriptorMgr::Get().GetBindHeap(), 1024u);
            d3dcmd->NativeCmdList()->SetComputeRootDescriptorTable(d3d_ele._material_sampler_slot, D3DDescriptorMgr::Get().GetSamplerTable());
        }
        for (u16 i = 0u; i < snapshot._entry_count; ++i)
        {
            const auto &entry = snapshot._entries[i];
            auto *resource = GpuResourceRegistry::Get().Resolve(entry._resource);
            if (resource == nullptr && entry._resource_type != EBindResDescType::kConstBufferRaw)
                throw std::invalid_argument("Compute binding snapshot contains a stale resource handle");
            BindParams params;
            params._is_compute_pipeline = true;
            params._slot = entry._slot;
            params._is_random_access = entry._resource_type == EBindResDescType::kRWBuffer;
            if (entry._resource_type == EBindResDescType::kConstBufferRaw)
            {
                if (!D3DCommandBuffer::IsRootViewAddressValid(entry._addi_info._gpu_handle))
                {
                    LOG_ERROR("D3DComputeShader rejected raw constant buffer on slot {} address {:#x}",
                              entry._slot, entry._addi_info._gpu_handle);
                    throw std::invalid_argument("Compute binding snapshot contains an invalid root CBV address");
                }
                native_cmd->SetComputeRootConstantBufferView(entry._slot, entry._addi_info._gpu_handle);
            }
            else if (entry._resource_type == EBindResDescType::kTexture2D ||
                     entry._resource_type == EBindResDescType::kCubeMap)
            {
                auto tex = static_cast<Texture *>(resource);
                params._params._texture_binder._sub_res = entry._sub_res;
                params._params._texture_binder._view_idx = entry._view_index;
                tex->Bind(cmd, params);
            }
            else if (entry._resource_type == EBindResDescType::kUAVTexture2D)
            {
                auto tex = static_cast<Texture *>(resource);
                params._params._texture_binder._sub_res = entry._sub_res;
                params._params._texture_binder._view_idx = entry._view_index;
                tex->Bind(cmd, params);
            }
            else if (entry._resource_type == EBindResDescType::kTexture3D)
            {
                auto tex = static_cast<Texture3D *>(resource);
                params._params._texture_binder._sub_res = entry._sub_res;
                params._params._texture_binder._view_idx = entry._view_index;
                tex->Bind(cmd, params);
            }
            else if (entry._resource_type == EBindResDescType::kRWTexture3D)
            {
                auto tex = static_cast<Texture3D *>(resource);
                params._params._texture_binder._sub_res = entry._sub_res;
                params._params._texture_binder._view_idx = entry._view_index;
                tex->Bind(cmd, params);
            }
            else if (entry._resource_type == EBindResDescType::kRWBuffer || entry._resource_type == EBindResDescType::kBuffer
                     || entry._resource_type == EBindResDescType::kConstBuffer ||
                     entry._resource_type == EBindResDescType::kAccelerationStructure)
            {
                resource->Bind(cmd, params);
            }
            else
            {
                LOG_WARNING("D3DComputeShader skipped unsupported snapshot binding type {} at slot {}",
                            static_cast<u32>(entry._resource_type), entry._slot);
            }
        }
        const auto bindless_srv_base = D3DDescriptorMgr::Get().GetBindlessSRVBaseGpuHandle();
        const auto bindless_uav_base = D3DDescriptorMgr::Get().GetBindlessUAVBaseGpuHandle();
        if (d3d_ele._has_bindless_texture2d)
            native_cmd->SetComputeRootDescriptorTable(d3d_ele._bindless_texture_slot, bindless_srv_base);
        if (d3d_ele._has_bindless_buffer)
            native_cmd->SetComputeRootDescriptorTable(d3d_ele._bindless_buffer_slot, bindless_srv_base);
        if (d3d_ele._has_bindless_rw_texture2d)
            native_cmd->SetComputeRootDescriptorTable(d3d_ele._bindless_rw_texture_slot, bindless_uav_base);
        if (d3d_ele._has_bindless_rw_buffer)
            native_cmd->SetComputeRootDescriptorTable(d3d_ele._bindless_rw_buffer_slot, bindless_uav_base);
    }


    void D3DComputeShader::LoadReflectionInfo(ID3D12ShaderReflection *p_reflect, u16 kernel_index, ShaderVariantHash variant_hash)
    {
        auto &cs_ele = _kernels[kernel_index]._variants[variant_hash];
        cs_ele._temp_bind_res_infos.clear();
        p_reflect->GetThreadGroupSize(&_kernels[kernel_index]._thread_num.x, &_kernels[kernel_index]._thread_num.y, &_kernels[kernel_index]._thread_num.z);
        ShaderReflectionUtils::AppendShaderResources(p_reflect, cs_ele._temp_bind_res_infos, true, EShaderStage::kCompute);
    }
    //https://rtarun9.github.io/blogs/shader_reflection/#reflecting-input-parameters
    void D3DComputeShader::LoadAdditionalShaderReflection(const WString &sys_path, u16 kernel_index, ShaderVariantHash variant_hash)
    {
        using namespace std;
        namespace su = StringUtils;
        namespace fs = std::filesystem;
        ifstream src(sys_path, ios::in);
        string line;
        vector<string> lines;
        List<WString> cur_file_head_files{};
        WString parent_path = su::SubStrRange(_src_file_path, 0, _src_file_path.find_last_of(L"/"));
        auto &cur_kernel = _kernels[kernel_index]._variants[variant_hash];
        bool is_in_cbuf_scope = false;
        while (getline(src, line))
        {
            line = su::Trim(line);
            if (su::BeginWith(line, "//"))
            {
                lines.emplace_back(line);
                continue;
            }
            if (su::BeginWith(line, "CBUFFER_START"))
                is_in_cbuf_scope = true;
            if (su::BeginWith(line, "CBUFFER_END") && is_in_cbuf_scope)
                is_in_cbuf_scope = false;
            ParserBindResourceAddiInfo(_kernels[kernel_index]._variants[variant_hash]._temp_bind_res_infos, line, is_in_cbuf_scope);
            lines.emplace_back(line);
        }
        src.close();
        fs::path src_path(sys_path);
        fs::path pwd = src_path.parent_path();
        for (auto &head_file: cur_file_head_files)
        {
            fs::path temp = pwd;
            temp.append(head_file);
            LoadAdditionalShaderReflection(temp.wstring(), kernel_index, variant_hash);
        }
    }

    bool D3DComputeShader::RHICompileImpl(u16 kernel_index, ShaderVariantHash variant_hash,
                                           Render::EShaderCompilePolicy policy)
    {
        const bool is_load_cache = _cooked == nullptr && policy == Render::EShaderCompilePolicy::kUseArtifact;
        const auto compile_mode = _cooked != nullptr ? Render::EShaderCompileMode::kRelease : Render::kRuntimeShaderCompileMode;
        if (kernel_index >= _kernels.size())
            return false;
        {
            std::lock_guard<std::mutex> lock(_ele_lock);
            if (kernel_index >= _elements.size())
                _elements.resize(kernel_index + 1);
        }
        auto &cur_variant = _kernels[kernel_index]._variants[variant_hash];
        const bool is_inline_ray_tracing = cur_variant._active_keywords.contains("AL_RAY_QUERY_DXR_INLINE");
        if (_cooked == nullptr && is_inline_ray_tracing && !GraphicsContext::Get().IsInlineRayTracingSupported())
        {
            LOG_INFO("Skip unsupported inline DXR compute variant shader={} kernel={} variant={}",
                     ToChar(_src_file_path), kernel_index, variant_hash);
            return true;
        }
        const auto macros = ConstructVariantMarcos(cur_variant._active_keywords);
        const String shader_model = is_inline_ray_tracing ? RenderConstants::kCSModel_6_5
                                                          : RenderConstants::kCSModel_6_1;
        const String artifact_shader_model = is_inline_ray_tracing ? "cs6.5" : "cs6.1";
        const auto key = BuildShaderArtifactKey(Render::EShaderArtifactType::kCompute, _src_file_path,
                                                _kernels[kernel_index]._name, kernel_index, variant_hash,
                                                artifact_shader_model, macros, compile_mode);
        auto &artifact_cache = Render::ShaderArtifactCache::Get();
        Render::ComputeShaderVariantArtifact artifact;
        Render::EShaderArtifactInvalidReason reason = Render::EShaderArtifactInvalidReason::kNone;
        if (_cooked != nullptr && artifact_cache.Load(key, artifact, &reason))
            return ExportCookedArtifact(key, artifact, *_cooked);
        if (is_load_cache && artifact_cache.Load(key, artifact, &reason) && HydrateComputeVariant(kernel_index, variant_hash, artifact))
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ComputeShaderVariant READY shader={} kernel={} variant={} source=artifact reason={}",
                     ToChar(_src_file_path), kernel_index, variant_hash,
                     Render::ShaderArtifactInvalidReasonToString(reason));
            return true;
        }
        if (artifact_cache.IsPackageStrict())
            throw std::runtime_error("PACKAGE_SHADER_VARIANT_MISSING_OR_CORRUPT: " + key._source_path + ":" + key._pass_or_kernel_name + ":" + std::to_string(variant_hash));
        if (is_load_cache && artifact_cache.WaitForCompile(key) &&
            artifact_cache.Load(key, artifact, &reason) && HydrateComputeVariant(kernel_index, variant_hash, artifact))
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ComputeShaderVariant READY shader={} kernel={} variant={} source=artifact reason={}",
                     ToChar(_src_file_path), kernel_index, variant_hash,
                     Render::ShaderArtifactInvalidReasonToString(reason));
            return true;
        }

        artifact_cache.BeginCompile(key);
        bool succeed = false;
        bool used_artifact = false;
        try
        {
            if (is_load_cache && artifact_cache.Load(key, artifact, &reason) && HydrateComputeVariant(kernel_index, variant_hash, artifact))
            {
                succeed = true;
                used_artifact = true;
            }
            else
            {
                ComPtr<ID3DBlob> tmp_blob;
                ComPtr<ID3D12ShaderReflection> tmp_reflection;
                std::set<WString> dependency_files = cur_variant._all_dep_file_pathes;
                bool compile_succeed = false;
#ifdef SHADER_DXC
                compile_succeed = CreateFromFileDXC(_src_file_path, _kernels[kernel_index]._name,
                                                    shader_model, macros, tmp_blob, tmp_reflection,
                                                    dependency_files, false, compile_mode);
#else
                if (!is_inline_ray_tracing)
                    compile_succeed = CreateFromFileFXC(_src_file_path, _kernels[kernel_index]._name,
                                                        RenderConstants::kCSModel_5_0, macros, tmp_blob, tmp_reflection,
                                                        dependency_files, false);
#endif
                if (compile_succeed && tmp_reflection != nullptr)
                {
                    cur_variant._all_dep_file_pathes = Render::NormalizeShaderDependencyPaths(dependency_files);
                    Render::ComputeShaderVariantArtifact new_artifact;
                    {
                        // Publish the blob, signature and cached identity together; failed compilation leaves the old variant intact.
                        std::lock_guard lock(_ele_lock);
                        _elements[kernel_index]._variants[variant_hash] = D3DVariantElement();
                        _elements[kernel_index]._variants[variant_hash]._p_blob = tmp_blob;
                        LoadReflectionInfo(tmp_reflection.Get(), kernel_index, variant_hash);
                        LoadAdditionalShaderReflection(_src_file_path, kernel_index, variant_hash);
                        GenerateInternalPSO(kernel_index, variant_hash, &new_artifact._root_signature_blob);
                        _elements[kernel_index]._variants[variant_hash]._root_signature_blob = new_artifact._root_signature_blob;
                        _elements[kernel_index]._variants[variant_hash]._artifact_fingerprint = HashComputeArtifactIdentity(
                            new_artifact._root_signature_blob, {static_cast<const u8 *>(tmp_blob->GetBufferPointer()), tmp_blob->GetBufferSize()},
                            _kernels[kernel_index]._thread_num);
                        cur_variant._binding_layout = Render::BuildShaderBindingLayout(
                            cur_variant._bind_res_infos, static_cast<u32>(variant_hash));
                        BuildComputeArtifact(kernel_index, variant_hash, key, new_artifact);
                    }
                    artifact_cache.Store(key, new_artifact);
                    if (_cooked != nullptr && !ExportCookedArtifact(key, new_artifact, *_cooked))
                        throw std::runtime_error("SHADER_COOK_SERIALIZE_FAILED");
                    ++artifact_cache.Stats()._compiled_variant_count;
                    succeed = _is_valid;
                }
            }
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Compile compute shader {} failed: {}", ToChar(_src_file_path), error.what());
        }
        artifact_cache.EndCompile(key);
        if (succeed)
        {
            LOG_MODULE_DEBUG(ELogModule::kShader, "ComputeShaderVariant READY shader={} kernel={} variant={} source={} reason={}",
                      ToChar(_src_file_path), kernel_index, variant_hash, used_artifact ? "artifact" : "compile",
                      Render::ShaderArtifactInvalidReasonToString(reason));
        }
        return succeed;
    }

    bool D3DComputeShader::HydrateComputeVariant(u16 kernel_index, ShaderVariantHash variant_hash,
                                                const Render::ComputeShaderVariantArtifact &artifact)
    {
        if (artifact._compute_shader._byte_code.empty() || artifact._root_signature_blob.empty())
            return false;
        std::lock_guard lock(_ele_lock);
        auto &kernel_variant = _kernels[kernel_index]._variants[variant_hash];
        auto &d3d_variant = _elements[kernel_index]._variants[variant_hash];
        ShaderReflectionResourceMap hydrated_bindings;
        HydrateBindingMap(artifact._bindings, hydrated_bindings);
        ShaderReflectionUtils::ValidateNativeBindingLayout(artifact._root_signature_blob, hydrated_bindings, GetStaticSamplers());
        d3d_variant = D3DVariantElement();
        d3d_variant._root_signature_blob = artifact._root_signature_blob;
        d3d_variant._p_blob = CreateBlobFromBytes(artifact._compute_shader._byte_code);
        d3d_variant._p_sig = D3DRootSignaturePool::Get().GetOrCreate(artifact._root_signature_blob);
        if (d3d_variant._p_blob == nullptr || d3d_variant._p_sig == nullptr)
            return false;
        kernel_variant._bind_res_infos.swap(hydrated_bindings);
        _kernels[kernel_index]._thread_num = artifact._thread_group_size;
        d3d_variant._artifact_fingerprint = HashComputeArtifactIdentity(
            artifact._root_signature_blob, artifact._compute_shader._byte_code, artifact._thread_group_size);
        kernel_variant._binding_layout = Render::BuildShaderBindingLayout(
            kernel_variant._bind_res_infos, static_cast<u32>(variant_hash));
        kernel_variant._temp_bind_res_infos.clear();
        kernel_variant._all_dep_file_pathes.clear();
        for (const auto &dependency : artifact._dependencies)
            kernel_variant._all_dep_file_pathes.insert(Render::NormalizeShaderDependencyPath(dependency._path));
        for (const auto &binding : artifact._bindings)
        {
            if (binding._name == "g_material_samplers")
                d3d_variant._material_sampler_slot = binding._bind_slot;
            else if (binding._name == "g_bindless_texture2d")
            {
                d3d_variant._has_bindless_texture2d = true;
                d3d_variant._bindless_texture_slot = binding._bind_slot;
            }
            else if (binding._name == "g_bindless_buffer")
            {
                d3d_variant._has_bindless_buffer = true;
                d3d_variant._bindless_buffer_slot = binding._bind_slot;
            }
            else if (binding._name == "g_bindless_rw_texture2d")
            {
                d3d_variant._has_bindless_rw_texture2d = true;
                d3d_variant._bindless_rw_texture_slot = binding._bind_slot;
            }
            else if (binding._name == "g_bindless_rw_buffer")
            {
                d3d_variant._has_bindless_rw_buffer = true;
                d3d_variant._bindless_rw_buffer_slot = binding._bind_slot;
            }
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
        pso_desc.pRootSignature = d3d_variant._p_sig.Get();
        pso_desc.CS = {d3d_variant._p_blob->GetBufferPointer(), d3d_variant._p_blob->GetBufferSize()};
        auto &context = static_cast<D3DContext &>(GraphicsContext::Get());
        const auto compute_key = D3DPipelineCache::MakeComputeKey(artifact._root_signature_blob,
            artifact._compute_shader._byte_code, pso_desc.NodeMask, pso_desc.Flags);
        d3d_variant._pso_future = QueueComputePso(context, d3d_variant._p_blob, d3d_variant._p_sig,
            compute_key, _src_file_path, _kernels[kernel_index]._name, variant_hash, kernel_variant._bind_res_infos);
        _is_valid = true;
        d3d_variant._capture_recipe = [uri = ResolveComputeRecipeUri(_src_file_path, this), name = _kernels[kernel_index]._name,
            kernel_index, variant_hash, keywords = kernel_variant._active_keywords, artifact, compute_key]
        {
            CaptureComputeRecipe(uri, name, kernel_index, variant_hash, keywords, artifact._root_signature_blob,
                                 artifact._compute_shader._byte_code, artifact._thread_group_size, compute_key);
        };
        return true;
    }

    void D3DComputeShader::BuildComputeArtifact(u16 kernel_index, ShaderVariantHash variant_hash,
                                                const Render::ShaderArtifactKey &key,
                                                Render::ComputeShaderVariantArtifact &artifact) const
    {
        const auto &kernel_variant = _kernels[kernel_index]._variants.at(variant_hash);
        const auto &element = _elements[kernel_index]._variants.at(variant_hash);
        artifact._header._type = Render::EShaderArtifactType::kCompute;
        artifact._header._artifact_key = key.Hash();
        artifact._compute_shader._byte_code.assign(static_cast<const u8 *>(element._p_blob->GetBufferPointer()),
                                                   static_cast<const u8 *>(element._p_blob->GetBufferPointer()) + element._p_blob->GetBufferSize());
        artifact._thread_group_size = _kernels[kernel_index]._thread_num;
        for (const auto &[name, info] : kernel_variant._bind_res_infos)
            artifact._bindings.emplace_back(MakeBindingArtifact(name, info));
        std::set<WString> dependency_files = kernel_variant._all_dep_file_pathes;
        dependency_files.insert(_src_file_path);
        AppendArtifactDependencies(dependency_files, artifact._dependencies);
        MoveSourceDependencyFirst(_src_file_path, artifact._dependencies);
        artifact._root_signature_hash = Render::HashArtifactBytes(artifact._root_signature_blob);
    }

    void D3DComputeShader::GenerateInternalPSO(u16 kernel_index, ShaderVariantHash variant_hash,
                                                Vector<u8> *serialized_signature)
    {
        D3D12_FEATURE_DATA_ROOT_SIGNATURE featureData = {};
        featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_1;
        auto device = _cooked == nullptr ? static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice() : nullptr;
        if (device != nullptr && FAILED(device->CheckFeatureSupport(D3D12_FEATURE_ROOT_SIGNATURE, &featureData, sizeof(featureData))))
        {
            featureData.HighestVersion = D3D_ROOT_SIGNATURE_VERSION_1_0;
        }
        CD3DX12_DESCRIPTOR_RANGE1 ranges[32]{};
        CD3DX12_ROOT_PARAMETER1 rootParameters[32]{};
        int cbuf_mask = 0, texture_count = 0;
        u8 root_param_index = 0;
        auto &cs_ele = _kernels[kernel_index]._variants[variant_hash];
        auto &d3d_ele = _elements[kernel_index]._variants[variant_hash];
        ShaderReflectionUtils::ValidateRootBindings(cs_ele._temp_bind_res_infos);
        auto append_bindless_table = [&](const char* resource_name, D3D12_DESCRIPTOR_RANGE_TYPE range_type, u32 capacity, bool& has_bindless, u16& bindless_slot)
        {
            auto bindless_it = std::find_if(cs_ele._temp_bind_res_infos.begin(), cs_ele._temp_bind_res_infos.end(), [resource_name](auto it) -> bool
            {
                return it.second._name == resource_name;
            });
            if (bindless_it == cs_ele._temp_bind_res_infos.end())
                return;

            rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
            ranges[root_param_index].Init(range_type,
                                          capacity,
                                          bindless_it->second._res_slot,
                                          bindless_it->second._register_space,
                                          range_type == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER ? D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE :
                                          D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
            bindless_it->second._bind_slot = root_param_index;
            has_bindless = true;
            bindless_slot = root_param_index;
            ++root_param_index;
        };
        d3d_ele._has_bindless_texture2d = false;
        d3d_ele._has_bindless_buffer = false;
        d3d_ele._has_bindless_rw_texture2d = false;
        d3d_ele._has_bindless_rw_buffer = false;
        d3d_ele._bindless_texture_slot = static_cast<u16>(-1);
        d3d_ele._bindless_buffer_slot = static_cast<u16>(-1);
        d3d_ele._bindless_rw_texture_slot = static_cast<u16>(-1);
        d3d_ele._material_sampler_slot = static_cast<u16>(-1);
        d3d_ele._bindless_rw_buffer_slot = static_cast<u16>(-1);
        bool has_material_samplers = false;
        append_bindless_table("g_material_samplers", D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, D3DDescriptorMgr::kSamplerCapacity, has_material_samplers, d3d_ele._material_sampler_slot);
        append_bindless_table("g_bindless_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GPUVisibleDescriptorAllocator::kBindlessSRVCapacity, d3d_ele._has_bindless_texture2d, d3d_ele._bindless_texture_slot);
        append_bindless_table("g_bindless_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_SRV, GPUVisibleDescriptorAllocator::kBindlessSRVCapacity, d3d_ele._has_bindless_buffer, d3d_ele._bindless_buffer_slot);
        append_bindless_table("g_bindless_rw_texture2d", D3D12_DESCRIPTOR_RANGE_TYPE_UAV, GPUVisibleDescriptorAllocator::kBindlessUAVCapacity, d3d_ele._has_bindless_rw_texture2d, d3d_ele._bindless_rw_texture_slot);
        append_bindless_table("g_bindless_rw_buffer", D3D12_DESCRIPTOR_RANGE_TYPE_UAV, GPUVisibleDescriptorAllocator::kBindlessUAVCapacity, d3d_ele._has_bindless_rw_buffer, d3d_ele._bindless_rw_buffer_slot);
        for (auto it = cs_ele._temp_bind_res_infos.begin(); it != cs_ele._temp_bind_res_infos.end(); it++)
        {
            auto &desc = it->second;
            if (desc._name == "g_material_samplers" || desc._name == "g_bindless_texture2d" || desc._name == "g_bindless_buffer" || desc._name == "g_bindless_rw_texture2d" || desc._name == "g_bindless_rw_buffer")
                continue;
            if (desc._res_type == EBindResDescType::kTexture2D ||
                desc._res_type == EBindResDescType::kCubeMap ||
                desc._res_type == EBindResDescType::kTexture3D)
            {
                ++texture_count;
                ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                desc._bind_slot = root_param_index;
                ++root_param_index;
            }
            else if (desc._res_type == EBindResDescType::kBuffer ||
                     desc._res_type == EBindResDescType::kAccelerationStructure)
            {
                ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                desc._bind_slot = root_param_index;
                ++root_param_index;
            }
            else if (desc._res_type == EBindResDescType::kUAVTexture2D || desc._res_type == EBindResDescType::kRWTexture3D)
            {
                ++texture_count;
                ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                desc._bind_slot = root_param_index;
                ++root_param_index;
            }
            else if (desc._res_type == EBindResDescType::kRWBuffer)
            {
                ranges[root_param_index].Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, desc._res_slot, desc._register_space, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
                rootParameters[root_param_index].InitAsDescriptorTable(1, &ranges[root_param_index]);
                desc._bind_slot = root_param_index;
                ++root_param_index;
            }
            else if (desc._res_type == EBindResDescType::kConstBuffer)
            {
                rootParameters[root_param_index].InitAsConstantBufferView(desc._res_slot, desc._register_space);
                desc._bind_slot = root_param_index;
                ++root_param_index;
            }
        }
        auto &sig = d3d_ele._p_sig;


        auto &samplers = GetStaticSamplers();
        D3D12_ROOT_SIGNATURE_FLAGS rootSignatureFlags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDesc;
        rootSignatureDesc.Init_1_1(root_param_index, rootParameters, static_cast<u32>(samplers.size()), samplers.data(), rootSignatureFlags);
        ComPtr<ID3DBlob> signature;
        ComPtr<ID3DBlob> error;

        if (SUCCEEDED(D3DX12SerializeVersionedRootSignature(&rootSignatureDesc, featureData.HighestVersion, &signature, &error)))
        {
            Vector<u8> signature_bytes(signature->GetBufferSize());
            std::memcpy(signature_bytes.data(), signature->GetBufferPointer(), signature_bytes.size());
            ShaderReflectionUtils::ValidateNativeBindingLayout(signature_bytes, cs_ele._temp_bind_res_infos, samplers);
            if (serialized_signature != nullptr)
                *serialized_signature = signature_bytes;
            if (_cooked == nullptr)
                sig = D3DRootSignaturePool::Get().GetOrCreate(signature_bytes);
            if (_cooked == nullptr && sig == nullptr)
            {
                _is_valid = false;
                return;
            }
            D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
            pso_desc.pRootSignature = sig.Get();
            pso_desc.CS = {d3d_ele._p_blob->GetBufferPointer(), d3d_ele._p_blob->GetBufferSize()};
            pso_desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
            bool pso_succeeded = _cooked != nullptr;
            Vector<u8> bytecode;
            PsoKey compute_key{};
            if (_cooked == nullptr)
            {
                bytecode.resize(d3d_ele._p_blob->GetBufferSize());
                std::memcpy(bytecode.data(), d3d_ele._p_blob->GetBufferPointer(), bytecode.size());
                compute_key = D3DPipelineCache::MakeComputeKey(signature_bytes, bytecode, pso_desc.NodeMask, pso_desc.Flags);
                d3d_ele._pso_future = QueueComputePso(static_cast<D3DContext &>(GraphicsContext::Get()),
                    d3d_ele._p_blob, sig, compute_key, _src_file_path, _kernels[kernel_index]._name, variant_hash, cs_ele._temp_bind_res_infos);
                pso_succeeded = true;
            }
            if (pso_succeeded)
            {
                std::unordered_map<String, ShaderBindResourceInfo> cbuffer_bind_info;
                u16 cbuffer_count = 0;
                auto cb_iter = std::find_if(cs_ele._temp_bind_res_infos.begin(), cs_ele._temp_bind_res_infos.end(), [this](auto it) -> bool
                                            {
					auto& desc = it.second;
					return desc._res_type == EBindResDescType::kConstBuffer && desc._name != RenderConstants::kCBufNamePerScene & desc._name != RenderConstants::kCBufNamePerCamera; });
                if (cb_iter != cs_ele._temp_bind_res_infos.end())
                {
                    _internal_cbuf_name = cb_iter->second._name;
                }
                for (auto it = cs_ele._temp_bind_res_infos.begin(); it != cs_ele._temp_bind_res_infos.end(); it++)
                {
                    //临时方案，kCBufNameSceneState外部创建
                    if (it->second._res_type & EBindResDescType::kCBufferAttribute && it->second._p_root_cbuf->_name != RenderConstants::kCBufNamePerScene && it->second._p_root_cbuf->_name != RenderConstants::kCBufNamePerCamera)
                    {
                        cbuffer_bind_info.insert(std::make_pair(it->first, it->second));
                    }
                }
                //这里暂时只支持一个cbuffer，以后按需修改
                auto cbuf_it = std::find_if(cs_ele._temp_bind_res_infos.begin(), cs_ele._temp_bind_res_infos.end(), [this](auto it)
                                            {
					auto& desc = it.second;
					return desc._res_type == EBindResDescType::kConstBuffer; });
                if (cbuf_it != cs_ele._temp_bind_res_infos.end())
                {
                    for (auto it = cbuffer_bind_info.begin(); it != cbuffer_bind_info.end(); it++)
                    {
                        auto old_variable_it = cs_ele._bind_res_infos.find(it->first);
                        if (old_variable_it != cs_ele._bind_res_infos.end() && old_variable_it->second._res_type & EBindResDescType::kCBufferAttribute)
                        {
                            const u32 destination_offset = ShaderBindResourceInfo::GetVariableOffset(it->second);
                            const u32 source_offset = ShaderBindResourceInfo::GetVariableOffset(old_variable_it->second);
                            const u32 copy_size = (std::min)(ShaderBindResourceInfo::GetVariableSize(it->second),
                                                            ShaderBindResourceInfo::GetVariableSize(old_variable_it->second));
                            if (destination_offset + ShaderBindResourceInfo::GetVariableSize(it->second) <= ComputeShader::kCBufferSize &&
                                source_offset + copy_size <= ComputeShader::kCBufferSize)
                                memcpy(_cbuf_data + destination_offset, _cache_cbuf_data + source_offset, copy_size);
                        }
                    }
                }
                cs_ele._bind_res_infos = std::move(cs_ele._temp_bind_res_infos);
                _is_valid = true;
                if (_cooked == nullptr)
                    d3d_ele._capture_recipe = [uri = ResolveComputeRecipeUri(_src_file_path, this), name = _kernels[kernel_index]._name,
                        kernel_index, variant_hash, keywords = _kernels[kernel_index]._variants.at(variant_hash)._active_keywords,
                        signature_bytes, bytecode, group_size = _kernels[kernel_index]._thread_num, compute_key]
                    {
                        CaptureComputeRecipe(uri, name, kernel_index, variant_hash, keywords, signature_bytes, bytecode, group_size, compute_key);
                    };
            }
            else
                _is_valid = false;
        }
        else
        {
            _is_valid = false;
            LOG_ERROR(L"Create compute shader {} failed when generate internal pso!", _src_file_path);
        }
    }
#pragma endregion
    //-------------------------------------------------------------------------------D3DComputeShader---------------------------------------------------------------------------
}// namespace Ailu::RHI::DX12
