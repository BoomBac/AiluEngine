#include <optional>
#include "Assets/AssetLoader.h"
#include "Assets/AssetResidency.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetReferences.h"
#include "Assets/DerivedDataCache.h"
#include "Assets/ScriptAsset.h"
#include "Assets/TextureImporter.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/StringConversion.h"
#include "AssetSystemImpl.h"
#include "AssetBatchPersistence.h"
#include "Framework/Common/TaskGroup.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Script/ScriptAssetValue.h"
#include "Objects/Type.h"
#include "Render/Buffer.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include <Ext/rapidjson/inc/document.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <limits>
#include <objbase.h>

using Ailu::Render::Mesh;

namespace Ailu
{
    namespace
    {
        constexpr u32 kExternalPrepareConcurrency = 4u;
        constexpr u32 kExternalPreviewMaxAdmissionBypasses = kExternalPrepareConcurrency;
        constexpr size_t kExternalPrepareTickets = 128u;
        constexpr u64 kExternalPrepareBudget = 256u * 1024u * 1024u;
        constexpr u64 kExternalPreviewPrepareBudget = 768u * 1024u * 1024u;
        constexpr u64 kExternalRetainedOverhead = 64u * 1024u;
        constexpr u64 kExternalPrepareExclusiveLimit = 2ull * 1024u * 1024u * 1024u;

        using PrepareClock = std::chrono::steady_clock;
        u64 ElapsedUs(PrepareClock::time_point start, PrepareClock::time_point end)
        {
            return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());
        }

        constexpr std::pair<const char *, u64 ExternalTexturePrepareTimings::*> kPreparePhases[] = {
            {"texture.prepare.request_setup", &ExternalTexturePrepareTimings::_request_setup_us},
            {"texture.prepare.admission_wait", &ExternalTexturePrepareTimings::_admission_wait_us},
            {"texture.prepare.pool_wait", &ExternalTexturePrepareTimings::_pool_wait_us},
            {"texture.prepare.worker", &ExternalTexturePrepareTimings::_worker_us},
            {"texture.prepare.hash_before", &ExternalTexturePrepareTimings::_hash_before_us},
            {"texture.prepare.hash_after", &ExternalTexturePrepareTimings::_hash_after_us},
            {"texture.prepare.header_estimate", &ExternalTexturePrepareTimings::_header_estimate_us},
            {"texture.prepare.source_decode", &ExternalTexturePrepareTimings::_source_decode_us},
            {"texture.prepare.decompress", &ExternalTexturePrepareTimings::_decompress_us},
            {"texture.prepare.resize", &ExternalTexturePrepareTimings::_resize_us},
            {"texture.prepare.mips", &ExternalTexturePrepareTimings::_mips_us},
            {"texture.prepare.pack", &ExternalTexturePrepareTimings::_pack_us},
            {"texture.prepare.completion_wait", &ExternalTexturePrepareTimings::_completion_wait_us},
            {"texture.prepare.total", &ExternalTexturePrepareTimings::_total_us}};

        struct WorkerDiagnostics
        {
            CpuDiagnosticCollector _collector;
            CpuDiagnosticCollector *_previous = CpuDiagnosticCollector::Activate(&_collector);
            ~WorkerDiagnostics() { CpuDiagnosticCollector::Activate(_previous); }
            u64 Duration(const char *phase) const
            {
                const auto found = _collector.Phases().find(phase);
                return found == _collector.Phases().end() ? 0u : found->second._total_us;
            }
        };

        struct ExternalSourceLease
        {
            HANDLE _file = INVALID_HANDLE_VALUE;
            explicit ExternalSourceLease(const Path &path)
                : _file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
            ~ExternalSourceLease()
            {
                if (_file != INVALID_HANDLE_VALUE)
                    CloseHandle(_file);
            }
            ExternalSourceLease(const ExternalSourceLease &) = delete;
            ExternalSourceLease &operator=(const ExternalSourceLease &) = delete;
            bool Hash(String &digest) const
            {
                LARGE_INTEGER start{};
                if (_file == INVALID_HANDLE_VALUE || !SetFilePointerEx(_file, start, nullptr, FILE_BEGIN))
                    return false;
                AssetBatchInternal::CryptoProvider provider;
                AssetBatchInternal::Sha256 hash(provider);
                std::array<u8, 64u * 1024u> bytes{};
                DWORD count = 0u;
                do
                {
                    if (!ReadFile(_file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || !hash.Add(bytes.data(), count))
                        return false;
                } while (count != 0u);
                return hash.Finish(digest);
            }
        };
    }

    struct AssetLoader::Impl
    {
        struct Waiter
        {
            Guid _target, _owner;
            const Type *_type = nullptr;
            AssetLoadStatus _status;
            Completion _callback;
            bool _notified = false;
            bool _auto_release = false;
        };
        struct RequiredIdentity
        {
            Guid _authored, _canonical;
            AssetHandleBase _handle;
        };
        struct Flight
        {
            AssetRecord _record;
            AssetHandleBase _handle;
            u64 _generation = 1u, _requested_revision = 0u, _epoch = 0u, _sequence = 0u, _base_revision = 0u;
            i32 _priority = 0;
            bool _running = false, _abandoned = false, _force_reimport = false, _payload_prepared = false, _defer_shader_compile = false;
            EAssetUpdateReason _reason = EAssetUpdateReason::kInitialLoad;
            EAssetUpdateReason _load_reason = EAssetUpdateReason::kInitialLoad;
            std::chrono::steady_clock::time_point _accepted_at;
            std::optional<f64> _cancelled_duration_ms;
            bool _discard_edits = false;
            AssetEditState _discard_edit_state;
            std::set<u64> _waiters;
            std::set<Guid> _parents;
            Vector<AssetReference> _references;
            Vector<AssetDependencySnapshot> _dependencies;
            Vector<RequiredIdentity> _required_identities;
            Ref<AssetPreparedData> _prepared;
            AssetLoadResult _candidate;
            AssetResidencyPin _in_flight_pin;
            std::map<Guid, AssetResidencyPin> _dependency_pins;
            String _error;
        };
        struct Completed
        {
            Guid _owner;
            u64 _generation = 0u, _epoch = 0u;
            bool _payload = false;
            Ref<AssetPreparedData> _prepared;
            AssetReferenceExtraction _extracted;
        };
        struct ExternalPrepare
        {
            Path _path;
            TextureImportSetting _settings;
            String _expected_hash;
            EExternalTextureSourceValidation _validation = EExternalTextureSourceValidation::kSha256;
            u64 _epoch = 0u;
            u32 _max_dimension = 0u;
            u64 _estimate = 0u;
            u32 _admission_bypasses = 0u;
            bool _running = false, _released = false, _exclusive = false;
            ExternalTexturePrepareStatus _status;
            PrepareClock::time_point _accepted_at, _setup_finished_at;
        };
        struct ExternalCompleted
        {
            u64 _id = 0u, _epoch = 0u;
            Ref<const TextureArtifact> _artifact;
            String _hash, _error;
            ExternalTexturePrepareTimings _timings;
            PrepareClock::time_point _worker_finished_at;
        };
        AssetSystem &_system;
        TaskGroup _tasks;
        std::map<Guid, Ref<Flight>> _flights;
        std::map<u64, Waiter> _waiters;
        std::mutex _completion_mutex;
        std::condition_variable _completion_ready;
        Vector<Completed> _completed;
        std::map<u64, ExternalPrepare> _external_prepares;
        Vector<ExternalCompleted> _external_completed;
        ExternalTexturePrepareDiagnostics _external_diagnostics;
        u64 _next_external_id = 0u;
        AssetLoadBudget _budget;
        AssetLoadDiagnostics _diagnostics;
        u64 _next_request_id = 0u, _next_sequence = 0u;
        bool _stopping = false, _pumping = false, _render_boundary_deferred = false;
        explicit Impl(AssetSystem &system) : _system(system) {}

