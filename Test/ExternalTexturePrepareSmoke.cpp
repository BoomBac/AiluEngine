#include "Assets/AssetStorage.h"
#include "Assets/TextureArtifact.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Interface/ImportSettings.h"
#include "Objects/Type.h"
#include "Render/GraphicsContext.h"
#include <Windows.h>
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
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

    void CheckTimings(const ExternalTexturePrepareTimings &timings)
    {
        Require(timings._worker_started && timings._worker_finished, "Worker timing flags missing");
        const u64 lifecycle = timings._request_setup_us + timings._admission_wait_us + timings._pool_wait_us +
            timings._worker_us + timings._completion_wait_us;
        Require(std::max(lifecycle, timings._total_us) - std::min(lifecycle, timings._total_us) <= 20u,
                "Lifecycle timing partition differs");
        const u64 worker_phases = timings._hash_before_us + timings._hash_after_us + timings._header_estimate_us +
            timings._source_decode_us + timings._decompress_us + timings._resize_us + timings._mips_us + timings._pack_us;
        Require(worker_phases <= timings._worker_us + 10u, "Worker timing phases exceed worker wall time");
    }

    // Occupy both test pool workers so the next preparation has a known queue wait.
    struct PoolGate
    {
        std::promise<void> _release;
        std::shared_future<void> _gate = _release.get_future().share();
        std::array<std::promise<void>, 2u> _started;
        std::array<std::future<void>, 2u> _tasks;
        bool _opened = false;
        void Start()
        {
            for (size_t index = 0u; index < _tasks.size(); ++index)
            {
                auto started = _started[index].get_future();
                _tasks[index] = Core::ThreadPool::Get().Enqueue([this, index]
                {
                    _started[index].set_value();
                    _gate.wait();
                });
                Require(started.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "Pool gate did not start");
            }
        }
        void Open()
        {
            if (!_opened)
            {
                _release.set_value();
                _opened = true;
            }
        }
        ~PoolGate()
        {
            Open();
            for (auto &task : _tasks)
                if (task.valid())
                    task.wait();
        }
    };

    void CheckSourceValidation(AssetSystem &resources, const Path &root, const Path &path, const String &hash,
                               const TextureImportSetting &settings)
    {
        using Validation = EExternalTextureSourceValidation;
        const auto strict = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
        const auto cold = resources.RequestExternalTexturePrepare(path, settings, {}, 16u, Validation::kReadLease);
        const auto strict_status = Poll(resources, strict);
        const auto cold_status = Poll(resources, cold);
        Require(strict_status._state == EAssetRequestState::kReady && strict_status._artifact &&
                    strict_status._source_hash_verified && strict_status._source_hash == hash,
                "Strict preview did not verify its source");
        Require(cold_status._state == EAssetRequestState::kReady && cold_status._artifact &&
                    !cold_status._source_hash_verified && cold_status._source_hash.empty() &&
                    cold_status._timings._hash_before_us == 0u && cold_status._timings._hash_after_us == 0u,
                "Read-lease preview claimed or performed a source hash");
        CheckTimings(cold_status._timings);
        const auto &a = *strict_status._artifact;
        const auto &b = *cold_status._artifact;
        Require(a._desc._width == b._desc._width && a._desc._height == b._desc._height &&
                    a._desc._format == b._desc._format && a._desc._is_linear == b._desc._is_linear &&
                    a._desc._mip_count == b._desc._mip_count && a._subresources.size() == b._subresources.size() &&
                    a._pixel_data.size() == b._pixel_data.size() &&
                    std::equal(a._pixel_data.begin(), a._pixel_data.end(), b._pixel_data.begin()),
                "Read-lease preview differs from verified preview");
        for (size_t index = 0u; index < a._subresources.size(); ++index)
            Require(a._subresources[index]._offset == b._subresources[index]._offset &&
                        a._subresources[index]._size == b._subresources[index]._size, "Preview subresource mismatch");
        resources.ReleaseExternalTexturePrepare(strict);
        resources.ReleaseExternalTexturePrepare(cold);

        const auto computed = resources.RequestExternalTexturePrepare(path, settings, {}, 0u, Validation::kComputeSha256);
        const auto computed_status = Poll(resources, computed);
        Require(computed_status._state == EAssetRequestState::kReady && computed_status._artifact &&
                    computed_status._source_hash_verified && computed_status._source_hash == hash,
                "Original preparation did not return its worker-acquired source proof");
        resources.ReleaseExternalTexturePrepare(computed);

        const std::array invalid{
            resources.RequestExternalTexturePrepare(path, settings, hash, 16u, Validation::kReadLease),
            resources.RequestExternalTexturePrepare(path, settings, {}, 0u, Validation::kReadLease),
            resources.RequestExternalTexturePrepare(path, settings, {}, 16u, Validation::kComputeSha256),
            resources.RequestExternalTexturePrepare(path, settings, {}, 16u, Validation::kSha256),
            resources.RequestExternalTexturePrepare(path, settings, {}, 16u, static_cast<Validation>(255u))};
        for (const auto ticket : invalid)
        {
            const auto status = resources.QueryExternalTexturePrepare(ticket);
            Require(status._state == EAssetRequestState::kFailed && !status._source_hash_verified &&
                        !status._timings._worker_started, "Invalid source validation policy reached a worker");
            resources.ReleaseExternalTexturePrepare(ticket);
        }

        const auto missing = resources.RequestExternalTexturePrepare(root / "missing-cold.png", settings, {}, 16u, Validation::kReadLease);
        Require(resources.QueryExternalTexturePrepare(missing)._state == EAssetRequestState::kFailed, "Missing read-lease source accepted");
        resources.ReleaseExternalTexturePrepare(missing);
        const auto malformed_path = root / "malformed-cold.png";
        Write(malformed_path, {1u, 2u, 3u});
        const auto malformed = resources.RequestExternalTexturePrepare(malformed_path, settings, {}, 16u, Validation::kReadLease);
        Require(resources.QueryExternalTexturePrepare(malformed)._state == EAssetRequestState::kFailed, "Malformed read-lease source accepted");
        resources.ReleaseExternalTexturePrepare(malformed);
        const auto huge_path = root / "oversized-cold.tga";
        Write(huge_path, Tga(16384u, 16384u, true));
        const auto huge = resources.RequestExternalTexturePrepare(huge_path, settings, {}, 16u, Validation::kReadLease);
        Require(resources.QueryExternalTexturePrepare(huge)._state == EAssetRequestState::kFailed, "Oversized read-lease source accepted");
        resources.ReleaseExternalTexturePrepare(huge);
        Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u, "Source validation leaked reservations");
    }

    void CheckPreviewAdmissionFairness(AssetSystem &resources, const Path &root, const Path &path, const String &hash,
                                      const TextureImportSetting &settings, bool cancel_barrier)
    {
        // Header-only heavy input never reaches pixel decode: wrong SHA stops it after admission. A retained ordinary
        // original prevents its exclusive admission without consuming a worker, making the bypass bound deterministic.
        const auto heavy_path = root / "fairness-6144.tga";
        const auto header = Tga(6144u, 6144u, true);
        Write(heavy_path, header);
        auto heavy_hash = Sha256(header);
        heavy_hash[0] = heavy_hash[0] == '0' ? '1' : '0';
        const auto retained = resources.RequestExternalTexturePrepare(path, settings, hash);
        Require(Poll(resources, retained)._state == EAssetRequestState::kReady, "Fairness fixture failed to retain its original");
        const u64 retained_bytes = resources.QueryExternalTexturePrepare(retained)._reserved_bytes;
        const auto heavy = resources.RequestExternalTexturePrepare(heavy_path, settings, heavy_hash, 512u);
        Require(resources.QueryExternalTexturePrepare(heavy)._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(heavy)._estimated_peak_bytes > 768ull * 1024u * 1024u,
                "Heavy preview fixture did not require exclusive admission");
        std::array<ExternalTexturePrepareTicket, 6u> newer{};
        {
            PoolGate gate;
            gate.Start();
            for (auto &ticket : newer)
                ticket = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
            resources.Tick(0.0f);
            Require(resources.ExternalTexturePreparationDiagnostics()._running == 4u &&
                        resources.QueryExternalTexturePrepare(heavy)._state == EAssetRequestState::kQueued &&
                        resources.QueryExternalTexturePrepare(newer[3])._state == EAssetRequestState::kLoading &&
                        resources.QueryExternalTexturePrepare(newer[4])._state == EAssetRequestState::kQueued,
                    "Waiting preview did not allow its bounded first window of newer small admissions");
            for (size_t index = 0u; index < 4u; ++index)
                resources.ReleaseExternalTexturePrepare(newer[index]);
            gate.Open();
            WaitRunning(resources);
        }
        const auto arrival = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
        resources.Tick(0.0f);
        Require(resources.ExternalTexturePreparationDiagnostics()._running == 0u &&
                    resources.QueryExternalTexturePrepare(heavy)._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(newer[4])._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(newer[5])._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(arrival)._state == EAssetRequestState::kQueued,
                    "Aged preview was bypassed by more than four newer preview admissions");
        Require(resources.QueryExternalTexturePrepare(retained)._state == EAssetRequestState::kReady &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == retained_bytes,
                "Admission barrier revoked or uncharged a caller-retained Ready original");
        // The caller may require C to finish before releasing the retained original A. The preview barrier P must not
        // add a cycle A -> C -> P -> A: original C follows the original budget even while later previews stay queued.
        const auto dependency = resources.RequestExternalTexturePrepare(path, settings, hash);
        resources.Tick(0.0f);
        Require(resources.QueryExternalTexturePrepare(dependency)._state == EAssetRequestState::kLoading &&
                    resources.QueryExternalTexturePrepare(newer[4])._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(newer[5])._state == EAssetRequestState::kQueued,
                "Preview barrier blocked a later original needed before releasing a retained Ready owner");
        Require(Poll(resources, dependency)._state == EAssetRequestState::kReady &&
                    resources.QueryExternalTexturePrepare(retained)._state == EAssetRequestState::kReady &&
                    resources.QueryExternalTexturePrepare(heavy)._state == EAssetRequestState::kQueued &&
                    resources.QueryExternalTexturePrepare(arrival)._state == EAssetRequestState::kQueued,
                "Later original could not complete independently of the preview barrier and retained owner");
        resources.ReleaseExternalTexturePrepare(dependency);
        if (cancel_barrier)
        {
            resources.CancelExternalTexturePrepare(heavy);
            resources.ReleaseExternalTexturePrepare(heavy);
            resources.Tick(0.0f);
            Require(resources.QueryExternalTexturePrepare(newer[4])._state == EAssetRequestState::kLoading &&
                        resources.QueryExternalTexturePrepare(newer[5])._state == EAssetRequestState::kLoading &&
                        resources.QueryExternalTexturePrepare(arrival)._state == EAssetRequestState::kLoading,
                    "Cancelling the preview barrier did not unblock later preview admissions");
            resources.ReleaseExternalTexturePrepare(retained);
        }
        else
        {
            resources.ReleaseExternalTexturePrepare(retained);
            resources.Tick(0.0f);
            Require(resources.QueryExternalTexturePrepare(heavy)._state == EAssetRequestState::kLoading &&
                        resources.ExternalTexturePreparationDiagnostics()._running == 1u &&
                        resources.QueryExternalTexturePrepare(newer[4])._state == EAssetRequestState::kQueued &&
                        resources.QueryExternalTexturePrepare(arrival)._state == EAssetRequestState::kQueued,
                    "Drained heavy preview did not start before later small requests or violated exclusivity");
            resources.ReleaseExternalTexturePrepare(heavy);
        }
        for (const auto ticket : {newer[4], newer[5], arrival})
        {
            Require(Poll(resources, ticket)._state == EAssetRequestState::kReady, "Later small request failed after preview barrier retirement");
            resources.ReleaseExternalTexturePrepare(ticket);
        }
        WaitRunning(resources);
        Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u, "Preview fairness fixture leaked a reservation");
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
        ExternalTexturePrepareTicket full;
        ExternalTexturePrepareStatus ready;
        {
            CpuDiagnosticCollector collector;
            struct CollectorScope
            {
                CpuDiagnosticCollector *_previous;
                explicit CollectorScope(CpuDiagnosticCollector *current) : _previous(CpuDiagnosticCollector::Activate(current)) {}
                ~CollectorScope() { CpuDiagnosticCollector::Activate(_previous); }
            } activation(&collector);
            full = resources.RequestExternalTexturePrepare(path, settings, hash);
            Require(static_cast<bool>(full), "Original CPU prepare ticket was rejected");
            ready = Poll(resources, full);
            Require(CpuDiagnosticCollector::Current() == &collector, "Worker changed the owner diagnostic collector");
            const auto &phases = collector.Phases();
            const auto worker = phases.find("texture.prepare.worker");
            const auto decode = phases.find("texture.prepare.source_decode");
            Require(worker != phases.end() && worker->second._total_us == ready._timings._worker_us &&
                        decode != phases.end() && decode->second._total_us == ready._timings._source_decode_us,
                    "Owner diagnostic bridge differs from ticket timings");
            Require(phases.find("texture.decode_external") == phases.end() && phases.find("texture.source_decode") == phases.end(),
                    "Worker scopes leaked into the owner collector");
        }
        CheckTimings(ready._timings);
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
        const auto after_release = resources.ExternalTexturePreparationDiagnostics();
        Require(after_release._completed_workers == 1u && after_release._timings._total_us == ready._timings._total_us &&
                    after_release._timings._worker_us == ready._timings._worker_us,
                "Release removed cumulative worker timing");

        CheckSourceValidation(resources, root, path, hash, settings);
        auto color_settings = settings;
        color_settings._is_srgb = true;
        color_settings._content = ETextureContent::kColor;
        CheckSourceValidation(resources, root, path, hash, color_settings);

        const auto preview = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
        auto preview_status = Poll(resources, preview);
        CheckTimings(preview_status._timings);
        Require(preview_status._state == EAssetRequestState::kReady && preview_status._artifact &&
                    preview_status._artifact->_desc._width <= 16u && preview_status._artifact->_desc._height <= 16u,
                "CPU preview preparation did not respect the requested maximum extent");
        const auto &preview_artifact = *preview_status._artifact;
        const u64 payload_capacity = preview_artifact._pixel_data.capacity() +
            preview_artifact._subresources.capacity() * sizeof(TextureArtifactSubresource) + sizeof(TextureArtifact);
        Require(preview_status._estimated_peak_bytes > preview_status._reserved_bytes &&
                    preview_status._reserved_bytes >= payload_capacity,
                "Ready preview did not release temporary workspace or cover retained capacity");
        const auto retained_preview_bytes = preview_status._reserved_bytes;
        resources.Tick(0.0f);
        Require(resources.QueryExternalTexturePrepare(preview)._reserved_bytes == retained_preview_bytes &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == retained_preview_bytes,
                "Repeated owner tick changed retained preview charge");
        {
            PoolGate gate;
            gate.Start();
            const auto next = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
            resources.Tick(0.0f);
            const auto loading = resources.QueryExternalTexturePrepare(next);
            Require(loading._state == EAssetRequestState::kLoading &&
                        resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == retained_preview_bytes + loading._reserved_bytes,
                    "Retained preview prevented subsequent admission or escaped accounting");
            gate.Open();
            const auto next_ready = Poll(resources, next);
            Require(next_ready._state == EAssetRequestState::kReady && next_ready._reserved_bytes < next_ready._estimated_peak_bytes,
                    "Subsequent preview failed to retire temporary workspace");
            resources.CancelExternalTexturePrepare(next);
            Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == retained_preview_bytes,
                    "Cancelling a ready preview did not release only its own charge");
            resources.ReleaseExternalTexturePrepare(next);
        }
        preview_status._artifact.reset();
        resources.ReleaseExternalTexturePrepare(preview);

        {
            PoolGate gate;
            gate.Start();
            const auto delayed = resources.RequestExternalTexturePrepare(path, settings, hash, 16u);
            resources.Tick(0.0f);
            Require(resources.QueryExternalTexturePrepare(delayed)._state == EAssetRequestState::kLoading, "Delayed ticket was not dispatched");
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            gate.Open();
            const auto delayed_status = Poll(resources, delayed);
            CheckTimings(delayed_status._timings);
            Require(delayed_status._state == EAssetRequestState::kReady && delayed_status._timings._pool_wait_us >= 5000u,
                    "Blocked pool time was not recorded");
            resources.ReleaseExternalTexturePrepare(delayed);
        }

        // Header-only files exercise admission without allocating multi-gigabyte decoded fixtures.
        const auto medium_path = root / "admission-2048.tga";
        const auto medium_header = Tga(2048u, 2048u, true);
        auto medium_hash = Sha256(medium_header);
        medium_hash[0] = medium_hash[0] == '0' ? '1' : '0'; // Stop admitted header-only workers at source proof.
        Write(medium_path, medium_header);
        const auto large_path = root / "admission-4096.tga";
        const auto large_header = Tga(4096u, 4096u, true);
        auto large_hash = Sha256(large_header);
        large_hash[0] = large_hash[0] == '0' ? '1' : '0';
        Write(large_path, large_header);
        CheckPreviewAdmissionFairness(resources, root, path, hash, settings, false);
        CheckPreviewAdmissionFairness(resources, root, path, hash, settings, true);
        {
            PoolGate gate;
            gate.Start();
            const std::array tickets{
                resources.RequestExternalTexturePrepare(path, settings, hash),
                resources.RequestExternalTexturePrepare(medium_path, settings, medium_hash, 512u),
                resources.RequestExternalTexturePrepare(medium_path, settings, medium_hash, 512u)};
            resources.Tick(0.0f);
            const auto mixed = resources.ExternalTexturePreparationDiagnostics();
            Require(mixed._running == 2u && mixed._queued == 1u && mixed._reserved_bytes <= 256ull * 1024u * 1024u &&
                        resources.QueryExternalTexturePrepare(tickets[1])._estimated_peak_bytes == 144ull * 1024u * 1024u + 36u &&
                        resources.QueryExternalTexturePrepare(tickets[2])._state == EAssetRequestState::kQueued,
                    "Mixed original and preview requests exceeded the original budget");
            for (const auto ticket : tickets)
            {
                resources.CancelExternalTexturePrepare(ticket);
                resources.ReleaseExternalTexturePrepare(ticket);
            }
            gate.Open();
            WaitRunning(resources);
            Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u, "Mixed admission reservations did not retire");
        }
        {
            PoolGate gate;
            gate.Start();
            const std::array tickets{
                resources.RequestExternalTexturePrepare(large_path, settings, large_hash),
                resources.RequestExternalTexturePrepare(path, settings, hash, 16u)};
            resources.Tick(0.0f);
            const auto exclusive = resources.ExternalTexturePreparationDiagnostics();
            Require(exclusive._running == 1u && exclusive._queued == 1u &&
                        resources.QueryExternalTexturePrepare(tickets[0])._estimated_peak_bytes == 512ull * 1024u * 1024u + 36u &&
                        resources.QueryExternalTexturePrepare(tickets[1])._state == EAssetRequestState::kQueued,
                    "Oversized original did not exclude a concurrent preview");
            for (const auto ticket : tickets)
            {
                resources.CancelExternalTexturePrepare(ticket);
                resources.ReleaseExternalTexturePrepare(ticket);
            }
            gate.Open();
            WaitRunning(resources);
            Require(resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u, "Exclusive admission reservation did not retire");
        }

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

        const auto before_failure = resources.ExternalTexturePreparationDiagnostics();
        const auto wrong_hash = resources.RequestExternalTexturePrepare(path, settings, String(64u, '0'));
        const auto failed_hash = Poll(resources, wrong_hash);
        Require(failed_hash._state == EAssetRequestState::kFailed, "Mismatched expected SHA-256 was accepted");
        CheckTimings(failed_hash._timings);
        Require(failed_hash._timings._hash_before_us > 0u && failed_hash._timings._source_decode_us == 0u &&
                    failed_hash._timings._resize_us == 0u && failed_hash._timings._pack_us == 0u,
                "Failed source proof lost timing or reached decode");
        resources.ReleaseExternalTexturePrepare(wrong_hash);
        const auto after_failure = resources.ExternalTexturePreparationDiagnostics();
        Require(after_failure._completed_workers == before_failure._completed_workers + 1u &&
                    after_failure._timings._hash_before_us == before_failure._timings._hash_before_us + failed_hash._timings._hash_before_us &&
                    after_failure._timings._total_us == before_failure._timings._total_us + failed_hash._timings._total_us,
                "Failed worker timing was not retained after release");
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
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u &&
                    !resources.QueryExternalTexturePrepare(queued)._timings._worker_started &&
                    resources.QueryExternalTexturePrepare(queued)._timings._worker_us == 0u,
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

        const auto mount_ticket = resources.RequestExternalTexturePrepare(path, settings, {}, 16u,
            EExternalTextureSourceValidation::kReadLease);
        Require(Poll(resources, mount_ticket)._state == EAssetRequestState::kReady, "Unmount fixture failed to prepare");
        resources.UnmountProject();
        Require(resources.QueryExternalTexturePrepare(mount_ticket)._state == EAssetRequestState::kCancelled &&
                    resources.ExternalTexturePreparationDiagnostics()._reserved_bytes == 0u,
                "Unmount retained a prepared artifact from the previous mount epoch");
        resources.ReleaseExternalTexturePrepare(mount_ticket);

        const auto shutdown = resources.RequestExternalTexturePrepare(path, settings, {}, 16u,
            EExternalTextureSourceValidation::kReadLease);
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
