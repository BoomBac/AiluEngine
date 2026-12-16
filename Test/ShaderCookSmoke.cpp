#include "Framework/Common/StringConversion.h"
#include "BuildPipeline/ShaderCook.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "RHI/DX12/D3DShaderCompiler.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/ShaderArtifactCache.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <iterator>
#include <Windows.h>

using namespace Ailu;
namespace fs = std::filesystem;

static void Require(bool value, const char *message)
{
    if (!value) throw std::runtime_error(message);
}

static void Write(const fs::path &path, const String &text)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    Require(static_cast<bool>(output << text), "write fixture");
}

static String Read(const fs::path &path)
{
    std::ifstream input(path, std::ios::binary);
    Require(static_cast<bool>(input), "read fixture");
    return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

struct ReflectedMemberLayout
{
    const char *_name;
    u32 _offset;
};

static u32 ReflectedTypeSize(ID3D12ShaderReflectionType *type)
{
    Require(type != nullptr, "reflection type exists");
    D3D12_SHADER_TYPE_DESC desc{};
    Require(SUCCEEDED(type->GetDesc(&desc)), "read reflection type description");
    if (desc.Class == D3D_SVC_STRUCT)
    {
        u32 size = 0u;
        for (u32 index = 0u; index < desc.Members; ++index)
        {
            auto *member_type = type->GetMemberTypeByIndex(index);
            D3D12_SHADER_TYPE_DESC member_desc{};
            Require(member_type != nullptr && SUCCEEDED(member_type->GetDesc(&member_desc)), "read reflected struct member");
            size = std::max(size, member_desc.Offset + ReflectedTypeSize(member_type));
        }
        return size;
    }

    const u32 scalar_size = desc.Type == D3D_SVT_DOUBLE || desc.Type == D3D_SVT_INT64 || desc.Type == D3D_SVT_UINT64 ? 8u : 4u;
    const u32 rows = std::max(1u, static_cast<u32>(desc.Rows));
    const u32 columns = std::max(1u, static_cast<u32>(desc.Columns));
    const u32 elements = std::max(1u, desc.Elements);
    return scalar_size * rows * columns * elements;
}

static void CheckStructuredBufferLayout(ID3D12ShaderReflection *reflection, ID3D12ShaderReflectionConstantBuffer *layout_buffer,
                                        const char *resource_name, const char *layout_variable_name, u32 expected_stride,
                                        std::initializer_list<ReflectedMemberLayout> expected_members)
{
    D3D12_SHADER_INPUT_BIND_DESC binding{};
    Require(SUCCEEDED(reflection->GetResourceBindingDescByName(resource_name, &binding)), "reflect structured buffer binding");
    Require(binding.Type == D3D_SIT_STRUCTURED, "resource is a StructuredBuffer");

    // DXC resource bindings expose the StructuredBuffer kind but not its template type through this reflection API.
    // Reflect the same HLSL record type as a cbuffer member; these records are 16-byte packed, so the final member end
    // reconstructs the StructuredBuffer element stride while the resource descriptor confirms its GPU use.
    auto *layout_variable = layout_buffer->GetVariableByName(layout_variable_name);
    Require(layout_variable != nullptr, "reflected ABI layout variable exists");
    auto *element_type = layout_variable->GetType();
    Require(element_type != nullptr, "reflected ABI element type exists");

    D3D12_SHADER_TYPE_DESC element_desc{};
    Require(SUCCEEDED(element_type->GetDesc(&element_desc)), "read reflected ABI element type");
    Require(element_desc.Class == D3D_SVC_STRUCT && element_desc.Members == expected_members.size(),
            "structured buffer reflected member count matches CPU ABI");
    const u32 reflected_stride = ReflectedTypeSize(element_type);
    Require(reflected_stride == expected_stride, "reflected structured buffer stride matches CPU sizeof");

    u32 member_index = 0u;
    for (const auto &expected_member : expected_members)
    {
        auto *member_type = element_type->GetMemberTypeByIndex(member_index);
        D3D12_SHADER_TYPE_DESC member_desc{};
        Require(member_type != nullptr && SUCCEEDED(member_type->GetDesc(&member_desc)), "read structured member layout");
        Require(String(element_type->GetMemberTypeName(member_index)) == expected_member._name, "reflected member order matches CPU ABI");
        Require(member_desc.Offset == expected_member._offset, "reflected member offset matches CPU ABI");
        ++member_index;
    }
    std::cout << "ABI " << resource_name << " reflected_record_size=" << reflected_stride << '\n';
}

static void VerifyFeatureStructuredBufferLayouts(const fs::path &engine_root)
{
    const fs::path source_path = engine_root / "feature_abi.hlsl";
    Write(source_path, "#include \"ShaderFeatureInterop.h\"\n"
        "StructuredBuffer<PrimitiveGIData> g_primitive_gi : register(t0);\n"
        "StructuredBuffer<StaticDiffuseProbeGroupData> g_probe_groups : register(t1);\n"
        "StructuredBuffer<StaticDiffuseProbeSHData> g_probe_sh : register(t2);\n"
        "StructuredBuffer<UnifiedLightData> g_unified_lights : register(t3);\n"
        "StructuredBuffer<UnifiedLightBufferConfig> g_unified_config : register(t4);\n"
        "StructuredBuffer<UnifiedLightSamplingData> g_unified_sampling : register(t5);\n"
        "cbuffer FeatureLayout : register(b0)\n"
        "{\n"
        "    PrimitiveGIData g_layout_primitive_gi;\n"
        "    StaticDiffuseProbeGroupData g_layout_probe_groups;\n"
        "    StaticDiffuseProbeSHData g_layout_probe_sh;\n"
        "    UnifiedLightData g_layout_unified_lights;\n"
        "    UnifiedLightBufferConfig g_layout_unified_config;\n"
        "    UnifiedLightSamplingData g_layout_unified_sampling;\n"
        "};\n"
        "RWStructuredBuffer<uint> g_output : register(u0);\n"
        "[numthreads(1, 1, 1)] void CS(uint3 id : SV_DispatchThreadID)\n"
        "{\n"
        "    float value = g_primitive_gi[0]._sh[0].x + g_layout_primitive_gi._sh[0].x;\n"
        "    value += g_probe_groups[0]._position.x + g_layout_probe_groups._position.x;\n"
        "    value += g_probe_sh[0]._sh[0].x + g_layout_probe_sh._sh[0].x;\n"
        "    value += g_unified_lights[0]._radiance.x + g_layout_unified_lights._radiance.x;\n"
        "    value += g_unified_config[0]._light_count + g_layout_unified_config._light_count;\n"
        "    value += g_unified_sampling[0]._pmf + g_layout_unified_sampling._pmf;\n"
        "    g_output[id.x] = asuint(value);\n"
        "}\n");

    RHI::DX12::D3DShaderCompileDesc desc{};
    desc._filename = source_path;
    desc._entry_point = "CS";
    desc._target = "cs_6_6";
    desc._is_load_cache = false;
    RHI::DX12::D3DShaderCompileOutput output{};
    Require(RHI::DX12::CompileDxcStage(desc, output), "compile feature ABI reflection shader");
    Require(output._shader_reflection != nullptr, "DXC returned shader reflection");
    auto *layout_buffer = output._shader_reflection->GetConstantBufferByName("FeatureLayout");
    Require(layout_buffer != nullptr, "DXC reflected the FeatureLayout cbuffer");

    using namespace Ailu::Render;
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_primitive_gi", "g_layout_primitive_gi", sizeof(PrimitiveGIData),
        {{"_sh", static_cast<u32>(offsetof(PrimitiveGIData, _sh))}});
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_probe_groups", "g_layout_probe_groups", sizeof(StaticDiffuseProbeGroupData),
        {{"_position", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _position))},
         {"_probe_offset", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _probe_offset))},
         {"_size", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _size))},
         {"_probe_count_x", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _probe_count_x))},
         {"_origin", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _origin))},
         {"_probe_count_y", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _probe_count_y))},
         {"_spacing", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _spacing))},
         {"_probe_count_z", static_cast<u32>(offsetof(StaticDiffuseProbeGroupData, _probe_count_z))}});
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_probe_sh", "g_layout_probe_sh", sizeof(StaticDiffuseProbeSHData),
        {{"_sh", static_cast<u32>(offsetof(StaticDiffuseProbeSHData, _sh))}});
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_unified_lights", "g_layout_unified_lights", sizeof(UnifiedLightData),
        {{"_type", static_cast<u32>(offsetof(UnifiedLightData, _type))},
         {"_flags", static_cast<u32>(offsetof(UnifiedLightData, _flags))},
         {"_shadow_index", static_cast<u32>(offsetof(UnifiedLightData, _shadow_index))},
         {"_emissive_map", static_cast<u32>(offsetof(UnifiedLightData, _emissive_map))},
         {"_radiance", static_cast<u32>(offsetof(UnifiedLightData, _radiance))},
         {"_range", static_cast<u32>(offsetof(UnifiedLightData, _range))},
         {"_position", static_cast<u32>(offsetof(UnifiedLightData, _position))},
         {"_source_radius", static_cast<u32>(offsetof(UnifiedLightData, _source_radius))},
         {"_direction", static_cast<u32>(offsetof(UnifiedLightData, _direction))},
         {"_spot_angle_scale", static_cast<u32>(offsetof(UnifiedLightData, _spot_angle_scale))},
         {"_shape_u", static_cast<u32>(offsetof(UnifiedLightData, _shape_u))},
         {"_spot_angle_offset", static_cast<u32>(offsetof(UnifiedLightData, _spot_angle_offset))},
         {"_shape_v", static_cast<u32>(offsetof(UnifiedLightData, _shape_v))},
         {"_tri_index", static_cast<u32>(offsetof(UnifiedLightData, _tri_index))},
         {"_shadow_params", static_cast<u32>(offsetof(UnifiedLightData, _shadow_params))}});
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_unified_config", "g_layout_unified_config", sizeof(UnifiedLightBufferConfig),
        {{"_light_count", static_cast<u32>(offsetof(UnifiedLightBufferConfig, _light_count))},
         {"_finite_light_count", static_cast<u32>(offsetof(UnifiedLightBufferConfig, _finite_light_count))},
         {"_triangle_light_count", static_cast<u32>(offsetof(UnifiedLightBufferConfig, _triangle_light_count))},
         {"_sampling_table_count", static_cast<u32>(offsetof(UnifiedLightBufferConfig, _sampling_table_count))}});
    CheckStructuredBufferLayout(output._shader_reflection.Get(), layout_buffer, "g_unified_sampling", "g_layout_unified_sampling", sizeof(UnifiedLightSamplingData),
        {{"_pmf", static_cast<u32>(offsetof(UnifiedLightSamplingData, _pmf))},
         {"_alias_probability", static_cast<u32>(offsetof(UnifiedLightSamplingData, _alias_probability))},
         {"_alias_index", static_cast<u32>(offsetof(UnifiedLightSamplingData, _alias_index))},
         {"_padding", static_cast<u32>(offsetof(UnifiedLightSamplingData, _padding))}});
}