        void ReleaseExternalReservation(ExternalPrepare &request)
        {
            _external_diagnostics._reserved_bytes -= request._status._reserved_bytes;
            request._status._reserved_bytes = 0u;
            request._exclusive = false;
            request._status._artifact.reset();
        }
        void CancelExternal(ExternalPrepare &request)
        {
            if (request._status._state == EAssetRequestState::kQueued)
            {
                const auto cancelled_at = PrepareClock::now();
                request._status._timings._admission_wait_us = ElapsedUs(request._setup_finished_at, cancelled_at);
                request._status._timings._total_us = ElapsedUs(request._accepted_at, cancelled_at);
            }
            request._status._state = EAssetRequestState::kCancelled;
            request._status._error = "External texture preparation cancelled";
            if (!request._running)
                ReleaseExternalReservation(request);
        }
        void CancelAllExternal()
        {
            for (auto &[id, request] : _external_prepares)
                CancelExternal(request);
        }
        void CollectExternal()
        {
            Vector<ExternalCompleted> completed;
            {
                std::lock_guard lock(_completion_mutex);
                completed.swap(_external_completed);
            }
            for (auto &result : completed)
            {
                --_external_diagnostics._running;
                const auto found = _external_prepares.find(result._id);
                if (found == _external_prepares.end())
                {
                    ++_external_diagnostics._discarded_completions;
                    continue;
                }
                auto &request = found->second;
                const auto collected_at = PrepareClock::now();
                result._timings._request_setup_us = request._status._timings._request_setup_us;
                result._timings._completion_wait_us = ElapsedUs(result._worker_finished_at, collected_at);
                result._timings._total_us = ElapsedUs(request._accepted_at, collected_at);
                request._status._timings = result._timings;
                ++_external_diagnostics._completed_workers;
                // Transfer immutable worker measurements on the owner; never share the owner's collector across threads.
                for (const auto &[phase, member] : kPreparePhases)
                    _external_diagnostics._timings.*member += result._timings.*member;
                if (auto *collector = CpuDiagnosticCollector::Current())
                {
                    try
                    {
                        CpuDiagnosticResourceScope resource_scope(ToChar(request._path.wstring()));
                        for (const auto &[phase, member] : kPreparePhases)
                        {
                            if (const auto duration = result._timings.*member; duration != 0u)
                                collector->Record(phase, duration);
                        }
                    }
                    catch (...) {} // Optional resource labeling must not invalidate a prepared artifact.
                }
                request._running = false;
                if (request._released || request._status._state == EAssetRequestState::kCancelled || result._epoch != request._epoch ||
                    request._epoch != _system._impl->_storage.MountEpoch() || _stopping)
                {
                    CancelExternal(request);
                    ++_external_diagnostics._discarded_completions;
                    if (request._released)
                        _external_prepares.erase(found);
                }
                else if (!result._error.empty() || !result._artifact)
                {
                    ReleaseExternalReservation(request);
                    request._status._state = EAssetRequestState::kFailed;
                    request._status._error = result._error.empty() ? "External texture preparation produced no artifact" : std::move(result._error);
                }
                else
                {
                    if (request._max_dimension != 0u)
                    {
                        const auto &artifact = *result._artifact;
                        const u64 retained_bytes = artifact._pixel_data.capacity() +
                            artifact._subresources.capacity() * sizeof(TextureArtifactSubresource) + sizeof(TextureArtifact) + kExternalRetainedOverhead;
                        if (retained_bytes > request._status._reserved_bytes)
                        {
                            ReleaseExternalReservation(request);
                            request._status._state = EAssetRequestState::kFailed;
                            request._status._error = "External preview artifact exceeds its preparation reservation";
                            continue;
                        }
                        // Decode scratch is gone before completion publication. Keep charging the immutable retained payload until Release.
                        _external_diagnostics._reserved_bytes -= request._status._reserved_bytes - retained_bytes;
                        request._status._reserved_bytes = retained_bytes;
                        request._exclusive = false;
                    }
                    request._status._state = EAssetRequestState::kReady;
                    request._status._artifact = std::move(result._artifact);
                    request._status._source_hash = std::move(result._hash);
                    request._status._source_hash_verified = request._validation != EExternalTextureSourceValidation::kReadLease;
                    CpuDiagnosticCollector::Count(request._status._source_hash_verified ? "texture.prepare.sha256_verified" : "texture.prepare.read_lease_ready");
                }
            }
            for (auto &[id, request] : _external_prepares)
                if (request._epoch != _system._impl->_storage.MountEpoch())
                    CancelExternal(request);
        }
        void DispatchExternal()
        {
            if (_stopping)
                return;
            u64 active_budget = kExternalPreviewPrepareBudget;
            u64 preview_barrier = 0u;
            for (const auto &[id, request] : _external_prepares)
            {
                if (preview_barrier == 0u && request._status._state == EAssetRequestState::kQueued && request._max_dimension != 0u &&
                    request._admission_bypasses >= kExternalPreviewMaxAdmissionBypasses)
                    preview_barrier = id;
                if (request._status._reserved_bytes == 0u)
                    continue;
                if (request._exclusive)
                    return;
                if (request._max_dimension == 0u)
                    active_budget = kExternalPrepareBudget;
            }
            Vector<std::pair<u64, ExternalPrepare *>> blocked_previews;
            for (auto &[id, request] : _external_prepares)
            {
                if (_external_diagnostics._running >= kExternalPrepareConcurrency)
                    break;
                // A preview may be bypassed by at most one concurrency window of newer preview admissions. Originals
                // retain their legacy order/admission: callers may need one to complete before releasing an older Ready owner.
                // Ready reservations still require caller consumption/release; this is an admission bound, not a wall-time promise.
                if (preview_barrier != 0u && id > preview_barrier && request._max_dimension != 0u)
                    continue;
                if (request._status._state != EAssetRequestState::kQueued)
                    continue;
                const u64 reserved = _external_diagnostics._reserved_bytes;
                const u64 budget = std::min(active_budget, request._max_dimension == 0u ? kExternalPrepareBudget : kExternalPreviewPrepareBudget);
                // Originals keep their legacy budget. Any estimate above the applicable budget requires an otherwise empty reservation set.
                if (request._estimate > budget ? reserved != 0u : reserved > budget || request._estimate > budget - reserved)
                {
                    if (request._max_dimension != 0u)
                        blocked_previews.emplace_back(id, &request);
                    continue;
                }
                const auto path = request._path;
                const auto settings = request._settings;
                const auto expected = request._expected_hash;
                const auto epoch = request._epoch;
                const auto estimate = request._estimate;
                const auto max_dimension = request._max_dimension;
                const auto validation = request._validation;
                const auto dispatched_at = PrepareClock::now();
                const auto admission_wait_us = ElapsedUs(request._setup_finished_at, dispatched_at);
                const bool submitted = _tasks.Dispatch([this, id, path, settings, expected, epoch, estimate, max_dimension, validation,
                                                        dispatched_at, admission_wait_us]
                {
                    const auto worker_started_at = PrepareClock::now();
                    ExternalCompleted result;
                    result._id = id;
                    result._epoch = epoch;
                    result._timings._worker_started = true;
                    result._timings._admission_wait_us = admission_wait_us;
                    result._timings._pool_wait_us = ElapsedUs(dispatched_at, worker_started_at);
                    WorkerDiagnostics diagnostics;
                    const char *stage = "COM initialization";
                    try
                    {
                        // DecodeExternal can use DirectXTex's WIC mip generator after the source decoder returns.
                        // Keep the worker apartment alive for the complete preparation, not just header/base-image decode.
                        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE)
                            throw std::runtime_error("External texture worker could not initialize COM");
                        struct ComScope
                        {
                            bool _initialized;
                            ~ComScope()
                            {
                                if (_initialized)
                                    CoUninitialize();
                            }
                        } com_scope{SUCCEEDED(com_result)};
                        stage = "source read lease";
                        ExternalSourceLease source(path);
                        AssetBatchInternal::FileStamp before{}, after{};
                        String after_hash;
                        BY_HANDLE_FILE_INFORMATION information{};
                        if (!GetFileInformationByHandle(source._file, &information) ||
                            (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u ||
                            !AssetBatchInternal::FileStamp::Read(source._file, before))
                            throw std::runtime_error("External texture source cannot acquire a stable file identity");
                        stage = "initial source SHA-256";
                        if (validation != EExternalTextureSourceValidation::kReadLease)
                        {
                            CpuDiagnosticScope hash_scope("texture.prepare.hash_before");
                            if (!source.Hash(result._hash) || (validation == EExternalTextureSourceValidation::kSha256 && result._hash != expected))
                                throw std::runtime_error("External texture source SHA-256 differs from the requested snapshot");
                        }
                        stage = "decode memory estimate";
                        u64 current_estimate = 0u;
                        {
                            CpuDiagnosticScope estimate_scope("texture.prepare.header_estimate");
                            if (!TextureImporter::EstimateExternalDecodeMemory(path.wstring(), settings, max_dimension, current_estimate) ||
                                current_estimate > estimate)
                                throw std::runtime_error("External texture source shape changed or exceeds its preparation reservation");
                        }
                        auto artifact = MakeRef<TextureArtifact>();
                        stage = max_dimension == 0u ? "original CPU decode/mips" : "preview CPU decode/resize/mips";
                        const bool decoded = max_dimension == 0u ? TextureImporter::DecodeExternal(path.wstring(), settings, *artifact) :
                            TextureImporter::DecodeExternalPreview(path.wstring(), settings, max_dimension, *artifact);
                        if (!decoded)
                            throw std::runtime_error("External texture CPU decode failed");
                        stage = "final source SHA-256/file identity";
                        if (!AssetBatchInternal::FileStamp::Read(source._file, after) || before != after)
                            throw std::runtime_error("External texture source identity changed during CPU preparation");
                        if (validation != EExternalTextureSourceValidation::kReadLease)
                        {
                            CpuDiagnosticScope hash_scope("texture.prepare.hash_after");
                            if (!source.Hash(after_hash) || after_hash != result._hash)
                                throw std::runtime_error("External texture source changed during CPU preparation");
                        }
                        result._artifact = std::move(artifact);
                    }
                    catch (const std::exception &error)
                    {
                        result._error = String(stage) + ": " + error.what();
                    }
                    catch (...)
                    {
                        result._error = String(stage) + ": unknown external texture preparation exception";
                    }
                    result._timings._hash_before_us = diagnostics.Duration("texture.prepare.hash_before");
                    result._timings._hash_after_us = diagnostics.Duration("texture.prepare.hash_after");
                    result._timings._header_estimate_us = diagnostics.Duration("texture.prepare.header_estimate");
                    result._timings._source_decode_us = diagnostics.Duration("texture.source_decode");
                    result._timings._decompress_us = diagnostics.Duration("texture.decompress");
                    result._timings._resize_us = diagnostics.Duration("texture.preview_resize");
                    result._timings._mips_us = diagnostics.Duration("texture.filter_mips");
                    result._timings._pack_us = diagnostics.Duration("texture.pack_artifact");
                    result._timings._worker_finished = true;
                    result._worker_finished_at = PrepareClock::now();
                    result._timings._worker_us = ElapsedUs(worker_started_at, result._worker_finished_at);
                    {
                        std::lock_guard lock(_completion_mutex);
                        _external_completed.push_back(std::move(result));
                    }
                    _completion_ready.notify_all();
                });
                if (!submitted)
                {
                    request._status._timings._admission_wait_us = admission_wait_us;
                    request._status._timings._total_us = ElapsedUs(request._accepted_at, PrepareClock::now());
                    request._status._state = EAssetRequestState::kFailed;
                    request._status._error = "Background external texture dispatch failed";
                    ++_external_diagnostics._rejected;
                    continue;
                }
                request._running = true;
                request._status._state = EAssetRequestState::kLoading;
                request._status._reserved_bytes = estimate;
                request._exclusive = estimate > budget;
                active_budget = budget;
                _external_diagnostics._reserved_bytes += estimate;
                _external_diagnostics._peak_reserved_bytes = std::max(_external_diagnostics._peak_reserved_bytes, _external_diagnostics._reserved_bytes);
                ++_external_diagnostics._running;
                _external_diagnostics._peak_running = std::max(_external_diagnostics._peak_running, _external_diagnostics._running);
                if (request._max_dimension != 0u)
                {
                    for (auto &[blocked_id, blocked] : blocked_previews)
                    {
                        if (blocked->_admission_bypasses < kExternalPreviewMaxAdmissionBypasses)
                            ++blocked->_admission_bypasses;
                        if (blocked->_admission_bypasses >= kExternalPreviewMaxAdmissionBypasses &&
                            (preview_barrier == 0u || blocked_id < preview_barrier))
                            preview_barrier = blocked_id;
                    }
                }
                if (request._exclusive)
                    break;
            }
        }

