#include "BuildPipeline/ShaderCook.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Utils.h"
#include "Render/ShaderArtifactCache.h"
#include <filesystem>
#include <fstream>
#include <iostream>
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
        const fs::path root = fs::current_path() / "shader-cook-smoke";
        const fs::path engine = root / "Source";
        const fs::path data = root / "Data";
        Write(engine / "Shaders/test.hlsl", "//info begin\n//pass begin::\n//name: test\n//vert: VS\n//pixel: PS\n//multi_compile _ TEST\n//pass end::\n//info end\n"
            "#include \"one.hlsli\"\n"
            "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p,1);}\n"
            "float4 PS():SV_TARGET{return Value();}\n");
        Write(engine / "Shaders/one.hlsli", "#include \"two.hlsli\"\n");
        Write(engine / "Shaders/ShaderInterop.h", "static const float kFixture=1;\n");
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
        if (argc > 1)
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
        Write(engine / "Shaders/ShaderInterop.h", "static const float kFixture=0.75;\n");
        Require(Build::CookPackageShaders(engine.wstring(), engine.wstring(), graph, data.wstring(), shaders, error), error.c_str());
        Require(shaders[2]._variants[0]._artifact_key != previous[2]._variants[0]._artifact_key, "ShaderInterop content invalidates graphics");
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
