#include "../Plugins/BlenderLiveLink/Inc/LiveLinkReuseCache.h"
#include "Framework/Interface/ImportSettings.h"
#include "Objects/Object.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    using namespace LiveLinkReuse;
    std::vector<std::pair<String, bool>> s_checks;

    void Require(bool condition, const String &message)
    {
        s_checks.emplace_back(message, condition);
        if (!condition)
            throw std::runtime_error(message);
    }

    void Write(const Path &path, StringView bytes)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!output.good())
            throw std::runtime_error("Cannot write owned source fixture");
    }

    void CheckTextureRecipe()
    {
        const TextureImportSetting original;
        const String recipe = TextureRecipe(original);
        Require(!recipe.empty() && recipe == TextureRecipe(TextureImportSetting(original)), "identical texture recipes compare equally");
        Require(TextureVersionName("abc") == "v1_ba7816bf8f01cfea414140de5dae2223",
                "texture version basename uses the complete key SHA256 without lengthening old material-role paths");
        String binary_key = "decoder-extension";
        binary_key.push_back('\0');
        binary_key += recipe;
        const String version = TextureVersionName(binary_key);
        Require(version == TextureVersionName(String(binary_key)), "identical complete binary texture keys choose one stable version basename");
        binary_key.back() ^= 1;
        Require(TextureVersionName(binary_key) != version, "recipe bytes after embedded NUL remain part of the texture version identity");
        Require(TextureVersionName(".png" + recipe) != TextureVersionName(".exr" + recipe),
                "texture version qualification includes decoder and complete recipe bytes");
        const String content_key = TextureContentKey(".png", original, "full-source-sha256");
        Require(content_key == TextureContentKey(".PNG", original, "full-source-sha256"), "decoder extension identity is ASCII case insensitive");
        Require(content_key != TextureContentKey(".jpg", original, "full-source-sha256"), "different decoder extensions cannot share one content key");
        Require(content_key != TextureContentKey(".png", original, "different-source-sha256"), "complete encoded source hash qualifies content identity");
        Require(content_key != TextureContentKey(".png", original, "full-source-sha256", "World/Lighting"),
                "World and material role namespaces remain separate");
        auto changed_settings = original;
        changed_settings._sampler_desc._mip_bias = 1.0f;
        Require(content_key != TextureContentKey(".png", changed_settings, "full-source-sha256"),
                "content identity uses the production complete import recipe");
        const auto check_changed = [&](const char *name, const std::function<void(TextureImportSetting &)> &change)
        {
            TextureImportSetting changed = original;
            change(changed);
            Require(TextureRecipe(changed) != recipe, String("texture recipe covers ") + name);
        };
        check_changed("name", [](auto &setting) { setting._name_id = "source-role"; });
        check_changed("copy", [](auto &setting) { setting._is_copy = false; });
        check_changed("reimport", [](auto &setting) { setting._is_reimport = true; });
        check_changed("content", [](auto &setting) { setting._content = ETextureContent::kNormal; });
        check_changed("sRGB", [](auto &setting) { setting._is_srgb = false; });
        check_changed("mipmap", [](auto &setting) { setting._generate_mipmap = false; });
        check_changed("readable", [](auto &setting) { setting._is_readable = true; });
        check_changed("max size", [](auto &setting) { setting._max_size = ETextureMaxSize::k4096x4096; });
        check_changed("compression", [](auto &setting) { setting._compression = ETextureCompression::kNone; });
        check_changed("compression quality", [](auto &setting) { setting._compression_quality = ETextureCompressionQuality::kHigh; });
        check_changed("filter", [](auto &setting) { setting._sampler_desc._filter = Render::EFilterMode::kPoint; });
        check_changed("address U", [](auto &setting) { setting._sampler_desc._address_u = Render::EWrapMode::kClamp; });
        check_changed("address V", [](auto &setting) { setting._sampler_desc._address_v = Render::EWrapMode::kMirror; });
        check_changed("address W", [](auto &setting) { setting._sampler_desc._address_w = Render::EWrapMode::kBorder; });
        check_changed("anisotropy", [](auto &setting) { setting._sampler_desc._max_anisotropy = 8u; });
        check_changed("mip bias", [](auto &setting) { setting._sampler_desc._mip_bias = .25f; });
        check_changed("min LOD", [](auto &setting) { setting._sampler_desc._min_lod = 1.0f; });
        check_changed("max LOD", [](auto &setting) { setting._sampler_desc._max_lod = 16.0f; });
        check_changed("border R", [](auto &setting) { setting._sampler_desc._border_color.x = .25f; });
        check_changed("border G", [](auto &setting) { setting._sampler_desc._border_color.y = .25f; });
        check_changed("border B", [](auto &setting) { setting._sampler_desc._border_color.z = .25f; });
        check_changed("border A", [](auto &setting) { setting._sampler_desc._border_color.w = .25f; });
    }

    void CheckMaterialUVTransforms()
    {
        rapidjson::Document document;
        document.SetObject();
        std::array<Vector4f, 5u> transforms;
        Require(ReadMaterialUVTransforms(document, transforms), "old material payload without UV fields remains valid");
        for (const auto &transform : transforms)
            Require(transform == Vector4f(1.0f, 1.0f, 0.0f, 0.0f), "missing channel UV transform defaults to full identity");
        for (size_t slot = 0u; slot < kMaterialUVFields.size(); ++slot)
        {
            document.SetObject();
            auto &allocator = document.GetAllocator();
            rapidjson::Value values(rapidjson::kArrayType);
            values.PushBack(-2.0f, allocator).PushBack(0.0f, allocator).PushBack(0.25f, allocator).PushBack(-0.5f, allocator);
            document.AddMember(rapidjson::Value(kMaterialUVFields[slot], allocator), std::move(values), allocator);
            Require(ReadMaterialUVTransforms(document, transforms), "each independent UV channel accepts finite scale/offset including mirror and zero");
            for (size_t index = 0u; index < transforms.size(); ++index)
                Require(transforms[index] == (index == slot ? Vector4f(-2.0f, 0.0f, 0.25f, -0.5f) : Vector4f(1.0f, 1.0f, 0.0f, 0.0f)),
                        "per-channel UV transform never spills into another channel");
        }
        for (const char *payload : {"{\"normal_uv_transform\":null}", "{\"normal_uv_transform\":1}",
                "{\"normal_uv_transform\":[1,1,0]}", "{\"normal_uv_transform\":[1,1,0,0,0]}",
                "{\"normal_uv_transform\":[1,1,0,\"bad\"]}", "{\"normal_uv_transform\":[1,1,0,true]}",
                "{\"normal_uv_transform\":[1e100,1,0,0]}"})
        {
            document.Parse(payload);
            Require(!document.HasParseError() && !ReadMaterialUVTransforms(document, transforms), "malformed or out-of-float UV payload must fail closed");
        }
        for (const f64 invalid : {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::quiet_NaN()})
        {
            document.SetObject();
            auto &allocator = document.GetAllocator();
            rapidjson::Value values(rapidjson::kArrayType);
            values.PushBack(invalid, allocator).PushBack(1.0f, allocator).PushBack(0.0f, allocator).PushBack(0.0f, allocator);
            document.AddMember("base_color_uv_transform", std::move(values), allocator);
            Require(!ReadMaterialUVTransforms(document, transforms), "nonfinite UV numbers are rejected before reuse or resource work");
        }
    }

    void CheckScalarTextureChannels()
    {
        rapidjson::Document document;
        document.SetObject();
        std::array<u32, 2u> channels{3u, 3u};
        Require(ReadScalarTextureChannels(document, channels) && channels[0] == 0u && channels[1] == 0u,
            "missing scalar channel fields default to legacy Red, including reusing a nonzero parse output");
        for (u32 roughness = 0u; roughness < 5u; ++roughness)
        {
            for (u32 metallic = 0u; metallic < 5u; ++metallic)
            {
                document.SetObject();
                document.AddMember("roughness_channel", roughness, document.GetAllocator());
                document.AddMember("metallic_channel", metallic, document.GetAllocator());
                Require(ReadScalarTextureChannels(document, channels) && channels[0] == roughness && channels[1] == metallic,
                    "RGBA and RGB-luminance scalar channel indices remain independent");
            }
        }
        for (const auto *field : {"roughness_channel", "metallic_channel"})
        {
            for (const auto *invalid : {"-1", "5", "4294967296", "1.0", "0.5", "null", "true", "\"G\"", "[]", "{}"})
            {
                const String payload = String("{\"") + field + "\":" + invalid + "}";
                document.Parse(payload.c_str());
                Require(!document.HasParseError() && !ReadScalarTextureChannels(document, channels),
                    "malformed scalar channel fields reject before texture admission");
            }
        }
        document.SetArray();
        Require(!ReadScalarTextureChannels(document, channels), "scalar channel reader rejects nonobject payloads");
    }

    void CheckPreviewDustRecipe()
    {
        rapidjson::Document document;
        document.SetObject();
        PreviewDustRecipe recipe;
        Require(ReadPreviewDustRecipe(document, recipe) && !recipe._enabled, "legacy material payload has no dust route");
        constexpr const char *kValid = R"({"dust_recipe":{"schema":1,"emission_rgb":[0.4,0.6,1],"fresnel_ior":2.15,
            "fresnel_scale":5,"ramp_positions":[0.045,0.727],"ramp_values":[5,0],"strength_scale":0.05,
            "spatial_gain":0,"spatial_floor":1,"control_rows":[]}})";
        document.Parse(kValid);
        Require(ReadPreviewDustRecipe(document, recipe) && recipe._enabled && recipe._control_count == 0u &&
            recipe._emission.w == .05f && recipe._fresnel_ramp.x == 2.15f && recipe._ramp_spatial.x == 5.f,
            "dust parameters preserve numeric values without a material-name special case");
        auto &allocator = document.GetAllocator();
        auto &controls = document["dust_recipe"]["control_rows"];
        for (u32 control = 0u; control < 2u; ++control)
        {
            rapidjson::Value rows(rapidjson::kArrayType);
            for (u32 row = 0u; row < 3u; ++row)
            {
                rapidjson::Value values(rapidjson::kArrayType);
                for (u32 column = 0u; column < 4u; ++column)
                    values.PushBack(column == row ? 1.f : 0.f, allocator);
                rows.PushBack(values, allocator);
            }
            controls.PushBack(rows, allocator);
        }
        Require(ReadPreviewDustRecipe(document, recipe) && recipe._control_count == 2u && recipe._control_rows[5].z == 1.f,
            "two affine world-to-control matrices retain their independent rows");
        controls[0][0][0].SetDouble(std::numeric_limits<double>::infinity());
        Require(!ReadPreviewDustRecipe(document, recipe), "nonfinite dust coordinate transforms reject");
        for (const auto *name : {"schema", "emission_rgb", "fresnel_ior", "fresnel_scale", "ramp_positions", "ramp_values",
                                "strength_scale", "spatial_gain", "spatial_floor", "control_rows"})
        {
            document.Parse(kValid);
            document["dust_recipe"].RemoveMember(name);
            Require(!ReadPreviewDustRecipe(document, recipe), "partial dust recipe rejects rather than falling back to opaque PBR");
        }
        document.Parse(kValid);
        document["dust_recipe"]["ramp_positions"][1].SetFloat(.01f);
        Require(!ReadPreviewDustRecipe(document, recipe), "nonascending dust ramp positions reject");
        document.Parse(kValid);
        document["dust_recipe"]["fresnel_ior"].SetFloat(0.f);
        Require(!ReadPreviewDustRecipe(document, recipe), "zero dust IOR rejects");
        document.Parse(kValid);
        document.AddMember("normal_path", "unexpected.png", document.GetAllocator());
        Require(!ReadPreviewDustRecipe(document, recipe), "dust additive route cannot hide a PBR normal texture binding");
    }

    void CheckCanonicalPayload()
    {
        const auto canonical = [](const char *text, bool omit_transport = false)
        {
            rapidjson::Document document;
            document.Parse(text);
            if (document.HasParseError())
                throw std::runtime_error("Invalid independent JSON fixture");
            return CanonicalJson(document, omit_transport);
        };
        const String ordered = canonical(R"({"guid":"material-a","roughness":0.5,"deps":["a","b"],"nested":{"revision":7,"x":1}})");
        const String reordered = canonical(R"({"nested":{"x":1,"revision":7},"deps":["a","b"],"roughness":0.5,"guid":"material-a"})");
        Require(ordered == reordered, "object insertion order including nested objects is not material identity");
        Require(ordered != canonical(R"({"guid":"material-a","roughness":0.5,"deps":["b","a"],"nested":{"revision":7,"x":1}})"),
                "ordered texture dependency roles cannot exchange identities");
        Require(ordered != canonical(R"({"guid":"material-a","roughness":0.75,"deps":["a","b"],"nested":{"revision":7,"x":1}})"),
                "material factor change changes canonical payload");
        Require(ordered != canonical(R"({"guid":"material-a","roughness":0.5,"deps":["a","b"],"nested":{"revision":8,"x":1}})"),
                "nested semantic revision remains part of canonical payload");
        const String transport_a = canonical(R"({"guid":"material-a","revision":1,"sequence":2,"seq":3,"run_id":"a","name":"wood"})", true);
        const String transport_b = canonical(R"({"run_id":"b","sequence":20,"seq":30,"revision":10,"name":"wood","guid":"material-a"})", true);
        Require(transport_a == transport_b, "only root transport metadata may differ without changing a resource");
        Require(transport_a != canonical(R"({"guid":"material-b","name":"wood"})", true), "resource GUID remains semantic");
        Require(transport_a != canonical(R"({"guid":"material-a","name":"metal"})", true), "resource name remains semantic");
        Require(canonical(R"({"nested":{"revision":1}})", true) != canonical(R"({"nested":{"revision":2}})", true),
                "transport filtering does not erase nested revisions");
        Require(canonical(R"({"revision":1})") != canonical(R"({"revision":2})"), "default canonicalization does not omit fields");
    }

    void CheckSourceSnapshots(const Path &root)
    {
        const Path source = root / "same-size.bin";
        Write(source, "abc");
        const auto original_time = fs::last_write_time(source);
        String original_digest;
        {
            SourceLease lease(source, nullptr, false);
            Require(lease.Size() == 3u && lease.Digest().empty(), "read-only lease does not claim a content proof");
            const HANDLE writer = CreateFileW(source.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            const DWORD write_error = GetLastError();
            if (writer != INVALID_HANDLE_VALUE)
                CloseHandle(writer);
            Require(writer == INVALID_HANDLE_VALUE && write_error == ERROR_SHARING_VIOLATION, "hashless lease excludes concurrent writers");
            const bool removed = DeleteFileW(source.c_str()) != FALSE;
            const DWORD delete_error = GetLastError();
            Require(!removed && delete_error == ERROR_SHARING_VIOLATION, "hashless lease excludes replacement");
        }
        {
            SourceLease lease(source);
            original_digest = lease.Digest();
            Require(lease.Size() == 3u && original_digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                    "source lease hashes actual complete bytes with SHA256");
            const HANDLE writer = CreateFileW(source.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            const DWORD write_error = GetLastError();
            if (writer != INVALID_HANDLE_VALUE)
                CloseHandle(writer);
            Require(writer == INVALID_HANDLE_VALUE && write_error == ERROR_SHARING_VIOLATION, "live source snapshot excludes concurrent writers");
            const bool removed = DeleteFileW(source.c_str()) != FALSE;
            const DWORD delete_error = GetLastError();
            Require(!removed && delete_error == ERROR_SHARING_VIOLATION, "live source snapshot excludes deletion and replacement");
        }
        Write(source, "abd");
        fs::last_write_time(source, original_time);
        Require(fs::file_size(source) == 3u && fs::last_write_time(source) == original_time, "independent source edit retains size and mtime");
        {
            SourceLease changed(source);
            Require(changed.Size() == 3u && changed.Digest() != original_digest, "same size and mtime cannot hide changed source bytes");
        }
        const Path empty = root / "empty.bin";
        Write(empty, {});
        {
            SourceLease lease(empty);
            Require(lease.Size() == 0u && lease.Digest() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                    "empty source has its actual SHA256 rather than a missing-file sentinel");
        }
        bool rejected_missing = false;
        try
        {
            SourceLease missing(root / "missing.bin");
        }
        catch (const std::exception &)
        {
            rejected_missing = true;
        }
        Require(rejected_missing, "missing source cannot produce a reusable fingerprint");
        Require(fs::remove(source) && fs::remove(empty), "source leases release owned handles on scope exit");
    }

    Fact MakeFact(const std::shared_ptr<Object> &object, String semantic = "payload")
    {
        Fact fact;
        fact._guid = Guid("reuse-smoke");
        fact._uri = "project://BlenderLiveLink/reuse-smoke.alasset";
        fact._type = Object::StaticType();
        fact._revision = 1u;
        fact._object = object;
        fact._semantic = std::move(semantic);
        return fact;
    }

    void CheckBoundedWeakFacts()
    {
        auto object = std::make_shared<Object>("reusable-object");
        const long owner_count = object.use_count();
        // Small explicit budgets exercise both limits independently of the production 16,384-entry / 64 MiB defaults.
        Cache cache(2u, 1024u * 1024u);
        Require(cache.Store("a", MakeFact(object)) && cache.Store("b", MakeFact(object)), "ordinary resource facts can enter the bounded cache");
        const Fact *first = cache.Find("a");
        Require(first && first->_object.lock().get() == object.get(), "resource facts resolve the recorded weak object");
        Require(object.use_count() == owner_count, "resource facts retain metadata and weak objects without residency ownership");
        Require(cache.Store("c", MakeFact(object)) && !cache.Find("b") && cache.Find("a") && cache.Find("c") && cache.Size() == 2u,
                "LRU capacity evicts the unused fact and retains a recently used fact");
        const auto bytes_before = cache.Bytes();
        Require(cache.Store("a", MakeFact(object, "replacement")) && cache.Size() == 2u && cache.Find("a")->_semantic == "replacement",
                "replacing one key updates its semantic fact without accumulating entries");
        Require(cache.Bytes() < bytes_before + 1024u, "fact replacement accounting does not accumulate retired metadata");
        const auto retained_bytes = cache.Bytes();
        Require(!cache.Store("oversize", MakeFact(object, String(2u * 1024u * 1024u, 'x'))) && cache.Bytes() == retained_bytes &&
                    cache.Size() == 2u,
                "oversized admission is rejected without discarding valid existing facts");
        object.reset();
        const Fact *expired = cache.Find("a");
        Require(!expired || expired->_object.expired(), "cache cannot keep a retired runtime resource alive");
        cache.Clear();
        Require(cache.Size() == 0u && cache.Bytes() == 0u && !cache.Find("a"), "scope clear releases every retained fact and byte accounting");

        auto second = std::make_shared<Object>("byte-budget-object");
        Cache measured(8u, 1024u * 1024u);
        Require(measured.Store("x", MakeFact(second)), "measure the production metadata accounting for one fact");
        const auto entry_bytes = measured.Bytes();
        Require(entry_bytes > 0u, "one fact has nonzero bounded metadata accounting");
        Cache byte_limited(8u, entry_bytes);
        Require(byte_limited.Store("x", MakeFact(second)) && byte_limited.Store("y", MakeFact(second)) &&
                    byte_limited.Size() == 1u && byte_limited.Bytes() <= entry_bytes && !byte_limited.Find("x") && byte_limited.Find("y"),
                "byte capacity independently bounds facts before the entry limit is reached");
        Cache disabled(0u, 0u);
        Require(!disabled.Store("x", MakeFact(second)) && disabled.Size() == 0u && disabled.Bytes() == 0u,
                "zero budget disables reuse without retaining resources");
    }

    void Report(const Path &root, const String &failure)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("status"); writer.String(failure.empty() ? "PASS" : "FAIL");
        writer.Key("scope");
        writer.String("CPU production recipe/canonicalization/source snapshot/bounded weak metadata; no GPU or durable/current validation");
        writer.Key("failure"); writer.String(failure.c_str());
        writer.Key("checks"); writer.StartArray();
        for (const auto &[name, passed] : s_checks)
        {
            writer.StartObject();
            writer.Key("name"); writer.String(name.c_str());
            writer.Key("pass"); writer.Bool(passed);
            writer.EndObject();
        }
        writer.EndArray(); writer.EndObject();
        Write(root / "report.json", StringView(buffer.GetString(), buffer.GetSize()));
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const Path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    String failure;
    try
    {
        CheckTextureRecipe();
        CheckMaterialUVTransforms();
        CheckScalarTextureChannels();
        CheckPreviewDustRecipe();
        CheckCanonicalPayload();
        CheckSourceSnapshots(root);
        CheckBoundedWeakFacts();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
    }
    Report(root, failure);
    std::cout << "BlenderLiveLinkReuseSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.size() << '\n';
    if (!failure.empty())
        std::cerr << failure << '\n';
    return failure.empty() ? 0 : 1;
}