        void StartAttempt(const Ref<Flight> &flight, EAssetUpdateReason reason)
        {
            flight->_accepted_at = std::chrono::steady_clock::now();
            flight->_load_reason = reason;
            flight->_cancelled_duration_ms.reset();
            if (!_system._impl->_is_notifying)
                _system._impl->_asset_registry.BeginLoadMetrics(flight->_handle, flight->_requested_revision, reason);
        }
        Ref<Flight> Ensure(const AssetRecord &record, i32 priority, EAssetUpdateReason reason = EAssetUpdateReason::kInitialLoad)
        {
            if (const auto found = _flights.find(record._guid); found != _flights.end())
            {
                auto flight = found->second;
                flight->_priority = std::max(priority, flight->_priority);
                if (flight->_abandoned)
                {
                    flight->_abandoned = false;
                    flight->_in_flight_pin = _system.PinAsset(record._guid, EAssetPinReason::kInFlight);
                    ++flight->_generation;
                    flight->_prepared.reset();
                    flight->_candidate = {};
                    flight->_payload_prepared = false;
                    flight->_error.clear();
                    flight->_record = record;
                    flight->_handle = _system._impl->_asset_registry.FindHandle(record._guid);
                    flight->_base_revision = flight->_handle.GetRevision();
                    flight->_requested_revision = _system._impl->_is_notifying ? 0u : _system._impl->_asset_registry.MarkUpdating(flight->_handle);
                    flight->_epoch = _system._impl->_storage.MountEpoch();
                    StartAttempt(flight, reason);
                }
                return flight;
            }
            auto flight = std::make_shared<Flight>();
            flight->_record = record;
            flight->_in_flight_pin = _system.PinAsset(record._guid, EAssetPinReason::kInFlight);
            flight->_handle = _system._impl->_asset_registry.FindHandle(record._guid);
            flight->_base_revision = flight->_handle.GetRevision();
            flight->_requested_revision = _system._impl->_is_notifying ? 0u : _system._impl->_asset_registry.MarkUpdating(flight->_handle);
            flight->_epoch = _system._impl->_storage.MountEpoch();
            flight->_priority = priority;
            flight->_sequence = ++_next_sequence;
            StartAttempt(flight, reason);
            _flights.emplace(record._guid, flight);
            return flight;
        }
        bool HasDemand(const Flight &flight) const { return !flight._waiters.empty() || !flight._parents.empty(); }
        bool RequiresGraphics(const Type *type) const
        {
            return AssetSystem::IsTypeCompatible(Render::Texture::StaticType(), type) || AssetSystem::IsTypeCompatible(Render::Mesh::StaticType(), type) ||
                   type == Render::Shader::StaticType() || type == Render::ComputeShader::StaticType() || type == Render::RayTracingShader::StaticType() ||
                   type == Render::Material::StaticType();
        }
        void DropDependencies(const Ref<Flight> &flight)
        {
            const auto owner = flight->_record._guid;
            for (auto &[guid, dependency]: _flights)
            {
                if (guid != owner && dependency->_parents.erase(owner) && !HasDemand(*dependency))
                    Abandon(dependency);
            }
            flight->_dependency_pins.clear();
            flight->_references.clear();
            flight->_dependencies.clear();
            flight->_required_identities.clear();
        }
        void Abandon(const Ref<Flight> &flight)
        {
            if (flight->_abandoned)
                return;
            flight->_abandoned = true;
            flight->_cancelled_duration_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - flight->_accepted_at).count();
            flight->_in_flight_pin.Reset();
            ++flight->_generation;
            flight->_prepared.reset();
            flight->_candidate = {};
            if (!_system._impl->_is_notifying)
            {
                _system._impl->_asset_registry.MarkLoadCancelled(flight->_handle, flight->_requested_revision);
                _system._impl->_asset_registry.FinishLoadMetrics(flight->_handle, flight->_requested_revision, *flight->_cancelled_duration_ms);
            }
            DropDependencies(flight);
        }
        void Finish(const Ref<Flight> &flight, String error = {})
        {
            if (!error.empty())
                _system._impl->_asset_registry.MarkUpdateFailed(flight->_handle, error, flight->_requested_revision);
            const auto duration_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - flight->_accepted_at).count();
            _system._impl->_asset_registry.FinishLoadMetrics(flight->_handle, flight->_requested_revision, duration_ms);
            for (const auto id: flight->_waiters)
            {
                const auto found = _waiters.find(id);
                if (found == _waiters.end() || found->second._status.IsTerminal())
                    continue;
                auto &waiter = found->second;
                waiter._status._error = error;
                waiter._status._state = error.empty() ? EAssetRequestState::kReady : EAssetRequestState::kFailed;
                if (error.empty())
                {
                    auto handle = _system._impl->_asset_registry.FindHandle(waiter._target);
                    waiter._status._object = handle.ResolveMutableSnapshot();
                    waiter._status._revision = handle.GetRevision();
                    if (!waiter._status._object || !AssetSystem::IsTypeCompatible(waiter._type, waiter._status._object->GetType()))
                    {
                        waiter._status._state = EAssetRequestState::kFailed;
                        waiter._status._error = "Published group has no compatible requested child";
                        waiter._status._object.reset();
                    }
                }
            }
            if (!error.empty())
            {
                for (const auto &parent: flight->_parents)
                    if (const auto found = _flights.find(parent); found != _flights.end() && found->second->_error.empty())
                    {
                        const auto &references = found->second->_references;
                        const bool strict = std::any_of(references.begin(), references.end(),
                                                        [&](const AssetReference &reference)
                                                        {
                                                            return reference._kind == EAssetReferenceKind::kRuntimeRequired &&
                                                                   reference._owner_guid == flight->_record._guid && !reference._allow_unresolved;
                                                        });
                        if (strict)
                            found->second->_error = "Required dependency " + flight->_record._guid.ToString() + ": " + error;
                        else
                            LOG_WARNING("ASSET_DEPENDENCY_FALLBACK asset={} dependency={} error={}", found->second->_record._uri,
                                        flight->_record._guid.ToString(), error);
                    }
            }
            flight->_waiters.clear();
            flight->_parents.clear();
            DropDependencies(flight);
            flight->_in_flight_pin.Reset();
            _flights.erase(flight->_record._guid);
        }
        bool Validate(const Ref<Flight> &flight) const
        {
            const auto record = _system._impl->_database.Find(flight->_record._guid);
            const auto state = flight->_handle.ReadState();
            return !_stopping && !flight->_abandoned && record && record->_uri == flight->_record._uri && record->_type == flight->_record._type &&
                   flight->_epoch == _system._impl->_storage.MountEpoch() && flight->_handle.IsValid() && state._requested_revision == flight->_requested_revision &&
                   state._revision == flight->_base_revision &&
                   (!flight->_discard_edits || (_system._impl->_editor.EditState(record->_guid)._revision == flight->_discard_edit_state._revision &&
                                               _system._impl->_editor.EditState(record->_guid)._saved_revision == flight->_discard_edit_state._saved_revision &&
                                               _system._impl->_editor.EditState(record->_guid)._next_revision == flight->_discard_edit_state._next_revision));
        }
        void ResolveReferences(const Ref<Flight> &flight, Vector<AssetReference> references)
        {
            // A Scene document describes assets; only an explicit instance preparation requests their payloads.
            if (flight->_record._type == SceneAssetDocument::StaticType())
            {
                for (auto &reference : references)
                {
                    if (reference._kind == EAssetReferenceKind::kRuntimeRequired)
                    {
                        reference._kind = EAssetReferenceKind::kOptionalRuntime;
                    }
                }
            }
            if (flight->_record._type == Render::Mesh::StaticType() || flight->_record._type == Render::SkeletonMesh::StaticType())
            {
                rapidjson::Document document;
                document.Parse(flight->_prepared->_document_text.c_str());
                const auto add_registered = [&](const String &uri, const char *origin, const Type *expected)
                {
                    const auto record = _system._impl->_database.Find(uri);
                    if (record && AssetSystem::IsTypeCompatible(expected, record->_type))
                    {
                        AssetReference reference;
                        reference._guid = record->_guid;
                        reference._origin_field = origin;
                        reference._allow_unresolved = StringView(origin) == "EmbeddedMaterial.Texture";
                        references.push_back(std::move(reference));
                    }
                };
                bool embedded =
                        !document.IsObject() || !document.HasMember("_materials") || !document["_materials"].IsArray() || document["_materials"].Empty();
                if (document.IsObject() && document.HasMember("_materials") && document["_materials"].IsArray())
                    for (const auto &material: document["_materials"].GetArray())
                        embedded = embedded || (material.IsString() && StringView(material.GetString()).empty());
                if (document.IsObject() && document.HasMember("_embedded_materials") && document["_embedded_materials"].IsArray())
                    for (const auto &material: document["_embedded_materials"].GetArray())
                    {
                        embedded = true;
                        if (material.IsObject() && material.HasMember("_texture_paths") && material["_texture_paths"].IsArray())
                            for (const auto &texture: material["_texture_paths"].GetArray())
                                if (texture.IsString())
                                    add_registered(texture.GetString(), "EmbeddedMaterial.Texture", Render::Texture2D::StaticType());
                    }
                if (embedded)
                    add_registered("engine://Shaders/hlsl/defered_standard_lit.alasset", "EmbeddedMaterial.StandardShader", Render::Shader::StaticType());
            }
            flight->_record._dependencies.clear();
            for (auto &reference: references)
            {
                const auto record = reference._guid.IsEmpty() ? _system._impl->_database.Find(reference._uri) : _system._impl->_database.Find(reference._guid);
                if (!record)
                {
                    const bool source_declaration = flight->_record._type == ScriptAsset::StaticType() && !reference._expected_type.empty();
                    if ((reference._kind == EAssetReferenceKind::kRuntimeRequired && !reference._allow_unresolved) || source_declaration)
                        flight->_error =
                                "Missing asset at " + reference._origin_field + ": " + (reference._uri.empty() ? reference._guid.ToString() : reference._uri);
                    else if (!reference._guid.IsEmpty())
                    {
                        flight->_record._dependencies.emplace_back(reference._guid, reference._dependency_type);
                        if (reference._allow_unresolved)
                            LOG_WARNING("ASSET_DEPENDENCY_FALLBACK asset={} origin={} dependency={} (unresolved identity)", flight->_record._uri,
                                        reference._origin_field, reference._guid.ToString());
                    }
                    continue;
                }
                if (!reference._expected_type.empty() &&
                    (reference._kind == EAssetReferenceKind::kRuntimeRequired || flight->_record._type == ScriptAsset::StaticType()))
                {
                    const bool script_declaration = flight->_record._type == ScriptAsset::StaticType();
                    bool compatible = false;
                    const bool type_alias = reference._expected_type == "Prefab" || reference._expected_type == "Widget" ||
                                            reference._expected_type == "InputAction" || reference._expected_type == "Script";
                    if (script_declaration || type_alias)
                        compatible = ScriptAssetValue::IsTypeCompatible(reference._expected_type, record->_type);
                    else
                    {
                        for (auto *type = record->_type; type; type = type->BaseType())
                        {
                            const auto name = type->FullName();
                            const auto separator = name.rfind("::");
                            compatible = compatible || name == reference._expected_type ||
                                         (separator != String::npos && name.substr(separator + 2u) == reference._expected_type);
                        }
                    }
                    bool valid_identity = true;
                    if (script_declaration)
                    {
                        const auto owner = record->_sub_asset ? _system._impl->_database.Find(record->_sub_asset->_owner_guid) : record;
                        AssetDocumentHeader header;
                        valid_identity = record->_domain != EAssetDomain::kEditor && owner &&
                                         LoadAssetDocumentHeader(_system._impl->_storage.ResolvePath(owner->_uri).wstring(), header) &&
                                         Guid(header._guid) == owner->_guid && FindAssetType(header._asset_type) == owner->_type;
                    }
                    if (!compatible || !valid_identity)
                    {
                        if (reference._allow_unresolved && !script_declaration)
                        {
                            flight->_record._dependencies.emplace_back(record->_guid, reference._dependency_type);
                            LOG_WARNING("ASSET_DEPENDENCY_FALLBACK asset={} origin={} dependency={} (incompatible target)", flight->_record._uri,
                                        reference._origin_field, record->_guid.ToString());
                        }
                        else
                            flight->_error = "Asset declaration identity/type/domain mismatch at " + reference._origin_field;
                        continue;
                    }
                }
                if (reference._guid.IsEmpty())
                    reference._guid = record->_guid;
                reference._owner_guid = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
                flight->_record._dependencies.emplace_back(record->_guid, reference._dependency_type);
                if (reference._kind == EAssetReferenceKind::kRuntimeRequired && reference._owner_guid == flight->_record._guid && !record->_sub_asset)
                {
                    flight->_error = "Required dependency cycle: " + record->_guid.ToString() + " [" + reference._origin_field + "] -> self";
                    continue;
                }
                if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._owner_guid == flight->_record._guid)
                    continue;
                if (!flight->_dependency_pins.contains(reference._owner_guid))
                    flight->_dependency_pins.emplace(reference._owner_guid, _system.PinAsset(reference._owner_guid, EAssetPinReason::kDependency));
                if (!_system._impl->_asset_registry.FindHandle(record->_guid).Resolve())
                {
                    const auto owner = _system._impl->_database.Find(reference._owner_guid);
                    if (!owner)
                    {
                        flight->_error = "Missing canonical owner at " + reference._origin_field;
                        continue;
                    }
                    const auto dependency_state = _system._impl->_asset_registry.FindHandle(owner->_guid).ReadState();
                    if (dependency_state._state == EAssetLoadState::kFailed && !_flights.contains(owner->_guid))
                    {
                        if (!reference._allow_unresolved)
                            flight->_error = "Required dependency previously failed at " + reference._origin_field + ": " + dependency_state._last_error;
                        else
                            LOG_WARNING("ASSET_DEPENDENCY_FALLBACK asset={} origin={} dependency={} error={}", flight->_record._uri, reference._origin_field,
                                        reference._guid.ToString(), dependency_state._last_error);
                        continue;
                    }
                    Ensure(*owner, flight->_priority)->_parents.insert(flight->_record._guid);
                }
            }
            std::map<Guid, EAssetDependencyType> merged;
            for (const auto &dependency: flight->_record._dependencies)
            {
                const auto found = merged.find(dependency._guid);
                if (found == merged.end())
                    merged.emplace(dependency._guid, dependency._type);
                else if (found->second != dependency._type)
                    found->second = EAssetDependencyType::kBuildAndRuntime;
            }
            flight->_record._dependencies.clear();
            for (const auto &[guid, kind]: merged)
                flight->_record._dependencies.emplace_back(guid, kind);
            flight->_record._dependency_origins.clear();
            flight->_record._dependency_origins.reserve(references.size());
            for (const auto &reference : references)
            {
                if (!reference._guid.IsEmpty() || !reference._uri.empty())
                    flight->_record._dependency_origins.push_back({reference._guid, reference._uri, reference._dependency_type, reference._origin_field});
            }
            flight->_record._dependency_state = EAssetDependencyState::kComplete;
            flight->_references = std::move(references);
        }
        bool NeedsPayload(const Flight &flight) const
        {
            return flight._record._type == Render::Texture2D::StaticType() || flight._record._type == Render::Mesh::StaticType() ||
                   flight._record._type == Render::SkeletonMesh::StaticType();
        }
        void Collect()
        {
            // Notification-time requests/cancellations defer Registry mutation to this stable owner boundary.
            for (auto &[guid, flight]: _flights)
            {
                if (flight->_abandoned)
                {
                    _system._impl->_asset_registry.MarkLoadCancelled(flight->_handle, flight->_requested_revision);
                    if (flight->_cancelled_duration_ms)
                        _system._impl->_asset_registry.FinishLoadMetrics(flight->_handle, flight->_requested_revision, *flight->_cancelled_duration_ms);
                }
                else if (!flight->_requested_revision && !_stopping)
                {
                    flight->_base_revision = flight->_handle.GetRevision();
                    flight->_requested_revision = _system._impl->_asset_registry.MarkUpdating(flight->_handle);
                    _system._impl->_asset_registry.BeginLoadMetrics(flight->_handle, flight->_requested_revision, flight->_load_reason);
                    if (!flight->_requested_revision)
                        flight->_error = "Queued asset identity was invalidated before dispatch";
                }
            }
            Vector<Completed> completed;
            {
                std::lock_guard lock(_completion_mutex);
                completed.swap(_completed);
            }
            for (auto &result: completed)
            {
                if (_diagnostics._running)
                    --_diagnostics._running;
                const auto found = _flights.find(result._owner);
                if (found == _flights.end())
                {
                    ++_diagnostics._discarded_completions;
                    continue;
                }
                auto flight = found->second;
                flight->_running = false;
                if (result._generation != flight->_generation || result._epoch != flight->_epoch || !Validate(flight))
                {
                    ++_diagnostics._discarded_completions;
                    if (flight->_abandoned || !HasDemand(*flight))
                    {
                        // A deleted identity must not leave an artifact written after authoring's earlier cleanup.
                        if (!_system._impl->_database.Find(result._owner) && _system._impl->_storage.Cache() && !_system._impl->_storage.Cache()->RemoveArtifacts(result._owner))
                            _system._impl->_pending_artifact_cleanup_guids.push(result._owner);
                        _flights.erase(result._owner);
                    }
                    else if (flight->_epoch != _system._impl->_storage.MountEpoch() && flight->_record._domain != EAssetDomain::kProject)
                    {
                        flight->_epoch = _system._impl->_storage.MountEpoch();
                        ++flight->_generation;
                        flight->_prepared.reset();
                        flight->_candidate = {};
                        flight->_payload_prepared = false;
                        DropDependencies(flight);
                    }
                    else if (result._generation == flight->_generation)
                        Finish(flight, "Asset request invalidated before integration");
                    continue;
                }
                flight->_prepared = std::move(result._prepared);
                flight->_payload_prepared = result._payload;
                if (flight->_prepared)
                    _system._impl->_asset_registry.RecordArtifactLookup(flight->_handle, flight->_requested_revision, flight->_prepared->_artifact_lookup);
                if (!flight->_prepared)
                    flight->_error = "Handler produced no preparation result";
                else if (!flight->_prepared->_error.empty())
                    flight->_error = flight->_prepared->_error;
                else if (!result._extracted._errors.empty())
                    flight->_error = result._extracted._errors.front();
                else
                {
                    _diagnostics._last_worker_thread_id = flight->_prepared->_worker_thread_id;
                    _diagnostics._worker_payload_bytes += flight->_prepared->_prepared_payload_bytes;
                    if (flight->_prepared->_payload_kind == "native-decode")
                        ++_diagnostics._native_decode_prepares;
                    if (flight->_prepared->_payload_kind == "artifact-hydration")
                        ++_diagnostics._artifact_hydration_prepares;
                    if (result._payload && flight->_record._type == Render::Texture2D::StaticType())
                        ++_diagnostics._texture_worker_prepares;
                    if (result._payload && (flight->_record._type == Render::Mesh::StaticType() || flight->_record._type == Render::SkeletonMesh::StaticType()))
                        ++_diagnostics._mesh_worker_prepares;
                    if (!result._payload)
                        ResolveReferences(flight, std::move(result._extracted._references));
                }
            }
            if (_diagnostics._running == 0u && _external_diagnostics._running == 0u)
                _tasks.Wait();
        }
        void DetectCycles()
        {
            std::map<Guid, u8> colors;
            Vector<std::pair<Guid, String>> chain;
            std::function<void(const Guid &)> visit = [&](const Guid &guid)
            {
                const auto found = _flights.find(guid);
                if (found == _flights.end() || found->second->_abandoned || colors[guid] == 2u)
                    return;
                if (colors[guid] == 1u)
                {
                    String error = "Required dependency cycle: ";
                    for (const auto &[node, origin]: chain)
                        error += node.ToString() + " [" + origin + "] -> ";
                    error += guid.ToString();
                    for (const auto &[node, origin]: chain)
                        _flights.at(node)->_error = error;
                    return;
                }
                colors[guid] = 1u;
                chain.emplace_back(guid, "owner");
                for (const auto &reference: found->second->_references)
                {
                    if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._owner_guid == guid)
                        continue;
                    chain.back().second = reference._origin_field;
                    visit(reference._owner_guid);
                }
                chain.pop_back();
                colors[guid] = 2u;
            };
            for (const auto &[guid, flight]: _flights)
                visit(guid);
        }
        bool DependenciesReady(const Ref<Flight> &flight)
        {
            flight->_dependencies.clear();
            flight->_required_identities.clear();
            for (const auto &reference: flight->_references)
            {
                if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._owner_guid == flight->_record._guid)
                    continue;
                const auto record = _system._impl->_database.Find(reference._guid);
                auto snapshot = record ? _system._impl->_asset_registry.FindHandle(record->_guid).ResolveMutableSnapshot() : Ref<Object>{};
                if (!snapshot)
                {
                    if (reference._allow_unresolved && (!record || !_flights.contains(reference._owner_guid)))
                        continue;
                    if (!record || !_flights.contains(reference._owner_guid))
                        flight->_error = "Required dependency unavailable at " + reference._origin_field;
                    return false;
                }
                flight->_required_identities.push_back({reference._guid, record->_guid, _system._impl->_asset_registry.FindHandle(record->_guid)});
                flight->_dependencies.push_back({reference._guid, snapshot});
                if (reference._guid != record->_guid)
                    flight->_dependencies.push_back({record->_guid, std::move(snapshot)});
            }
            return true;
        }
        void Dispatch()
        {
            Vector<Ref<Flight>> queued;
            for (const auto &[guid, flight]: _flights)
                if (!flight->_running && flight->_error.empty() && !flight->_abandoned && HasDemand(*flight) &&
                    (!flight->_prepared || (NeedsPayload(*flight) && !flight->_payload_prepared && DependenciesReady(flight))))
                    queued.push_back(flight);
            std::sort(queued.begin(), queued.end(),
                      [](const auto &a, const auto &b) { return a->_priority != b->_priority ? a->_priority > b->_priority : a->_sequence < b->_sequence; });
            for (const auto &flight: queued)
            {
                if (_diagnostics._running >= _budget._max_concurrent_loads)
                    break;
                if (_system._impl->_cpu_only && RequiresGraphics(flight->_record._type))
                {
                    flight->_error = "Asset dependency requires graphics unavailable in this CPU-only runtime";
                    continue;
                }
                if (!Core::ThreadPool::TryGet())
                {
                    flight->_error = "Asset loading requires the runtime-owned background ThreadPool";
                    continue;
                }
                const auto handler = _system.FindAssetHandler(flight->_record._type);
                if (!handler)
                {
                    flight->_error = "Asset handler is missing";
                    continue;
                }
                AssetPrepareContext context;
                context._system_path = _system._impl->_storage.ResolvePath(flight->_record._uri);
                context._derived_data_cache = _system._impl->_storage.Cache();
                context._force_reimport = flight->_force_reimport;
                for (const auto &mount: _system._impl->_storage.Mounts())
                    context._mount_roots.emplace_back(mount._scheme, mount._asset_root);
                RuntimeCookedPayload payload;
                if (_system._impl->_storage.FindCookedPayload(flight->_record._guid, payload))
                {
                    context._has_runtime_payload = true;
                    context._runtime_payload_path = payload._path;
                    context._runtime_artifact_key = payload._artifact_key;
                }
                if (flight->_prepared)
                    context._document_text = flight->_prepared->_document_text;
                const auto generation = flight->_generation;
                const auto epoch = flight->_epoch;
                const auto record = flight->_record;
                const auto type_name = AssetTypeName(record._type);
                const bool payload_phase = flight->_prepared != nullptr && NeedsPayload(*flight);
                const auto submitted = _tasks.Dispatch(
                        [this, record, context, handler, generation, epoch, type_name, payload_phase]() mutable
                        {
                            Completed result;
                            result._owner = record._guid;
                            result._generation = generation;
                            result._epoch = epoch;
                            result._payload = payload_phase;
                            context._record = &record;
                            try
                            {
                                // Discover references before expensive payload preparation; only leaves enter Mesh/Texture hydration.
                                const bool split_payload = record._type == Render::Texture2D::StaticType() || record._type == Render::Mesh::StaticType() ||
                                                           record._type == Render::SkeletonMesh::StaticType();
                                result._prepared = split_payload && !payload_phase ? handler->IAssetHandler::Prepare(context) : handler->Prepare(context);
                                if (result._prepared && result._prepared->_error.empty() && !payload_phase)
                                {
                                    result._extracted = ExtractAssetDocumentReferences(type_name, result._prepared->_document_text);
                                    if (record._type == ScriptAsset::StaticType())
                                    {
                                        auto source = ExtractScriptAssetReferences(result._prepared->_source_text);
                                        result._extracted._references.insert(result._extracted._references.end(), source._references.begin(),
                                                                             source._references.end());
                                        result._extracted._errors.insert(result._extracted._errors.end(), source._errors.begin(), source._errors.end());
                                    }
                                }
                            }
                            catch (const std::exception &error)
                            {
                                result._prepared = std::make_shared<AssetPreparedData>();
                                result._prepared->_error = error.what();
                            }
                            catch (...)
                            {
                                result._prepared = std::make_shared<AssetPreparedData>();
                                result._prepared->_error = "Unknown asset prepare exception";
                            }
                            {
                                std::lock_guard lock(_completion_mutex);
                                _completed.push_back(std::move(result));
                            }
                            _completion_ready.notify_one();
                        });
                if (!submitted)
                {
                    flight->_error = "Background asset prepare dispatch failed";
                    continue;
                }
                flight->_running = true;
                _system._impl->_asset_registry.MarkLoading(flight->_handle, flight->_requested_revision);
                ++_diagnostics._prepare_count;
                ++_diagnostics._running;
                _diagnostics._peak_running = std::max(_diagnostics._peak_running, _diagnostics._running);
                for (const auto id: flight->_waiters)
                    if (const auto waiter = _waiters.find(id); waiter != _waiters.end())
                        waiter->second._status._state = EAssetRequestState::kLoading;
            }
        }
        void Notify()
        {
            Vector<u64> ready;
            for (const auto &[id, waiter]: _waiters)
                if (!waiter._notified && waiter._status.IsTerminal())
                    ready.push_back(id);
            for (const auto id: ready)
            {
                if (_stopping)
                    break;
                const auto found = _waiters.find(id);
                if (found == _waiters.end())
                    continue;
                auto callback = std::move(found->second._callback);
                const auto status = found->second._status;
                const auto auto_release = found->second._auto_release;
                found->second._notified = true;
                _system._impl->_is_notifying = true;
                try
                {
                    if (callback)
                        callback(status);
                }
                catch (const std::exception &error)
                {
                    LOG_ERROR("Asset completion observer failed: {}", error.what());
                }
                catch (...)
                {
                    LOG_ERROR("Asset completion observer failed");
                }
                _system._impl->_is_notifying = false;
                if (auto_release)
                    _waiters.erase(id);
            }
        }
        Vector<Render::GpuResource *> Uploads(const Flight &flight) const
        {
            Vector<Render::GpuResource *> resources;
            if (const auto texture = std::dynamic_pointer_cast<Render::Texture>(flight._candidate._object))
                resources.push_back(texture.get());
            if (const auto mesh = std::dynamic_pointer_cast<Render::Mesh>(flight._candidate._object))
            {
                if (mesh->GetVertexBuffer())
                    resources.push_back(mesh->GetVertexBuffer().get());
                for (u16 index = 0u; index < mesh->SubmeshCount(); ++index)
                    if (mesh->GetIndexBuffer(index))
                        resources.push_back(mesh->GetIndexBuffer(index).get());
            }
            for (const auto &child: flight._candidate._sub_assets)
                if (const auto material = std::dynamic_pointer_cast<Render::Material>(child._object))
                    for (const auto &[property, texture]: material->BoundTextures())
                        if (texture)
                            resources.push_back(texture.get());
            return resources;
        }
        bool PublishIfUsable(const Ref<Flight> &flight)
        {
            for (const auto &dependency: flight->_required_identities)
            {
                const auto record = _system._impl->_database.Find(dependency._authored);
                if (!record || record->_guid != dependency._canonical || !dependency._handle.IsValid() || !dependency._handle.Resolve())
                {
                    Finish(flight, "Required dependency identity invalidated before publication: " + dependency._authored.ToString());
                    return true;
                }
            }
            for (auto *resource: Uploads(*flight))
                if (!resource->IsReady())
                    return false;
            if (!Validate(flight))
            {
                Finish(flight, "Asset changed before GPU-usable publication");
                return true;
            }
            // First publication owns a new isolated candidate; replacing a published version needs the destructive boundary.
            if (flight->_handle.Resolve() && Render::g_pGfxContext != nullptr &&
                !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Asset publication"))
            {
                _render_boundary_deferred = true;
                return false;
            }
            auto residency = std::make_shared<AssetVersionResidency>();
            for (const auto &[owner, pin] : flight->_dependency_pins)
            {
                residency->_owners.push_back(owner);
                residency->_pins.push_back(pin);
            }
            std::set<ObjectId> snapshots;
            for (const auto &dependency : flight->_dependencies)
                if (dependency._object && snapshots.insert(dependency._object->ID()).second)
                {
                    const auto record = _system._impl->_database.Find(dependency._guid);
                    residency->_snapshots.push_back(dependency._object);
                    residency->_snapshot_owners.push_back(record && record->_sub_asset ? record->_sub_asset->_owner_guid : dependency._guid);
                }
            flight->_candidate._residency = std::move(residency);
            Vector<AssetPublishedEvent> events;
            const auto committed = _system.CommitCandidate(flight->_record, std::move(flight->_candidate), flight->_reason, flight->_requested_revision,
                                                           flight->_base_revision, &events);
            if (!committed)
                Finish(flight, committed._message);
            else
            {
                if (flight->_discard_edits)
                {
                    auto restored = flight->_discard_edit_state;
                    restored.MarkModified();
                    restored.MarkSaved(restored._revision);
                    _system._impl->_database.SetEditState(flight->_record._guid, restored);
                    _system.RefreshDirtyResidency(flight->_record._guid);
                }
                ++_diagnostics._commit_count;
                Finish(flight);
                _system.NotifyPublishedGroup(events);
            }
            return true;
        }
        bool WaitForSubmittedUploads()
        {
            for (const auto &[guid, flight]: _flights)
                if (flight->_candidate._object)
                    for (auto *resource: Uploads(*flight))
                        if (!resource->IsReady())
                        {
                            const auto fence = resource->CreationFence();
                            if (fence == ~u64(0))
                                throw std::logic_error("Asset upload prefix did not produce a submitted creation fence");
                            if (fence != 0u)
                            {
                                Render::GraphicsContext::Get().WaitForFence(fence);
                                return true;
                            }
                        }
            return false;
        }
        void Pump()
        {
            if (_stopping || _pumping)
                return;
            struct Guard
            {
                bool &_value;
                ~Guard() { _value = false; }
            } guard{_pumping};
            _pumping = true;
            _render_boundary_deferred = false;
            CollectExternal();
            Collect();
            std::erase_if(_flights, [](const auto &entry) { return entry.second->_abandoned && !entry.second->_running; });
            for (auto &[guid, flight]: _flights)
            {
                if (flight->_epoch != _system._impl->_storage.MountEpoch() && flight->_record._domain != EAssetDomain::kProject && !flight->_running)
                {
                    flight->_epoch = _system._impl->_storage.MountEpoch();
                    ++flight->_generation;
                    flight->_prepared.reset();
                    flight->_payload_prepared = false;
                    flight->_candidate = {};
                    DropDependencies(flight);
                }
            }
            DetectCycles();
            Vector<Ref<Flight>> flights;
            for (const auto &[guid, flight]: _flights)
                flights.push_back(flight);
            std::sort(flights.begin(), flights.end(),
                      [](const auto &a, const auto &b) { return a->_priority != b->_priority ? a->_priority > b->_priority : a->_sequence < b->_sequence; });
            u32 integrated = 0u;
            const auto tick_start = std::chrono::steady_clock::now();
            for (const auto &flight: flights)
            {
                if (flight->_abandoned || flight->_running)
                    continue;
                const auto elapsed = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - tick_start).count();
                if (integrated >= _budget._max_integrate_count || (integrated && elapsed >= _budget._integration_budget_ms))
                    break;
                if (flight->_candidate._object)
                {
                    const auto start = std::chrono::steady_clock::now();
                    try
                    {
                        if (PublishIfUsable(flight))
                            ++integrated;
                    }
                    catch (const std::exception &error)
                    {
                        Finish(flight, error.what());
                    }
                    _diagnostics._last_integration_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
                    _diagnostics._last_integration_type = flight->_record._type->FullName();
                    if (_diagnostics._last_integration_ms > _budget._integration_budget_ms)
                        ++_diagnostics._integration_overruns;
                    continue;
                }
                if (!flight->_error.empty())
                {
                    Finish(flight, flight->_error);
                    continue;
                }
                if (!flight->_prepared || (NeedsPayload(*flight) && !flight->_payload_prepared) || !DependenciesReady(flight))
                    continue;
                if (!Validate(flight))
                {
                    Finish(flight, "Asset changed before owner integration");
                    continue;
                }
                // Initial render-time loads construct new owners; only replacement can revoke an already borrowed current version.
                if (flight->_handle.Resolve() && Render::g_pGfxContext != nullptr &&
                    !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Asset integration"))
                {
                    _render_boundary_deferred = true;
                    continue;
                }
                const auto start = std::chrono::steady_clock::now();
                try
                {
                    // CPU quiescence precedes domain construction; no GPU-idle boundary or partially integrated candidate.
                    rapidjson::Document document;
                    document.Parse(flight->_prepared->_document_text.c_str(), flight->_prepared->_document_text.size());
                    if (document.HasParseError() || !document.IsObject() || !document.HasMember("_header") || !document["_header"].IsObject() ||
                        !document["_header"].HasMember("_guid") || !document["_header"]["_guid"].IsString() ||
                        Guid(document["_header"]["_guid"].GetString()) != flight->_record._guid || !document["_header"].HasMember("_asset_type") ||
                        !document["_header"]["_asset_type"].IsString() ||
                        FindAssetType(document["_header"]["_asset_type"].GetString()) != flight->_record._type)
                        throw std::runtime_error("Prepared document identity/type conflicts with Catalog");
                    AssetLoadContext context;
                    context._record = &flight->_record;
                    context._storage = &_system._impl->_storage;
                    context._resource_mgr = &_system;
                    context._prepared = flight->_prepared;
                    context._dependencies = flight->_dependencies;
                    context._system_path = _system._impl->_storage.ResolvePath(flight->_record._uri);
                    context._force_reimport = flight->_force_reimport;
                    context._derived_data_cache = _system._impl->_storage.Cache();
                    ShaderImportSetting shader_setting;
                    shader_setting._defer_compile = flight->_defer_shader_compile;
                    context._import_setting = &shader_setting;
                    RuntimeCookedPayload payload;
                    if (_system._impl->_storage.FindCookedPayload(flight->_record._guid, payload))
                    {
                        context._has_runtime_payload = true;
                        context._runtime_payload_path = payload._path;
                        context._runtime_artifact_key = payload._artifact_key;
                    }
                    ++_system._impl->_handler_load_count;
                    auto candidate = _system.FindAssetHandler(flight->_record._type)->Load(context);
                    _system._impl->_asset_registry.RecordArtifactLookup(flight->_handle, flight->_requested_revision, candidate._artifact_lookup);
                    ++_diagnostics._integrate_count;
                    if (!candidate)
                        throw std::runtime_error(candidate._error.empty() ? "Asset integration returned no candidate" : candidate._error);
                    candidate._dependencies = flight->_record._dependencies;
                    candidate._dependency_origins = flight->_record._dependency_origins;
                    candidate._dependency_state = EAssetDependencyState::kComplete;
                    flight->_candidate = std::move(candidate);
                    if (!Uploads(*flight).empty())
                        Render::GraphicsContext::Get().FlushPendingCommands();
                    PublishIfUsable(flight);
                }
                catch (const std::exception &error)
                {
                    Finish(flight, error.what());
                }
                ++integrated;
                _diagnostics._last_integration_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
                _diagnostics._last_integration_type = flight->_record._type->FullName();
                if (_diagnostics._last_integration_ms > _budget._integration_budget_ms)
                    ++_diagnostics._integration_overruns;
            }
            Dispatch();
            DispatchExternal();
            Notify();
        }
    };

    AssetLoader::AssetLoader(AssetSystem &system) : _impl(std::make_unique<Impl>(system)) {}
    AssetLoader::~AssetLoader()
    {
        BeginShutdown();
        Drain();
    }
    ExternalTexturePrepareTicket AssetLoader::RequestExternalTexturePrepare(const Path &path, const TextureImportSetting &setting,
                                                                             String expected_source_hash, u32 max_dimension,
                                                                             EExternalTextureSourceValidation validation)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        if (state._external_prepares.size() >= kExternalPrepareTickets || state._next_external_id == std::numeric_limits<u64>::max())
        {
            ++state._external_diagnostics._rejected;
            return {};
        }
        const auto id = ++state._next_external_id;
        auto &request = state._external_prepares[id];
        request._accepted_at = PrepareClock::now();
        request._epoch = state._system._impl->_storage.MountEpoch();
        request._settings = setting;
        request._max_dimension = max_dimension;
        request._validation = validation;
        for (auto &character : expected_source_hash)
            if (character >= 'A' && character <= 'F')
                character = static_cast<char>(character + ('a' - 'A'));
        request._expected_hash = std::move(expected_source_hash);
        try
        {
            if (state._stopping || state._system._impl->_is_shutting_down)
                throw std::runtime_error("Asset loader is stopping");
            if (path.empty() || path.native().find(L'\0') != WString::npos || max_dimension > 16384u)
                throw std::runtime_error("Invalid external texture path or preview dimension");
            if (validation != EExternalTextureSourceValidation::kSha256 && validation != EExternalTextureSourceValidation::kReadLease &&
                validation != EExternalTextureSourceValidation::kComputeSha256)
                throw std::runtime_error("Invalid external source validation policy");
            if (validation == EExternalTextureSourceValidation::kReadLease && (max_dimension == 0u || !request._expected_hash.empty()))
                throw std::runtime_error("Read-lease-only preparation requires a preview without a claimed SHA-256");
            if (validation == EExternalTextureSourceValidation::kComputeSha256 && (max_dimension != 0u || !request._expected_hash.empty()))
                throw std::runtime_error("Worker-acquired SHA-256 requires an original without a claimed source digest");
            if (validation == EExternalTextureSourceValidation::kSha256 && (request._expected_hash.size() != 64u ||
                !std::all_of(request._expected_hash.begin(), request._expected_hash.end(),
                [](char value) { return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f'); })))
                throw std::runtime_error("External texture preparation requires an exact SHA-256 source snapshot");
            request._path = std::filesystem::absolute(path).lexically_normal();
            if (!TextureImporter::EstimateExternalDecodeMemory(request._path.wstring(), setting, max_dimension, request._estimate) ||
                request._estimate == 0u || request._estimate > kExternalPrepareExclusiveLimit)
                throw std::runtime_error("External texture header is unsupported or its estimated CPU workspace exceeds the 2 GiB single-image limit");
            request._status._estimated_peak_bytes = request._estimate;
        }
        catch (const std::exception &error)
        {
            request._status._state = EAssetRequestState::kFailed;
            request._status._error = error.what();
            ++state._external_diagnostics._rejected;
        }
        request._setup_finished_at = PrepareClock::now();
        request._status._timings._request_setup_us = ElapsedUs(request._accepted_at, request._setup_finished_at);
        if (request._status.IsTerminal())
            request._status._timings._total_us = request._status._timings._request_setup_us;
        return {id};
    }
    ExternalTexturePrepareStatus AssetLoader::QueryExternalTexturePrepare(ExternalTexturePrepareTicket ticket) const
    {
        _impl->_system.RequireOwner();
        const auto found = _impl->_external_prepares.find(ticket._request_id);
        if (found == _impl->_external_prepares.end() || found->second._released)
            return {._state = EAssetRequestState::kCancelled, ._error = "Unknown, rejected-capacity or released external texture preparation ticket"};
        if (found->second._epoch != _impl->_system._impl->_storage.MountEpoch())
            return {._state = EAssetRequestState::kCancelled, ._error = "External texture preparation mount epoch changed"};
        return found->second._status;
    }
    void AssetLoader::CancelExternalTexturePrepare(ExternalTexturePrepareTicket ticket)
    {
        _impl->_system.RequireOwner();
        const auto found = _impl->_external_prepares.find(ticket._request_id);
        if (found != _impl->_external_prepares.end())
            _impl->CancelExternal(found->second);
    }
    void AssetLoader::ReleaseExternalTexturePrepare(ExternalTexturePrepareTicket ticket)
    {
        CancelExternalTexturePrepare(ticket);
        const auto found = _impl->_external_prepares.find(ticket._request_id);
        if (found == _impl->_external_prepares.end())
            return;
        if (found->second._running)
            found->second._released = true;
        else
            _impl->_external_prepares.erase(found);
    }
    ExternalTexturePrepareDiagnostics AssetLoader::ExternalTexturePreparationDiagnostics() const
    {
        _impl->_system.RequireOwner();
        auto diagnostics = _impl->_external_diagnostics;
        diagnostics._queued = 0u;
        diagnostics._retained = static_cast<u32>(_impl->_external_prepares.size());
        for (const auto &[id, request] : _impl->_external_prepares)
            if (request._status._state == EAssetRequestState::kQueued)
                ++diagnostics._queued;
        return diagnostics;
    }
    AssetLoadTicket AssetLoader::Reject(const Guid &guid, String error, Completion callback, bool auto_release)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        const auto id = ++state._next_request_id;
        Impl::Waiter waiter;
        waiter._target = guid;
        waiter._status._state = EAssetRequestState::kFailed;
        waiter._status._error = std::move(error);
        waiter._callback = std::move(callback);
        waiter._auto_release = auto_release;
        state._waiters.emplace(id, std::move(waiter));
        return {guid, id};
    }
    AssetLoadTicket AssetLoader::Request(const Guid &guid, const Type *type, AssetLoadOptions options, Completion callback, bool reload, bool force_reimport,
                                         EAssetUpdateReason reason, bool auto_release)
    {
        return RequestImpl(guid, type, options, std::move(callback), reload, force_reimport, reason, auto_release, nullptr);
    }

    AssetLoadTicket AssetLoader::RequestDiscard(const AssetEditSession &session)
    {
        return RequestImpl(session._guid, session._snapshot ? session._snapshot->GetType() : nullptr, {}, {}, true, false,
                           EAssetUpdateReason::kSourceChanged, false, &session);
    }

    AssetLoadTicket AssetLoader::RequestImpl(const Guid &guid, const Type *type, AssetLoadOptions options, Completion callback, bool reload,
                                            bool force_reimport, EAssetUpdateReason reason, bool auto_release, const AssetEditSession *discard_session)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        const auto record = state._system._impl->_database.Find(guid);
        if (state._stopping || state._system._impl->_is_shutting_down || !record || !type || !AssetSystem::IsTypeCompatible(type, record->_type))
            return Reject(guid, "Asset request rejected: shutdown, missing identity or incompatible type", std::move(callback), auto_release);
        const auto owner = record->_sub_asset ? state._system._impl->_database.Find(record->_sub_asset->_owner_guid) : record;
        if (!owner)
            return Reject(guid, "Canonical asset owner is missing", std::move(callback), auto_release);
        const auto residency = state._system._impl->_asset_registry.QueryResidency(state._system._impl->_asset_registry.FindHandle(owner->_guid));
        const auto edit_state = state._system._impl->_editor.EditState(owner->_guid);
        const auto owner_handle = state._system._impl->_asset_registry.FindHandle(owner->_guid);
        if (discard_session && (record->_sub_asset || state._pumping || state._system._impl->_is_committing || state._system._impl->_is_notifying ||
                                state._system._impl->_storage.IsReadOnly(owner->_domain) || state._flights.contains(owner->_guid) ||
                                !state._system._impl->_database.GetEditState(owner->_guid).has_value() ||
                                !discard_session->_residency_pin || discard_session->_publishing ||
                                discard_session->_slot_generation != owner_handle._slot_generation ||
                                discard_session->_snapshot_revision != owner_handle.GetRevision() ||
                                discard_session->_snapshot != owner_handle.ResolveMutableSnapshot() ||
                                discard_session->_edit_revision != edit_state._revision))
            return Reject(guid, "Discard conflicts with a stale, unwritable or busy editing session", std::move(callback), auto_release);
        if (reload && !discard_session && (edit_state.IsDirty() || residency._counts[static_cast<size_t>(EAssetPinReason::kEditSession)]))
        {
            LOG_WARNING("ASSET_RELOAD_CONFLICT asset={} reason=dirty_or_active_edit_session", owner->_uri);
            return Reject(guid, "Reload conflicts with unsaved asset edits or an active edit session", std::move(callback), auto_release);
        }
        if (state._system._impl->_cpu_only && state.RequiresGraphics(owner->_type))
            return Reject(guid, "Asset requires graphics unavailable in CPU-only runtime", std::move(callback), auto_release);
        const auto id = ++state._next_request_id;
        Impl::Waiter waiter;
        waiter._target = record->_guid;
        waiter._owner = owner->_guid;
        waiter._type = type;
        waiter._callback = std::move(callback);
        waiter._auto_release = auto_release;
        const auto handle = state._system._impl->_asset_registry.FindHandle(record->_guid);
        if (auto current = handle.ResolveMutableSnapshot(); current && !reload)
        {
            waiter._status._state = EAssetRequestState::kReady;
            waiter._status._object = std::move(current);
            waiter._status._revision = handle.GetRevision();
        }
        else if (!reload && state._system._impl->_asset_registry.FindHandle(owner->_guid).ReadState()._state == EAssetLoadState::kFailed &&
                 !state._flights.contains(owner->_guid))
        {
            waiter._status._state = EAssetRequestState::kFailed;
            waiter._status._error = state._system._impl->_asset_registry.FindHandle(owner->_guid).ReadState()._last_error;
        }
        else
        {
            const auto existed = state._flights.contains(owner->_guid);
            auto flight = state.Ensure(*owner, options._priority, reason);
            if (reload && existed)
            {
                ++flight->_generation;
                flight->_prepared.reset();
                flight->_candidate = {};
                flight->_error.clear();
                state.DropDependencies(flight);
                flight->_requested_revision = state._system._impl->_is_notifying ? 0u : state._system._impl->_asset_registry.MarkUpdating(flight->_handle);
                flight->_base_revision = flight->_handle.GetRevision();
                state.StartAttempt(flight, reason);
            }
            flight->_discard_edits = discard_session != nullptr;
            flight->_discard_edit_state = edit_state;
            flight->_force_reimport = force_reimport || flight->_force_reimport;
            flight->_defer_shader_compile = options._defer_shader_compile;
            flight->_reason = reason;
            flight->_waiters.insert(id);
        }
        state._waiters.emplace(id, std::move(waiter));
        return {guid, id};
    }
    AssetLoadStatus AssetLoader::Query(AssetLoadTicket ticket) const
    {
        _impl->_system.RequireOwner();
        const auto found = _impl->_waiters.find(ticket._request_id);
        if (found != _impl->_waiters.end())
            return found->second._status;
        return {EAssetRequestState::kCancelled, 0u, {}, "Unknown or released asset request"};
    }
    void AssetLoader::Cancel(AssetLoadTicket ticket)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        const auto found = state._waiters.find(ticket._request_id);
        if (found == state._waiters.end() || found->second._status.IsTerminal())
            return;
        auto &waiter = found->second;
        waiter._status = {EAssetRequestState::kCancelled, 0u, {}, "Asset waiter cancelled"};
        if (const auto flight = state._flights.find(waiter._owner); flight != state._flights.end())
        {
            flight->second->_waiters.erase(ticket._request_id);
            if (!state.HasDemand(*flight->second))
                state.Abandon(flight->second);
        }
    }
    void AssetLoader::Release(AssetLoadTicket ticket)
    {
        Cancel(ticket);
        _impl->_waiters.erase(ticket._request_id);
    }
    AssetLoadStatus AssetLoader::Wait(AssetLoadTicket ticket)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        if (state._pumping || state._system._impl->_is_notifying || state._system._impl->_is_committing)
            throw std::logic_error("Blocking asset Load cannot pump from integration/notification/streaming tick");
        while (!Query(ticket).IsTerminal())
        {
            state.Pump();
            if (Query(ticket).IsTerminal())
                break;
            if (state._render_boundary_deferred)
                throw std::logic_error("Pending blocking asset integration requires a sealed render boundary; retain the ticket and retry later");
            if (state.WaitForSubmittedUploads())
                continue;
            if (state._diagnostics._running)
            {
                std::unique_lock lock(state._completion_mutex);
                state._completion_ready.wait(lock, [&]() { return !state._completed.empty(); });
            }
        }
        return Query(ticket);
    }
    void AssetLoader::Tick()
    {
        _impl->_system.RequireOwner();
        _impl->Pump();
    }
    void AssetLoader::Invalidate(const Guid &owner_guid)
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        const auto found = state._flights.find(owner_guid);
        if (found == state._flights.end())
            return;
        const auto flight = found->second;
        for (const auto id: flight->_waiters)
            if (const auto waiter = state._waiters.find(id); waiter != state._waiters.end())
                waiter->second._status = {EAssetRequestState::kCancelled, 0u, {}, "Asset identity invalidated"};
        flight->_waiters.clear();
        for (const auto &parent: flight->_parents)
            if (const auto parent_flight = state._flights.find(parent); parent_flight != state._flights.end())
                parent_flight->second->_error = "Required asset identity invalidated: " + owner_guid.ToString();
        flight->_parents.clear();
        state.Abandon(flight);
        if (!flight->_running)
            state._flights.erase(owner_guid);
    }
    void AssetLoader::UnmountProject()
    {
        _impl->CancelAllExternal();
        Vector<Guid> owners;
        for (const auto &[guid, flight]: _impl->_flights)
            if (flight->_record._domain == EAssetDomain::kProject)
                owners.push_back(guid);
        for (const auto &guid: owners)
            Invalidate(guid);
        _impl->_tasks.Wait();
        _impl->CollectExternal();
        _impl->Collect();
    }
    void AssetLoader::BeginShutdown()
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        if (state._stopping)
            return;
        state._stopping = true;
        state.CancelAllExternal();
        state._tasks.Close();
        Vector<Guid> owners;
        for (const auto &[guid, flight]: state._flights)
            owners.push_back(guid);
        for (const auto &guid: owners)
            Invalidate(guid);
        for (auto &[id, waiter]: state._waiters)
        {
            if (!waiter._status.IsTerminal())
                waiter._status = {EAssetRequestState::kCancelled, 0u, {}, "Asset runtime shut down"};
            waiter._callback = {};
            waiter._status._object.reset();
        }
    }
    void AssetLoader::Drain()
    {
        auto &state = *_impl;
        state._system.RequireOwner();
        if (state._pumping || state._system._impl->_is_notifying || state._system._impl->_is_committing)
            throw std::logic_error("Asset drain requires an owner stable point outside callbacks/integration");
        // External preparation is caller-owned scratch work. A lifecycle drain revokes it before replacing mount inputs.
        state.CancelAllExternal();
        if (!state._stopping)
        {
            while (!state._flights.empty())
            {
                state.Pump();
                if (state._render_boundary_deferred && !state._flights.empty())
                    throw std::logic_error("Pending asset drain requires a sealed render boundary");
                if (state.WaitForSubmittedUploads())
                    continue;
                if (state._diagnostics._running)
                {
                    std::unique_lock lock(state._completion_mutex);
                    state._completion_ready.wait(lock, [&]() { return !state._completed.empty(); });
                }
                std::erase_if(state._flights, [](const auto &entry) { return entry.second->_abandoned && !entry.second->_running; });
            }
        }
        state._tasks.Wait();
        state.CollectExternal();
        state.Collect();
        if (state._stopping)
        {
            state._flights.clear();
            state._external_prepares.clear();
        }
    }
    void AssetLoader::SetBudget(AssetLoadBudget budget)
    {
        _impl->_system.RequireOwner();
        if (!budget._max_concurrent_loads || !budget._max_integrate_count || budget._integration_budget_ms < 0.0)
            throw std::invalid_argument("Asset load budgets must allow progress");
        _impl->_budget = budget;
    }
    AssetLoadDiagnostics AssetLoader::Diagnostics() const
    {
        _impl->_system.RequireOwner();
        auto diagnostics = _impl->_diagnostics;
        diagnostics._in_flight_count = static_cast<u32>(_impl->_flights.size());
        return diagnostics;
    }
}// namespace Ailu