static u32 s_device_calls = 0;
static decltype(&GetProcAddress) s_get_proc = &GetProcAddress;
static HRESULT WINAPI RejectDevice(const void *, int, REFIID, void **)
{
    ++s_device_calls;
    return E_FAIL;
}

static FARPROC WINAPI ResolveWithoutDevice(HMODULE module, LPCSTR name)
{
    if (reinterpret_cast<ULONG_PTR>(name) > 65535 && String(name) == "D3D12CreateDevice")
        return reinterpret_cast<FARPROC>(&RejectDevice);
    return s_get_proc(module, name);
}

struct DeviceGuard
{
    ULONG_PTR *_slot = nullptr;
    ULONG_PTR _original = 0;
    DeviceGuard()
    {
#ifdef _DEBUG
        auto *module = reinterpret_cast<u8 *>(GetModuleHandleW(L"Engine_d.dll"));
#else
        auto *module = reinterpret_cast<u8 *>(GetModuleHandleW(L"Engine.dll"));
#endif
        Require(module != nullptr, "Engine module loaded");
        const auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(module);
        const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(module + dos->e_lfanew);
        auto *imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(module + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        for (; imports->Name && !_slot; ++imports)
        {
            if (!imports->OriginalFirstThunk) continue;
            auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(module + imports->OriginalFirstThunk);
            auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(module + imports->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots)
            {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                const auto *name = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(module + names->u1.AddressOfData);
                const String imported_name(reinterpret_cast<const char *>(name->Name));
                if (imported_name != "D3D12CreateDevice" && imported_name != "GetProcAddress") continue;
                _slot = &slots->u1.Function;
                _original = *_slot;
                DWORD old_protection;
                Require(VirtualProtect(_slot, sizeof(*_slot), PAGE_READWRITE, &old_protection) != 0, "protect device IAT");
                if (imported_name == "GetProcAddress") s_get_proc = reinterpret_cast<decltype(s_get_proc)>(_original);
                *_slot = imported_name == "GetProcAddress" ? reinterpret_cast<ULONG_PTR>(&ResolveWithoutDevice) : reinterpret_cast<ULONG_PTR>(&RejectDevice);
                DWORD ignored;
                VirtualProtect(_slot, sizeof(*_slot), old_protection, &ignored);
                break;
            }
        }
        Require(_slot != nullptr, "device IAT intercepted");
    }
    ~DeviceGuard()
    {
        if (!_slot) return;
        DWORD old_protection, ignored;
        VirtualProtect(_slot, sizeof(*_slot), PAGE_READWRITE, &old_protection);
        *_slot = _original;
        VirtualProtect(_slot, sizeof(*_slot), old_protection, &ignored);
    }
};

int main(int argc, char **argv)
{
    LogMgr::Init();
    LogMgr::Get().Initialize();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    try
    {
        DeviceGuard device_guard;
        if (argc == 4 && String(argv[1]) == "--cook-engine")
        {
            const fs::path engine = argv[2];
            const fs::path data = argv[3];
            Build::BuildGraphResult graph;
            Vector<Build::PackageShaderRecord> shaders;
            String error;
            Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
            size_t variant_count = 0u;
            for (const auto &shader : shaders) variant_count += shader._variants.size();
            std::cout << "ProductionShaderCook PASS shaders=" << shaders.size() << " variants=" << variant_count << '\n';
            TimeMgr::Shutdown();
            LogMgr::Shutdown();
            return 0;
        }
        const bool feature_interop_mode = argc == 4 && String(argv[1]) == "--artifacts";
        const fs::path source_root = feature_interop_mode ? fs::path(argv[3]) : fs::current_path();
        const fs::path root = feature_interop_mode
                                  ? fs::path(argv[2]) / "shader-cook-smoke"
                                  : fs::current_path() / "shader-cook-smoke";
        const fs::path engine = root / "Source";
        const fs::path data = root / "Data";
        fs::create_directories(engine);
        if (feature_interop_mode)
        {
            fs::copy_file(source_root / "Engine/Inc/Render/ShaderInterop.h", engine / "ShaderInterop.h",
                          fs::copy_options::overwrite_existing);
            const fs::path feature_interop_source = source_root / "Engine/Inc/Render/ShaderFeatureInterop.h";
            fs::copy_file(feature_interop_source, engine / "ShaderFeatureInterop.h", fs::copy_options::overwrite_existing);
            VerifyFeatureStructuredBufferLayouts(engine);
        }
        else
            Write(engine / "Shaders/ShaderInterop.h", "static const float kFixture=1;\n");
        Write(engine / "Shaders/test.hlsl", "//info begin\n//pass begin::\n//name: test\n//vert: VS\n//pixel: PS\n//multi_compile _ TEST\n//pass end::\n//info end\n"
            "#include \"one.hlsli\"\n"
            "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p,1);}\n"
            "float4 PS():SV_TARGET{return Value();}\n");
        Write(engine / "Shaders/one.hlsli", "#include \"two.hlsli\"\n");
        if (feature_interop_mode)
            Write(engine / "Shaders/two.hlsli", "#include \"../ShaderFeatureInterop.h\"\n"
                "StructuredBuffer<UnifiedLightData> g_fixture_lights;\n"
                "float4 Value(){return float4(g_fixture_lights[0]._radiance, 1.0f);}\n");
        else
            Write(engine / "Shaders/two.hlsli", "#include \"ShaderInterop.h\"\nfloat4 Value(){return kFixture;}\n");
        Write(engine / "Shaders/compute.hlsl", "#pragma kernel CS\nRWStructuredBuffer<uint> output:register(u0);\n"
            "[numthreads(1,1,1)] void CS(uint3 id:SV_DispatchThreadID){output[id.x]=1;}\n");
        Write(engine / "Shaders/ray.hlsl", "struct Payload {float4 color;};\n[shader(\"miss\")] void Miss(inout Payload p){p.color=1;}\n");
        Build::BuildGraphResult graph;
        Vector<Build::PackageShaderRecord> shaders;
        String error;
        Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
        Require(shaders.size() == 3, "graphics and compute cooked");
        const auto previous = shaders;
        if (argc > 1 && String(argv[1]) != "--artifacts")
        {
            for (const auto &shader : shaders)
                for (const auto &variant : shader._variants)
                    std::cout << "FINGERPRINT " << shader._logical_path << " " << variant._artifact_key << '\n';
            TimeMgr::Shutdown();
            LogMgr::Shutdown();
            return 0;
        }
        const u64 compiled = Render::ShaderArtifactCache::Get().Stats()._compiled_variant_count.load();
        Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
        Require(Render::ShaderArtifactCache::Get().Stats()._compiled_variant_count.load() == compiled, "warm cook reuses validated cache");
        for (size_t shader_index = 0; shader_index < shaders.size(); ++shader_index)
            for (size_t variant_index = 0; variant_index < shaders[shader_index]._variants.size(); ++variant_index)
                Require(shaders[shader_index]._variants[variant_index]._file._hash == previous[shader_index]._variants[variant_index]._file._hash,
                    "cold/warm exported payload bytes identical");
        const fs::path shader_interop = feature_interop_mode ? engine / "ShaderInterop.h" : engine / "Shaders/ShaderInterop.h";
        Write(shader_interop, feature_interop_mode ? Read(shader_interop) + "\n// fixture core change\n" :
                                                     "static const float kFixture=0.75;\n");
        Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
        Require(shaders[2]._variants[0]._artifact_key != previous[2]._variants[0]._artifact_key, "ShaderInterop content invalidates graphics");
        if (feature_interop_mode)
        {
            const auto before_feature_change = shaders;
            Write(engine / "ShaderFeatureInterop.h", Read(engine / "ShaderFeatureInterop.h") + "\n// fixture feature change\n");
            Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
            Require(shaders[0]._variants[0]._artifact_key == before_feature_change[0]._variants[0]._artifact_key,
                    "unrelated compute key stable after feature change");
            Require(shaders[1]._variants[0]._artifact_key == before_feature_change[1]._variants[0]._artifact_key,
                    "unrelated ray library key stable after feature change");
            Require(shaders[2]._variants[0]._artifact_key != before_feature_change[2]._variants[0]._artifact_key,
                    "feature include invalidates graphics only");
        }
        Write(engine / "Shaders/two.hlsli", "float4 Value(){return 0.5;}\n");
        Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
        Require(shaders[0]._variants[0]._artifact_key == previous[0]._variants[0]._artifact_key, "unrelated compute key stable");
        Require(shaders[2]._variants[0]._artifact_key != previous[2]._variants[0]._artifact_key, "nested include invalidates graphics");
        Build::PackageManifest manifest;
        manifest._strict_shaders = true;
        manifest._shaders = shaders;
        auto &cache = Render::ShaderArtifactCache::Get();
        cache.ConfigurePackage(manifest, data.wstring());
        const WString source = (data / "Engine/Shaders/test.hlsl").wstring();
        Require(!fs::exists(source), "runtime HLSL absent");
        Require(cache.ReadPackageMetadata(source).find("//name: test") != String::npos, "source-free metadata");
        Render::ShaderArtifactKey key;
        key._source_path = ToChar(source);
        key._pass_or_kernel_name = "test";
        Render::GraphicsShaderVariantArtifact artifact;
        Require(cache.Load(key, artifact), "source-free artifact load");
        Require(!artifact._vertex_shader._byte_code.empty() && !artifact._root_signature_blob.empty(), "real DXIL and root signature");
        key._variant_hash = 123456;
        Require(!cache.Load(key, artifact), "undeclared variant rejected");
        key._variant_hash = 0;
        const auto &file = shaders[2]._variants[0]._file;
        Write(data / file._path, "corrupt");
        Require(!cache.Load(key, artifact), "corrupt bytecode rejected");
        cache.ConfigurePackage({}, {});
        Write(engine / "Shaders/two.hlsli", "invalid shader syntax\n");
        Require(!Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), "compile error rejected");
        Require(s_device_calls == 0, "CPU-only cook never calls D3D12CreateDevice");
        std::cout << "ShaderCookSmoke PASS\n";
    }
    catch (const std::exception &exception)
    {
        std::cerr << "FAIL: " << exception.what() << '\n';
        return 1;
    }
    TimeMgr::Shutdown();
    LogMgr::Shutdown();
    return 0;
}
