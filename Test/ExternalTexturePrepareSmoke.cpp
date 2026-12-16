#include "Assets/AssetStorage.h"
#include "Assets/TextureArtifact.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Interface/ImportSettings.h"
#include "Objects/Type.h"
#include "Render/GraphicsContext.h"
#include <Windows.h>
#include <wincrypt.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void Write(const Path &path, const std::vector<u8> &bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(stream.good(), "Isolated fixture write failed");
    }

    std::vector<u8> Tga(u16 width, u16 height, bool header_only = false)
    {
        std::vector<u8> bytes(18u + (header_only ? 0u : static_cast<size_t>(width) * height * 4u), 0u);
        bytes[2] = 2u;
        bytes[12] = static_cast<u8>(width);
        bytes[13] = static_cast<u8>(width >> 8u);
        bytes[14] = static_cast<u8>(height);
        bytes[15] = static_cast<u8>(height >> 8u);
        bytes[16] = 32u;
        bytes[17] = 0x28u;
        for (size_t index = 18u; index < bytes.size(); index += 4u)
        {
            bytes[index] = 32u;
            bytes[index + 1u] = 64u;
            bytes[index + 2u] = 128u;
            bytes[index + 3u] = 255u;
        }
        return bytes;
    }

    String Sha256(const std::vector<u8> &bytes)
    {
        HCRYPTPROV provider = 0u;
        HCRYPTHASH hash = 0u;
        Require(CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT), "SHA-256 provider unavailable");
        const bool created = CryptCreateHash(provider, CALG_SHA_256, 0u, 0u, &hash);
        std::array<u8, 32u> digest{};
        DWORD count = static_cast<DWORD>(digest.size());
        const bool success = created && CryptHashData(hash, bytes.data(), static_cast<DWORD>(bytes.size()), 0u) &&
                             CryptGetHashParam(hash, HP_HASHVAL, digest.data(), &count, 0u) && count == digest.size();
        if (hash)
            CryptDestroyHash(hash);
        CryptReleaseContext(provider, 0u);
        Require(success, "SHA-256 fixture hashing failed");
        constexpr char kDigits[] = "0123456789abcdef";
        String result;
        for (const auto value : digest)
        {
            result.push_back(kDigits[value >> 4u]);
            result.push_back(kDigits[value & 15u]);
        }
        return result;
    }

    ExternalTexturePrepareStatus Poll(AssetSystem &resources, ExternalTexturePrepareTicket ticket)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!resources.QueryExternalTexturePrepare(ticket).IsTerminal())
        {
            Require(std::chrono::steady_clock::now() < deadline, "CPU preparation timed out");
            resources.Tick(0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        auto status = resources.QueryExternalTexturePrepare(ticket);
        std::cout << "ExternalTexturePrepare terminal ticket=" << ticket._request_id << " state=" << static_cast<u32>(status._state)
                  << " artifact=" << static_cast<bool>(status._artifact) << " reserved_bytes=" << status._reserved_bytes
                  << " source_sha256=" << status._source_hash << " error=" << status._error << '\n' << std::flush;
        return status;
    }

    void WaitRunning(AssetSystem &resources)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (resources.ExternalTexturePreparationDiagnostics()._running != 0u)
        {
            Require(std::chrono::steady_clock::now() < deadline, "Cancelled CPU preparation did not retire");
            resources.Tick(0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void Run(const Path &root)
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        const String empty_database = "{\"assets\":[]}";
        Write(config._engine_root / "assetdb.alasset", std::vector<u8>(empty_database.begin(), empty_database.end()));
        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "CPU-only AssetSystem initialization failed");
        Require(Render::g_pGfxContext == nullptr, "CPU preparation fixture unexpectedly created a GPU context");

        TextureImportSetting settings;
        settings._is_srgb = false;
        settings._generate_mipmap = true;
        settings._compression = ETextureCompression::kNone;
        const auto path = root / "source.tga";
        auto pixels = Tga(33u, 17u);
        const auto hash = Sha256(pixels);
        Write(path, pixels);
        const auto full = resources.RequestExternalTexturePrepare(path, settings, hash);
        Require(static_cast<bool>(full), "Original CPU prepare ticket was rejected");
        auto ready = Poll(resources, full);
        std::ofstream(root / "first-terminal.txt") << "state=" << static_cast<u32>(ready._state) << "\nartifact="
            << static_cast<bool>(ready._artifact) << "\nreserved_bytes=" << ready._reserved_bytes << "\nexpected_sha256=" << hash
            << "\nactual_sha256=" << ready._source_hash << "\nerror=" << ready._error << '\n';
        Require(ready._state == EAssetRequestState::kReady && ready._artifact && ready._source_hash == hash,
                "CPU-only original decode did not produce the exact-source artifact");
        Require(ready._artifact->_desc._width == 33u && ready._artifact->_desc._height == 17u && ready._artifact->_desc._mip_count > 1u,
                "Original decode changed dimensions or omitted requested mips");
        const auto retained = resources.ExternalTexturePreparationDiagnostics();
        Require(ready._reserved_bytes > 0u && retained._reserved_bytes == ready._reserved_bytes && retained._running == 0u,
                "Ready artifact stopped charging its workspace before ticket release");
        resources.Tick(0.0f);
        Require(resources.QueryExternalTexturePrepare(full)._artifact == ready._artifact &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == retained._reserved_bytes,
                "Owner ticks changed or uncharged a retained Ready artifact");
        ready._artifact.reset();
        resources.ReleaseExternalTexturePrepare(full);
        Require(!resources.QueryExternalTexturePrepare(full)._artifact && resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u,
                "Release did not revoke the ticket and free its preparation reservation");

        const auto preview = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
        auto preview_status = Poll(resources, preview);
        Require(preview_status._state == EAssetRequestState::kReady && preview_status._artifact &&
                    preview_status._artifact->_desc._width <= 16u && preview_status._artifact->_desc._height <= 16u,
                "CPU preview preparation did not respect the requested maximum extent");
        preview_status._artifact.reset();
        resources.ReleaseExternalTexturePrepare(preview);

        std::array<ExternalTexturePrepareTicket, 6u> concurrent{};
        std::cout << "ExternalTexturePrepare checkpoint=concurrent_queue_begin\n" << std::flush;
        for (auto &ticket : concurrent)
        {
            ticket = resources.RequestExternalTexturePrepare(path, settings, hash);
            std::cout << "ExternalTexturePrepare checkpoint=concurrent_queued ticket=" << ticket._request_id << '\n' << std::flush;
        }
        std::cout << "ExternalTexturePrepare checkpoint=concurrent_dispatch_begin\n" << std::flush;
        resources.Tick(0.0f);
        std::cout << "ExternalTexturePrepare checkpoint=concurrent_dispatch_end\n" << std::flush;
        const auto admitted = resources.ExternalTexturePreparationDiagnostics();
        Require(admitted._running == 4u && admitted._queued == 2u && admitted._reserved_bytes <= 256u * 1024u * 1024u,
                "External CPU dispatch did not enforce four active requests with bounded reserved workspace");
        u64 total_reserved = 0u;
        for (const auto ticket : concurrent)
        {
            const auto status = Poll(resources, ticket);
            Require(status._state == EAssetRequestState::kReady && status._artifact, "Concurrent CPU prepare failed");
            total_reserved += status._reserved_bytes;
        }
        Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == total_reserved,
                "Multiple completed artifacts escaped retained-result accounting");
        for (const auto ticket : concurrent)
            resources.ReleaseExternalTexturePrepare(ticket);
        Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u, "Concurrent ticket release retained workspace");

        const auto wrong_hash = resources.RequestExternalTexturePrepare(path, settings, String(64u, '0'));
        Require(Poll(resources, wrong_hash)._state == EAssetRequestState::kFailed, "Mismatched expected SHA-256 was accepted");
        resources.ReleaseExternalTexturePrepare(wrong_hash);
        const auto rewrite = resources.RequestExternalTexturePrepare(path, settings, hash);
        const auto old_stamp = fs::last_write_time(path);
        pixels[18u] ^= 1u;
        Write(path, pixels);
        fs::last_write_time(path, old_stamp);
        Require(Poll(resources, rewrite)._state == EAssetRequestState::kFailed,
                "Same-size/same-mtime source rewrite bypassed full SHA-256 validation");
        resources.ReleaseExternalTexturePrepare(rewrite);
        pixels[18u] ^= 1u;
        Write(path, pixels);

        const auto queued = resources.RequestExternalTexturePrepare(path, settings, hash);
        resources.CancelExternalTexturePrepare(queued);
        resources.Tick(0.0f);
        Require(resources.QueryExternalTexturePrepare(queued)._state == EAssetRequestState::kCancelled &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u,
                "Queued cancellation dispatched or retained an artifact");
        resources.ReleaseExternalTexturePrepare(queued);
        const auto running = resources.RequestExternalTexturePrepare(path, settings, hash);
        resources.Tick(0.0f);
        Require(resources.QueryExternalTexturePrepare(running)._state == EAssetRequestState::kLoading,
                "Fixture did not cross the CPU dispatch boundary");
        resources.CancelExternalTexturePrepare(running);
        resources.ReleaseExternalTexturePrepare(running);
        WaitRunning(resources);
        Require(!resources.QueryExternalTexturePrepare(running)._artifact &&
                    resources.ExternalTexturePreparationDiagnostics()._discarded_completions > 0u,
                "Late cancelled completion escaped ticket revocation");

        const auto unsupported = root / "unknown.bin";
        Write(unsupported, {1u, 2u, 3u});
        const auto unknown = resources.RequestExternalTexturePrepare(unsupported, settings, Sha256({1u, 2u, 3u}));
        Require(resources.QueryExternalTexturePrepare(unknown)._state == EAssetRequestState::kFailed,
                "Unknown source header entered decode workers");
        resources.ReleaseExternalTexturePrepare(unknown);
        const auto oversized_path = root / "oversized.tga";
        const auto oversized_header = Tga(16384u, 16384u, true);
        Write(oversized_path, oversized_header);
        const auto oversized = resources.RequestExternalTexturePrepare(oversized_path, settings, Sha256(oversized_header));
        Require(resources.QueryExternalTexturePrepare(oversized)._state == EAssetRequestState::kFailed &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u,
                "Oversized decoded workspace was not rejected before pixel allocation");
        resources.ReleaseExternalTexturePrepare(oversized);

        const auto mount_ticket = resources.RequestExternalTexturePrepare(path, settings, hash);
        Require(Poll(resources, mount_ticket)._state == EAssetRequestState::kReady, "Unmount fixture failed to prepare");
        resources.UnmountProject();
        Require(resources.QueryExternalTexturePrepare(mount_ticket)._state == EAssetRequestState::kCancelled &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u,
                "Unmount retained a prepared artifact from the previous mount epoch");
        resources.ReleaseExternalTexturePrepare(mount_ticket);

        const auto shutdown = resources.RequestExternalTexturePrepare(path, settings, hash);
        resources.Tick(0.0f);
        resources.BeginShutdown();
        resources.Drain();
        const auto final = resources.ExternalTexturePreparationDiagnostics();
        Require(resources.QueryExternalTexturePrepare(shutdown)._state == EAssetRequestState::kCancelled &&
                    !resources.QueryExternalTexturePrepare(shutdown)._artifact && final._running == 0u && final._reserved_bytes == 0u,
                "Shutdown failed to drain worker-owned CPU data before runtime destruction");
        Require(final._peak_running <= 4u && final._peak_reserved_bytes <= 2ull * 1024u * 1024u * 1024u && Render::g_pGfxContext == nullptr,
                "CPU preparation exceeded its admission limits or created GPU resources");
        std::ofstream(root / "result.json") << "{\"passed\":true,\"checks\":" << s_checks << ",\"cpu_only\":true,\"peak_running\":"
            << final._peak_running << ",\"peak_reserved_bytes\":" << final._peak_reserved_bytes << ",\"discarded\":" << final._discarded_completions << '}';
        resources.ReleaseRuntimeResources();
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    InstallCrashHandler();
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(2u, "ExternalTexturePrepareCpu");
    int result = 0;
    try
    {
        Run(root);
        std::cout << "ExternalTexturePrepareSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "ExternalTexturePrepareSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    UninstallCrashHandler();
    return result;
}
