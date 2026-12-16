#include "Widgets/MemoryInsightsSnapshots.h"
#include "UI/Style/UITheme.h"
#include "Widgets/MemorySnapshotTreemap.h"

#include "Automation/AutomationJson.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Render/GraphicsContext.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/Table/TableRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UISlot.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <process.h>

namespace Ailu::Editor
{
    namespace
    {
        constexpr size_t kSnapshotCapacity = 8u;
        constexpr size_t kSnapshotByteLimit = 32u * 1024u * 1024u;
        constexpr u32 kResourceLimit = 4096u;

        struct SnapshotMetric
        {
            String _domain, _scope, _metric, _unit = "bytes", _reason;
            std::optional<u64> _value;
        };

        struct SnapshotResource
        {
            String _identity, _name, _owner, _kind, _details;
            ObjectId _resource_object_id = kInvalidObjectId, _allocation_owner_id = kInvalidObjectId;
            u64 _logical_bytes = 0u;
            std::optional<u64> _native_bytes;
        };

        struct UserSnapshot
        {
            u64 _id = 0u;
            u64 _session_id = 0u;
            std::optional<u64> _start_frame, _end_frame;
            f64 _start_time = 0.0, _end_time = 0.0, _capture_ms = 0.0;
            String _build, _adapter, _coverage, _utc, _end_utc;
            u64 _adapter_low = 0u;
            i32 _adapter_high = 0;
            bool _gpu_available = false, _gpu_truncated = false, _truncated = false, _cpu_bins = false, _cpu_tags = false;
            bool _cpu_objects_available = false, _cpu_objects_truncated = false;
            u64 _cpu_object_count = 0u;
            Vector<SnapshotMetric> _metrics;
            Vector<SnapshotResource> _resources;
            Vector<CpuAssetPayloadObject> _cpu_objects;
            Vector<ObjectMemorySnapshot> _objects;
            ObjectMemoryCoverageSummary _object_coverage;
            size_t _storage_bytes = 0u;
        };

        struct DiffRow
        {
            String _domain, _scope, _metric, _unit;
            std::optional<u64> _a, _b;
            ObjectId _object_id = kInvalidObjectId;
            String _details;
            bool _present_a = false, _present_b = false;
        };

        String ProcessCreationUtc()
        {
            FILETIME creation{}, exit{}, kernel{}, user{};
            SYSTEMTIME utc{};
            if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user) || !FileTimeToSystemTime(&creation, &utc)) return {};
            return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                               utc.wMilliseconds);
        }

        struct SnapshotUi
        {
            Vector<UserSnapshot> _history;
            Vector<DiffRow> _groups, _resources, _owners;
            std::map<ObjectId, String> _owner_details;
            u64 _next_id = 1u, _a = 0u, _b = 0u, _export_sequence = 0u;
            bool _cpu_bins = false, _cpu_tags = false, _dirty = true, _identity_comparable = false;
            bool _session_comparable = false;
            int _filter = 0;
            String _status;
            String _session = std::format("memory_ui_{}_{}", _getpid(), std::chrono::steady_clock::now().time_since_epoch().count());
            String _process_creation_utc = ProcessCreationUtc();
            char _export_directory[512] = "F:/AiluEngine/TestArtifacts/MemoryInsights/Exports";
        };


        String ShortText(StringView value) { return String(value.substr(0u, 256u)); }
        String Frame(std::optional<u64> frame) { return frame ? std::to_string(*frame) : "Unavailable"; }

        String Bytes(std::optional<u64> value) { return value ? std::format("{:.2f} MiB", static_cast<f64>(*value) / 1048576.0) : "Unavailable"; }

        // Subtract unsigned magnitudes before conversion: a u64 counter never wraps through i64.
        String Delta(const DiffRow &row)
        {
            if (!row._a || !row._b) return "Unavailable";
            const bool positive = *row._b >= *row._a;
            const u64 magnitude = positive ? *row._b - *row._a : *row._a - *row._b;
            if (row._unit == "count") return std::format("{}{}", magnitude == 0u ? "" : positive ? "+" : "-", magnitude);
            return std::format("{}{:.2f} MiB", magnitude == 0u ? "" : positive ? "+" : "-", static_cast<f64>(magnitude) / 1048576.0);
        }

        const UserSnapshot *Find(const SnapshotUi &state, u64 id)
        {
            const auto it = std::find_if(state._history.begin(), state._history.end(), [id](const auto &entry) { return entry._id == id; });
            return it == state._history.end() ? nullptr : &*it;
        }

        void AddMetric(UserSnapshot &snapshot, const char *domain, String scope, const char *metric, std::optional<u64> value, String reason = {},
                       const char *unit = "bytes")
        {
            const String unavailable_reason = value ? String{} : reason.empty() ? "Telemetry unavailable" : ShortText(reason);
            snapshot._metrics.push_back({domain, std::move(scope), metric, unit, unavailable_reason, value});
        }

        size_t StorageBytes(const UserSnapshot &snapshot)
        {
            size_t size = sizeof(UserSnapshot) + snapshot._metrics.capacity() * sizeof(SnapshotMetric) +
                          snapshot._resources.capacity() * sizeof(SnapshotResource) + snapshot._cpu_objects.capacity() * sizeof(CpuAssetPayloadObject) +
                          snapshot._objects.capacity() * sizeof(ObjectMemorySnapshot);
            size += snapshot._build.capacity() + snapshot._adapter.capacity() + snapshot._coverage.capacity() + snapshot._utc.capacity() +
                    snapshot._end_utc.capacity();
            for (const auto &m: snapshot._metrics)
                size += m._domain.capacity() + m._scope.capacity() + m._metric.capacity() + m._unit.capacity() + m._reason.capacity() + 5u;
            for (const auto &r: snapshot._resources)
                size += r._identity.capacity() + r._name.capacity() + r._owner.capacity() + r._kind.capacity() + r._details.capacity();
            for (const auto &r: snapshot._cpu_objects)
                size += r._identity.capacity() + r._name.capacity() + r._type.capacity() + r._coverage_note.capacity() + r._unavailable_reason.capacity();
            for (const auto &row : snapshot._objects)
            {
                size += row._name.capacity() + row._type.capacity();
                if (row._asset_guid) size += row._asset_guid->capacity();
                size += row._cpu_tags.capacity() * sizeof(AllocatorOwnerTagStats);
                size += row._cpu_payload_coverage._note.capacity() + row._cpu_allocation_coverage._note.capacity() +
                        row._gpu_logical_coverage._note.capacity() + row._gpu_physical_coverage._note.capacity();
            }
            size += snapshot._object_coverage._cpu_payload._note.capacity() + snapshot._object_coverage._cpu_allocation._note.capacity() +
                    snapshot._object_coverage._gpu_logical._note.capacity() + snapshot._object_coverage._gpu_physical._note.capacity() +
                    snapshot._object_coverage._coverage_note.capacity();
            return size;
        }

        void BuildDiff(SnapshotUi &state)
        {
            state._groups.clear();
            state._resources.clear();
            state._owners.clear();
            state._owner_details.clear();
            state._dirty = false;
            const auto *a = Find(state, state._a), *b = Find(state, state._b);
            if (!a || !b) return;
            state._session_comparable = MemoryDebugService::CanCompareObjectMemorySessions(a->_session_id, b->_session_id);
            state._identity_comparable = state._session_comparable && a->_gpu_available && b->_gpu_available && !a->_gpu_truncated && !b->_gpu_truncated &&
                                         a->_build == b->_build &&
                                         a->_adapter_low == b->_adapter_low && a->_adapter_high == b->_adapter_high && a->_cpu_bins == b->_cpu_bins &&
                                         a->_cpu_tags == b->_cpu_tags;
            std::map<String, DiffRow> groups;
            auto add_metrics = [&groups](const UserSnapshot &snapshot, bool before)
            {
                for (const auto &m: snapshot._metrics)
                {
                    auto &row = groups[m._domain + "\n" + m._scope + "\n" + m._metric + "\n" + m._unit];
                    row._domain = m._domain;
                    row._scope = m._scope;
                    row._metric = m._metric;
                    row._unit = m._unit;
                    if (before)
                    {
                        row._a = m._value;
                        row._present_a = true;
                    }
                    else
                    {
                        row._b = m._value;
                        row._present_b = true;
                    }
                }
            };
            add_metrics(*a, true);
            add_metrics(*b, false);
            for (auto &[key, row]: groups) state._groups.push_back(std::move(row));
            if (state._identity_comparable)
            {
                std::map<String, DiffRow> resources;
                auto add_resources = [&resources](const UserSnapshot &snapshot, bool before)
                {
                    for (const auto &r: snapshot._resources)
                    {
                        auto &row = resources[r._identity];
                        row._domain = "GPU logical";
                        row._scope = r._name + " [" + r._identity + "]";
                        row._metric = "logical bytes";
                        row._unit = "bytes";
                        if (before)
                        {
                            row._a = r._logical_bytes;
                            row._present_a = true;
                        }
                        else
                        {
                            row._b = r._logical_bytes;
                            row._present_b = true;
                        }
                    }
                };
                add_resources(*a, true);
                add_resources(*b, false);
                for (auto &[key, row]: resources)
                {
                    state._resources.push_back(std::move(row));
                }

            }
            if (state._session_comparable)
            {
                using ObjectPair = std::pair<const ObjectMemorySnapshot *, const ObjectMemorySnapshot *>;
                std::map<ObjectId, ObjectPair> objects;
                for (const auto &object : a->_objects) objects[object._object_id].first = &object;
                for (const auto &object : b->_objects) objects[object._object_id].second = &object;
                const auto coverage_text = [](const MemoryDomainCoverage &coverage)
                {
                    return std::format("{} ({}/{}, truncated {}): {}", MemoryCoverageStatusToCString(coverage._status),
                                       coverage._included_count, coverage._source_count, coverage._truncated_count, ShortText(coverage._note));
                };
                for (const auto &[object_id, pair] : objects)
                {
                    const auto *before = pair.first;
                    const auto *after = pair.second;
                    const auto *display = after != nullptr ? after : before;
                    if (object_id == kInvalidObjectId || display == nullptr) continue;
                    const String scope = std::format("{} [ObjectId {}] / {}", ShortText(display->_name), object_id, ShortText(display->_type));
                    String details = std::format("ObjectId {} | {} | {}\nA CPU Payload: {}\nA CPU Allocation: {}\nA GPU Logical: {}\nA GPU Physical: {}\n"
                                                 "B CPU Payload: {}\nB CPU Allocation: {}\nB GPU Logical: {}\nB GPU Physical: {}",
                        object_id, ShortText(display->_name), ShortText(display->_type),
                        before ? coverage_text(before->_cpu_payload_coverage) : "Object row unavailable in A",
                        before ? coverage_text(before->_cpu_allocation_coverage) : "Object row unavailable in A",
                        before ? coverage_text(before->_gpu_logical_coverage) : "Object row unavailable in A",
                        before ? coverage_text(before->_gpu_physical_coverage) : "Object row unavailable in A",
                        after ? coverage_text(after->_cpu_payload_coverage) : "Object row unavailable in B",
                        after ? coverage_text(after->_cpu_allocation_coverage) : "Object row unavailable in B",
                        after ? coverage_text(after->_gpu_logical_coverage) : "Object row unavailable in B",
                        after ? coverage_text(after->_gpu_physical_coverage) : "Object row unavailable in B");
                    if (display->_asset_guid) details += std::format("\nAsset GUID: {}", *display->_asset_guid);
                    const auto append_tags = [&details](const ObjectMemorySnapshot *object, const char *side)
                    {
                        if (object == nullptr || object->_cpu_tags.empty()) return;
                        details += std::format("\n{} CPU owner tags:", side);
                        for (const auto &tag : object->_cpu_tags)
                            details += std::format("\n{}: requested {} B, charge {} B, {} allocation(s)", MemoryTagToString(tag._tag),
                                                   tag._requested_bytes, tag._allocator_charge_bytes, tag._allocation_count);
                    };
                    append_tags(before, "A");
                    append_tags(after, "B");
                    if (display->_partial) details += "\nObject row is partial; see each domain's coverage above.";
                    state._owner_details.emplace(object_id, std::move(details));
                    const auto add_owner_metric = [&](const char *domain, const char *metric, const char *unit,
                                                      std::optional<u64> before_value, std::optional<u64> after_value)
                    {
                        DiffRow row;
                        row._domain = domain;
                        row._scope = scope;
                        row._metric = metric;
                        row._unit = unit;
                        row._a = before_value;
                        row._b = after_value;
                        row._present_a = before != nullptr;
                        row._present_b = after != nullptr;
                        row._object_id = object_id;
                        state._owners.push_back(std::move(row));
                    };
                    add_owner_metric("CPU Payload", "used bytes", "bytes", before ? before->_cpu_payload_used_bytes : std::nullopt,
                                     after ? after->_cpu_payload_used_bytes : std::nullopt);
                    add_owner_metric("CPU Payload", "capacity bytes", "bytes", before ? before->_cpu_payload_capacity_bytes : std::nullopt,
                                     after ? after->_cpu_payload_capacity_bytes : std::nullopt);
                    add_owner_metric("CPU Allocation", "requested bytes", "bytes", before ? before->_cpu_allocation_requested_bytes : std::nullopt,
                                     after ? after->_cpu_allocation_requested_bytes : std::nullopt);
                    add_owner_metric("CPU Allocation", "allocator charge bytes", "bytes", before ? before->_cpu_allocator_charge_bytes : std::nullopt,
                                     after ? after->_cpu_allocator_charge_bytes : std::nullopt);
                    add_owner_metric("CPU Allocation", "allocation count", "count", before ? before->_cpu_allocation_count : std::nullopt,
                                     after ? after->_cpu_allocation_count : std::nullopt);
                    add_owner_metric("GPU Logical", "logical bytes", "bytes", before ? before->_gpu_logical_bytes : std::nullopt,
                                     after ? after->_gpu_logical_bytes : std::nullopt);
                    add_owner_metric("GPU Logical", "resource count", "count", before ? before->_gpu_resource_count : std::nullopt,
                                     after ? after->_gpu_resource_count : std::nullopt);
                    add_owner_metric("GPU Physical", "physical bytes", "bytes", before ? before->_gpu_physical_bytes : std::nullopt,
                                     after ? after->_gpu_physical_bytes : std::nullopt);
                    add_owner_metric("GPU Physical", "live bytes", "bytes", before ? before->_gpu_live_bytes : std::nullopt,
                                     after ? after->_gpu_live_bytes : std::nullopt);
                    add_owner_metric("GPU Physical", "retiring bytes", "bytes", before ? before->_gpu_retiring_bytes : std::nullopt,
                                     after ? after->_gpu_retiring_bytes : std::nullopt);
                    add_owner_metric("GPU Physical", "placed bytes", "bytes", before ? before->_gpu_placed_bytes : std::nullopt,
                                     after ? after->_gpu_placed_bytes : std::nullopt);
                    add_owner_metric("GPU Physical", "committed bytes", "bytes", before ? before->_gpu_committed_bytes : std::nullopt,
                                     after ? after->_gpu_committed_bytes : std::nullopt);
                    add_owner_metric("GPU Physical", "allocation count", "count", before ? before->_gpu_allocation_count : std::nullopt,
                                     after ? after->_gpu_allocation_count : std::nullopt);
                    add_owner_metric("GPU Physical", "retiring allocation count", "count",
                                     before ? before->_gpu_retiring_allocation_count : std::nullopt,
                                     after ? after->_gpu_retiring_allocation_count : std::nullopt);
                }
            }
            auto magnitude = [](const DiffRow &row) -> u64
            {
                if (!row._a || !row._b) return 0u;
                return *row._b >= *row._a ? *row._b - *row._a : *row._a - *row._b;
            };
            auto sort_rows = [&magnitude](auto &rows)
            { std::stable_sort(rows.begin(), rows.end(), [&magnitude](const auto &left, const auto &right) { return magnitude(left) > magnitude(right); }); };
            sort_rows(state._groups);
            sort_rows(state._resources);
            sort_rows(state._owners);
        }

        AutomationValue Unknown(const char *reason)
        { return AutomationValue(AutomationObject{{"value", AutomationValue(nullptr)}, {"reason", AutomationValue(reason)}}); }

        AutomationValue SnapshotJson(const SnapshotUi &state, const UserSnapshot &snapshot)
        {
            AutomationArray metrics, resources, cpu_objects, object_memory;
            for (const auto &m: snapshot._metrics)
            {
                metrics.emplace_back(AutomationObject{{"id", AutomationValue(m._domain + "." + m._scope + "." + m._metric)},
                                                      {"domain", AutomationValue(m._domain)},
                                                      {"metric", AutomationValue(m._metric)},
                                                      {"scope", AutomationValue(m._scope)},
                                                      {"unit", AutomationValue(m._unit)},
                                                      {"value", m._value ? AutomationValue(std::to_string(*m._value)) : AutomationValue(nullptr)},
                                                      {"availability", AutomationValue(m._value ? "available" : "unavailable")},
                                                      {"reason", m._value ? AutomationValue(nullptr) : AutomationValue(m._reason)},
                                                      {"source", AutomationValue("MemoryDebugService")},
                                                      {"evidence_id", AutomationValue(std::format("ui_snapshot_{}", snapshot._id))},
                                                      {"confidence", AutomationValue("exact")}});
            }
            for (const auto &r: snapshot._resources)
                resources.emplace_back(AutomationObject{
                        {"identity", AutomationValue(r._identity)},
                        {"name", AutomationValue(r._name)},
                        {"owner_tag", AutomationValue(r._owner)},
                        {"kind", AutomationValue(r._kind)},
                        {"resource_object_id", AutomationValue(std::to_string(r._resource_object_id))},
                        {"allocation_owner_id", AutomationValue(std::to_string(r._allocation_owner_id))},
                        {"logical_bytes", AutomationValue(std::to_string(r._logical_bytes))},
                        {"native_allocation_bytes", r._native_bytes ? AutomationValue(std::to_string(*r._native_bytes)) : AutomationValue(nullptr)}});
            for (const auto &r: snapshot._cpu_objects)
                cpu_objects.emplace_back(
                        AutomationObject{{"identity", AutomationValue(r._identity)},
                                         {"name", AutomationValue(r._name)},
                                         {"type", AutomationValue(r._type)},
                                         {"payload_bytes", r._payload_bytes ? AutomationValue(std::to_string(*r._payload_bytes)) : AutomationValue(nullptr)},
                                         {"capacity_bytes", r._capacity_bytes ? AutomationValue(std::to_string(*r._capacity_bytes)) : AutomationValue(nullptr)},
                                         {"coverage_note", AutomationValue(r._coverage_note)},
                                         {"unavailable_reason", AutomationValue(r._unavailable_reason)}});
            const auto coverage_json = [](const MemoryDomainCoverage &coverage)
            {
                return AutomationValue(AutomationObject{
                    {"status", AutomationValue(MemoryCoverageStatusToCString(coverage._status))},
                    {"source_count", AutomationValue(std::to_string(coverage._source_count))},
                    {"included_count", AutomationValue(std::to_string(coverage._included_count))},
                    {"truncated_count", AutomationValue(std::to_string(coverage._truncated_count))},
                    {"note", AutomationValue(coverage._note)}});
            };
            const auto optional_number = [](std::optional<u64> value)
            { return value ? AutomationValue(std::to_string(*value)) : AutomationValue(nullptr); };
            for (const auto &object : snapshot._objects)
            {
                AutomationArray tags;
                for (const auto &tag : object._cpu_tags)
                    tags.emplace_back(AutomationObject{{"owner_object_id", AutomationValue(std::to_string(tag._owner_id))},
                                                       {"tag", AutomationValue(String(MemoryTagToString(tag._tag)))},
                                                       {"requested_bytes", AutomationValue(std::to_string(tag._requested_bytes))},
                                                       {"allocator_charge_bytes", AutomationValue(std::to_string(tag._allocator_charge_bytes))},
                                                       {"allocation_count", AutomationValue(std::to_string(tag._allocation_count))}});
                object_memory.emplace_back(AutomationObject{
                    {"object_id", AutomationValue(std::to_string(object._object_id))},
                    {"name", AutomationValue(object._name)}, {"type", AutomationValue(object._type)},
                    {"asset_guid", object._asset_guid ? AutomationValue(*object._asset_guid) : AutomationValue(nullptr)},
                    {"cpu_payload", AutomationValue(AutomationObject{{"used_bytes", optional_number(object._cpu_payload_used_bytes)},
                        {"capacity_bytes", optional_number(object._cpu_payload_capacity_bytes)}, {"coverage", coverage_json(object._cpu_payload_coverage)}})},
                    {"cpu_allocation", AutomationValue(AutomationObject{{"requested_bytes", optional_number(object._cpu_allocation_requested_bytes)},
                        {"allocator_charge_bytes", optional_number(object._cpu_allocator_charge_bytes)},
                        {"allocation_count", optional_number(object._cpu_allocation_count)}, {"tags", AutomationValue(std::move(tags))},
                        {"coverage", coverage_json(object._cpu_allocation_coverage)}})},
                    {"gpu_logical", AutomationValue(AutomationObject{{"bytes", optional_number(object._gpu_logical_bytes)},
                        {"resource_count", optional_number(object._gpu_resource_count)}, {"coverage", coverage_json(object._gpu_logical_coverage)}})},
                    {"gpu_physical", AutomationValue(AutomationObject{{"bytes", optional_number(object._gpu_physical_bytes)},
                        {"live_bytes", optional_number(object._gpu_live_bytes)}, {"retiring_bytes", optional_number(object._gpu_retiring_bytes)},
                        {"placed_bytes", optional_number(object._gpu_placed_bytes)}, {"committed_bytes", optional_number(object._gpu_committed_bytes)},
                        {"allocation_count", optional_number(object._gpu_allocation_count)},
                        {"retiring_allocation_count", optional_number(object._gpu_retiring_allocation_count)},
                        {"coverage", coverage_json(object._gpu_physical_coverage)}})},
                    {"partial", AutomationValue(object._partial)}});
            }
            const auto &object_coverage = snapshot._object_coverage;
            AutomationObject coverage{
                {"available", AutomationValue(object_coverage._available)},
                {"partial", AutomationValue(object_coverage._partial)},
                {"object_count", AutomationValue(std::to_string(object_coverage._object_count))},
                {"captured_object_count", AutomationValue(std::to_string(object_coverage._captured_object_count))},
                {"truncated_object_count", AutomationValue(std::to_string(object_coverage._truncated_object_count))},
                {"cpu_payload", coverage_json(object_coverage._cpu_payload)},
                {"cpu_allocation", coverage_json(object_coverage._cpu_allocation)},
                {"gpu_logical", coverage_json(object_coverage._gpu_logical)},
                {"gpu_physical", coverage_json(object_coverage._gpu_physical)},
                {"unowned_cpu_requested_bytes", optional_number(object_coverage._unowned_cpu_requested_bytes)},
                {"unowned_cpu_allocator_charge_bytes", optional_number(object_coverage._unowned_cpu_allocator_charge_bytes)},
                {"unowned_cpu_allocation_count", optional_number(object_coverage._unowned_cpu_allocation_count)},
                {"unowned_gpu_logical_bytes", optional_number(object_coverage._unowned_gpu_logical_bytes)},
                {"unowned_gpu_resource_count", optional_number(object_coverage._unowned_gpu_resource_count)},
                {"unowned_gpu_physical_bytes", optional_number(object_coverage._unowned_gpu_physical_bytes)},
                {"unowned_gpu_retiring_bytes", optional_number(object_coverage._unowned_gpu_retiring_bytes)},
                {"unowned_gpu_allocation_count", optional_number(object_coverage._unowned_gpu_allocation_count)},
                {"coverage_note", AutomationValue(object_coverage._coverage_note)}};
            AutomationObject insights{
                {"build", AutomationValue(snapshot._build)}, {"adapter", AutomationValue(snapshot._adapter)},
                {"adapter_luid_low", AutomationValue(std::to_string(snapshot._adapter_low))},
                {"adapter_luid_high", AutomationValue(snapshot._adapter_high)},
                {"session_id", AutomationValue(std::to_string(snapshot._session_id))},
                {"start_frame", snapshot._start_frame ? AutomationValue(std::to_string(*snapshot._start_frame)) : Unknown("GraphicsContext unavailable")},
                {"end_frame", snapshot._end_frame ? AutomationValue(std::to_string(*snapshot._end_frame)) : Unknown("GraphicsContext unavailable")},
                {"start_time_sec", AutomationValue(snapshot._start_time)}, {"end_time_sec", AutomationValue(snapshot._end_time)},
                {"duration_ms", AutomationValue(snapshot._capture_ms)}, {"truncated", AutomationValue(snapshot._truncated)},
                {"cpu_objects_available", AutomationValue(snapshot._cpu_objects_available)},
                {"cpu_objects_truncated", AutomationValue(snapshot._cpu_objects_truncated)},
                {"cpu_object_count", AutomationValue(std::to_string(snapshot._cpu_object_count))},
                {"cpu_bins", AutomationValue(snapshot._cpu_bins)}, {"cpu_allocation_tag_groups", AutomationValue(snapshot._cpu_tags)},
                {"coverage", AutomationValue(snapshot._coverage)}, {"object_memory_coverage", AutomationValue(std::move(coverage))},
                {"storage_bytes", AutomationValue(std::to_string(snapshot._storage_bytes))}};
            AutomationObject tables{{"gpu_resources", AutomationValue(std::move(resources))},
                                    {"cpu_asset_objects", AutomationValue(std::move(cpu_objects))},
                                    {"object_memory_owners", AutomationValue(std::move(object_memory))}};
            return AutomationValue(AutomationObject{
                {"schema_version", AutomationValue(2u)}, {"run_id", AutomationValue(state._session)},
                {"session_id", AutomationValue(std::to_string(snapshot._session_id))},
                {"snapshot_id", AutomationValue(std::format("ui_snapshot_{}", snapshot._id))},
                {"process", AutomationValue(AutomationObject{
                    {"pid", AutomationValue(static_cast<u32>(_getpid()))},
                    {"creation_time_utc", state._process_creation_utc.empty() ? Unknown("GetProcessTimes failed") : AutomationValue(state._process_creation_utc)},
                    {"exe_path", Unknown("Executable path not captured")}, {"exe_sha256", Unknown("Executable hash not captured")}})},
                {"collection", AutomationValue(AutomationObject{
                    {"mode", AutomationValue("live")}, {"level", AutomationValue(1u)},
                    {"start_utc", AutomationValue(snapshot._utc)}, {"end_utc", AutomationValue(snapshot._end_utc)},
                    {"frame_id", snapshot._end_frame ? AutomationValue(std::to_string(*snapshot._end_frame)) : Unknown("GraphicsContext unavailable")},
                    {"consistency", AutomationValue("non_atomic")},
                    {"instrumentation", AutomationValue(AutomationArray{AutomationValue("MemoryDebugService"), AutomationValue("bounded_gpu_inventory"),
                                                                           AutomationValue("bounded_object_memory_rows")})}})},
                {"metrics", AutomationValue(std::move(metrics))}, {"tables", AutomationValue(std::move(tables))},
                {"comparability", AutomationValue(AutomationObject{
                    {"object_id_session_valid", AutomationValue(snapshot._session_id != 0u)},
                    {"object_id_session_id", AutomationValue(std::to_string(snapshot._session_id))},
                    {"asset_guid_cross_session", AutomationValue("Unavailable: no persistent Asset GUID is captured by the current join")}})},
                {"memory_insights", AutomationValue(std::move(insights))}});
        }

        void ExportSnapshots(SnapshotUi &state, const UserSnapshot &a, const UserSnapshot &b)
        {
            try
            {
                const std::filesystem::path directory(state._export_directory);
                if (!directory.is_absolute())
                {
                    state._status = "Export failed: choose an absolute artifact directory.";
                    return;
                }
                std::filesystem::create_directories(directory);
                std::filesystem::path path;
                do
                {
                    path = directory / std::format("{}_A{}_B{}_{}.json", state._session, a._id, b._id, ++state._export_sequence);
                } while (std::filesystem::exists(path));
                const String json = AutomationJson::Write(AutomationValue(AutomationObject{
                        {"schema_version", AutomationValue(1u)},
                        {"format", AutomationValue("memory-insights-comparison")},
                        {"baseline", SnapshotJson(state, a)},
                        {"comparison", SnapshotJson(state, b)},
                        {"comparability", AutomationValue(AutomationObject{
                            {"same_process_session_object_ids", AutomationValue(MemoryDebugService::CanCompareObjectMemorySessions(a._session_id, b._session_id))},
                            {"gpu_resource_identity_complete", AutomationValue(state._identity_comparable)},
                            {"asset_guid_cross_session", AutomationValue("Unavailable: no persistent Asset GUID comparison is implemented")}})},
                        {"note",
                         AutomationValue("Each baseline/comparison document follows Memory Diagnostics snapshot v1. Growth is not proof of a leak.")}}));
                std::ofstream output(path, std::ios::binary);
                output.write(json.data(), static_cast<std::streamsize>(json.size()));
                output.close();
                state._status = output.fail() ? "Export failed: could not write complete JSON." : "Exported " + path.string();
            }
            catch (const std::exception &error)
            {
                state._status = String("Export failed: ") + error.what();
            }
        }

        bool PassFilter(const SnapshotUi &state, const DiffRow &row, bool identities)
        {
            switch (state._filter)
            {
                case 1:
                    return identities && !row._present_a && row._present_b;
                case 2:
                    return identities && row._present_a && !row._present_b;
                case 3:
                    return row._a && row._b && *row._b > *row._a;
                case 4:
                    return row._a && row._b && *row._b < *row._a;
                case 5:
                    return identities && row._present_a && row._present_b;
                default:
                    return true;
            }
        }

    }// namespace

    namespace
    {
        void CaptureSnapshot(SnapshotUi &state)
        {
            const auto begin = std::chrono::steady_clock::now();
            UserSnapshot snapshot;
            snapshot._id = state._next_id++;
            snapshot._utc = std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
            auto &service = MemoryDebugService::Get();
            if (Render::g_pGfxContext) snapshot._start_frame = Render::g_pGfxContext->GetFrameCount();
            const auto start = service.CaptureEngineStats(false);
            snapshot._start_time = start._time_sec;
            // Use the same bounded DTO capture as telemetry snapshots.
            auto inventory = service.CaptureEngineInventory(kResourceLimit, 0u, true, kResourceLimit);
            const auto &stats = inventory._stats;
            snapshot._end_time = stats._time_sec;
            snapshot._session_id = inventory._session_id;
            snapshot._objects = std::move(inventory._objects);
            snapshot._object_coverage = std::move(inventory._object_coverage);
            snapshot._build = ShortText(DescribeBuildIdentity(GetEngineBuildIdentity(), false));
            snapshot._adapter = ShortText(stats._dxgi._adapter_name);
            snapshot._adapter_low = stats._dxgi._adapter_luid_low;
            snapshot._adapter_high = stats._dxgi._adapter_luid_high;
            snapshot._gpu_available = stats._gpu_summary._available;
            snapshot._gpu_truncated = stats._gpu_summary._truncated || stats._gpu_summary._pending_add_count != 0u;
            snapshot._truncated = stats._gpu_summary._truncated || stats._gpu_summary._pending_add_count != 0u ||
                                  snapshot._object_coverage._partial || snapshot._object_coverage._truncated_object_count != 0u;
            snapshot._cpu_objects_available = stats._cpu_assets._available && stats._cpu_assets._objects_included;
            snapshot._cpu_objects_truncated = stats._cpu_assets._objects_truncated;
            snapshot._cpu_object_count = stats._cpu_assets._object_count;
            snapshot._coverage = "Process / allocator / DXGI / physical ledger are independent domains. GPU logical inventory includes retiring wrappers; "
                                 "pending adds make identity coverage partial. No backing sum. CPU asset payload is a tracked subset: " +
                                 ShortText(stats._cpu_assets._coverage_note) + " Object memory: " + ShortText(snapshot._object_coverage._coverage_note);
            AddMetric(snapshot, "os_process", "process", "private_usage_bytes", stats._process._private_usage_bytes, stats._process._unavailable_reason);
            AddMetric(snapshot, "os_process", "process", "working_set_bytes", stats._process._working_set_bytes, stats._process._unavailable_reason);
            AddMetric(snapshot, "engine_allocator", "global", "requested_bytes", stats._allocator._requested_bytes);
            AddMetric(snapshot, "engine_allocator", "global", "reserved_bytes", stats._allocator._reserved_bytes);
            const auto dxgi_value = [&stats](u64 bytes) { return stats._dxgi._available ? std::optional<u64>(bytes) : std::nullopt; };
            AddMetric(snapshot, "dxgi", "local", "usage_bytes", dxgi_value(stats._dxgi._local_current_usage_bytes), stats._dxgi._unavailable_reason);
            AddMetric(snapshot, "dxgi", "local", "budget_bytes", dxgi_value(stats._dxgi._local_budget_bytes), stats._dxgi._unavailable_reason);
            AddMetric(snapshot, "dxgi", "non_local", "usage_bytes", dxgi_value(stats._dxgi._non_local_current_usage_bytes), stats._dxgi._unavailable_reason);
            const char *classes[] = {"buffer", "texture", "render_target_depth"};
            for (size_t i = 0u; i < stats._gpu_memory._classes.size(); ++i)
            {
                const auto &c = stats._gpu_memory._classes[i];
                const auto value = [&stats](u64 bytes) { return stats._gpu_memory._available ? std::optional<u64>(bytes) : std::nullopt; };
                AddMetric(snapshot, "engine_pool", String("physical_gpu/") + classes[i], "live_bytes", value(c._live_bytes));
                AddMetric(snapshot, "engine_pool", String("physical_gpu/") + classes[i], "reserved_bytes", value(c._reserved_bytes));
                AddMetric(snapshot, "engine_pool", String("physical_gpu/") + classes[i], "retiring_bytes", value(c._retiring_bytes));
                AddMetric(snapshot, "engine_pool", String("physical_gpu/") + classes[i], "dedicated_bytes", value(c._dedicated_bytes));
            }
            for (const auto &type : stats._cpu_assets._types)
            {
                const String scope = "cpu_asset/" + type._type;
                const bool measured = stats._cpu_assets._available && type._measured_count != 0u;
                const String reason = type._unavailable_count != 0u
                    ? std::format("Measured subset; {} object(s) unavailable", type._unavailable_count) : String{};
                AddMetric(snapshot, "engine_resource", scope, "used_bytes", measured ? std::optional<u64>(type._used_bytes) : std::nullopt, reason);
                AddMetric(snapshot, "engine_resource", scope, "capacity_bytes", measured ? std::optional<u64>(type._capacity_bytes) : std::nullopt, reason);
                AddMetric(snapshot, "engine_resource", scope, "object_count", type._object_count, {}, "count");
                AddMetric(snapshot, "engine_resource", scope, "unavailable_count", type._unavailable_count, {}, "count");
            }
            for (size_t i = 0u; i < std::min<size_t>(stats._pools.size(), 256u); ++i)
            {
                const auto &pool = stats._pools[i];
                const String scope = std::format("{}/{}/{}{}", MemoryPoolDomainToCString(pool._domain), ShortText(pool._name), pool._slot_index,
                                                 pool._shares_backing ? " [shared backing view]" : "");
                const bool descriptors = pool._domain == EMemoryPoolDomain::kGpuDescriptor;
                AddMetric(snapshot, "engine_pool", scope, descriptors ? "in_use_count" : "used_bytes", descriptors ? pool._in_use_count : pool._used_bytes, {},
                          descriptors ? "count" : "bytes");
                AddMetric(snapshot, "engine_pool", scope, descriptors ? "total_count" : "capacity_bytes",
                          descriptors ? pool._total_count : pool._capacity_bytes, {}, descriptors ? "count" : "bytes");
            }
            for (const auto &resource: inventory._gpu_resources)
            {
                SnapshotResource row;
                row._identity = std::format("{}:{}:v{}:n{:X}:a{}", resource._handle_index, resource._handle_generation, resource._native_version,
                                            resource._native_resource_id, resource._allocation._allocation_id);
                row._name = ShortText(resource._name);
                row._owner = ShortText(resource._owner_tag);
                row._kind = GpuInventoryKindToCString(resource._kind);
                row._resource_object_id = resource._object_id;
                row._allocation_owner_id = resource._allocation_owner_id;
                row._logical_bytes = resource._logical_bytes;
                row._native_bytes = resource._native_allocation_bytes;
                row._details = std::format("Owner: {} | {} | {}\n{} x {} x {} | {}\nNative allocation: {} (separate from logical size)",
                                           row._owner.empty() ? "Unavailable" : row._owner, GpuResourceLifecycleStateToCString(resource._state),
                                           GpuBackingOwnershipToCString(resource._ownership), resource._width, resource._height, resource._depth,
                                           resource._format, Bytes(row._native_bytes));
                snapshot._resources.push_back(std::move(row));
            }
            snapshot._cpu_objects = std::move(inventory._stats._cpu_assets._objects);
            snapshot._cpu_bins = state._cpu_bins;
            snapshot._cpu_tags = state._cpu_tags && stats._allocator._detailed_tracking_available;
            if (snapshot._cpu_bins || snapshot._cpu_tags)
            {
                // Refresh the shared current DTO without adding a full copy to the IPC/legacy saved history.
                struct RestoreTracking
                {
                    MemoryDebugService &_service;
                    bool _previous;
                    ~RestoreTracking() { _service.SetTrackLeaks(_previous); }
                } restore_tracking{service, service.IsTrackLeaksEnabled()};
                if (snapshot._cpu_tags) service.SetTrackLeaks(true);
                service.RefreshAllocatorSnapshot();
                if (snapshot._cpu_bins)
                    for (const auto &bin: service.CurrentSnapshot()._bins)
                        AddMetric(snapshot, "engine_allocator", std::format("bin_{}_{}B", bin._bin_index, bin._block_size), "requested_bytes",
                                  bin._requested_bytes);
                if (snapshot._cpu_tags)
                {
                    std::map<String, u64> tags;
                    for (const auto &allocation: service.CurrentSnapshot()._allocations)
                        tags[allocation._tag ? ShortText(allocation._tag) : "Unknown"] += allocation._requested_size;
                    for (const auto &[tag, bytes]: tags) AddMetric(snapshot, "engine_allocator", "tag/" + tag, "requested_bytes", bytes);
                }
            }
            if (state._cpu_tags && !snapshot._cpu_tags)
                AddMetric(snapshot, "engine_allocator", "allocation_tags", "requested_bytes", std::nullopt, stats._allocator._detailed_unavailable_reason);
            if (Render::g_pGfxContext) snapshot._end_frame = Render::g_pGfxContext->GetFrameCount();
            snapshot._end_utc = std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
            snapshot._capture_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count();
            snapshot._storage_bytes = StorageBytes(snapshot);
            if (snapshot._storage_bytes > kSnapshotByteLimit)
            {
                state._status = "Capture rejected: exceeds 32 MiB snapshot budget.";
                return;
            }
            size_t retained = 0u;
            for (const auto &entry: state._history) retained += entry._storage_bytes;
            size_t evicted = 0u;
            while (!state._history.empty() && (state._history.size() >= kSnapshotCapacity || retained + snapshot._storage_bytes > kSnapshotByteLimit))
            {
                retained -= state._history.front()._storage_bytes;
                state._history.erase(state._history.begin());
                ++evicted;
            }
            state._history.push_back(std::move(snapshot));
            if (!Find(state, state._a)) state._a = state._history.front()._id;
            state._b = state._history.back()._id;
            state._dirty = true;
            state._status = std::format("Captured S{} in {:.2f} ms; {} old snapshot(s) evicted.{}", state._b, state._history.back()._capture_ms, evicted,
                                        state._history.back()._truncated ? " GPU inventory truncated." : "");
        }
    }// namespace

    namespace
    {
        class SnapshotSurface final : public UI::Border
        {
        public:
            std::function<void()> _theme_changed;
            void Update(f32 dt) override
            {
                UI::Border::Update(dt);
                const auto *manager = UI::UIManager::Get();
                const auto *theme = manager ? manager->GetTheme() : nullptr;
                const u64 revision = theme ? theme->Revision() : 0u;
                if (theme != _theme || revision != _revision)
                {
                    _theme = theme;
                    _revision = revision;
                    if (_theme_changed) _theme_changed();
                }
            }

        private:
            const UI::UITheme *_theme = nullptr;
            u64 _revision = ~0ull;
        };

        class SnapshotDiffSource final : public UI::TableDataSource
        {
        public:
            void SetTable(const UI::UITableElement *table) { _table = table; }
            void SetRows(const SnapshotUi &state, bool identities, bool owners)
            {
                _rows = owners ? &state._owners : identities ? &state._resources : &state._groups;
                _indices.clear();
                for (size_t i = 0u; i < _rows->size(); ++i)
                    if (PassFilter(state, (*_rows)[i], identities)) _indices.push_back(i);
            }
            const DiffRow *VisibleRow(i32 row) const
            { return !_rows || row < 0 || row >= GetRowCount() ? nullptr : &(*_rows)[_indices[row]]; }
            i32 GetRowCount() const override { return static_cast<i32>(_indices.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (!_rows || row < 0 || row >= GetRowCount()) return {};
                const auto &entry = (*_rows)[_indices[row]];
                switch (column)
                {
                    case 0:
                        return entry._domain;
                    case 1:
                        return entry._scope + " / " + entry._metric;
                    case 2:
                        return entry._unit == "count" && entry._a ? std::to_string(*entry._a) : Bytes(entry._a);
                    case 3:
                        return entry._unit == "count" && entry._b ? std::to_string(*entry._b) : Bytes(entry._b);
                    case 4:
                        return Delta(entry);
                    default:
                        return {};
                }
            }
            bool DrawCell(UI::UIRenderer &renderer, i32 row, i32 column, Vector4f rect, const Matrix4x4f &matrix, bool is_hovered) override
            {
                (void) is_hovered;
                if (column != 4 || !_table || !_rows || row < 0 || row >= GetRowCount()) return false;
                const auto &entry = (*_rows)[_indices[row]];
                auto style = _table->GetStyle();
                style._font_role = UI::EUIFontRole::kMonospace;
                Color color = style._cell._content_color;
                if (entry._a && entry._b && *entry._a != *entry._b)
                {
                    const auto *manager = UI::UIManager::Get();
                    const auto *theme = manager ? manager->GetTheme() : nullptr;
                    const auto colors = theme ? theme->_colors : UI::UIColorTokens{};
                    color = DeltaColor(*entry._b > *entry._a, colors);
                }
                // The native table helper uses TextRenderer's Mono face and preserves its cell padding, transformed scissor and matrix.
                UI::TableRenderer::DrawCellTextColored(renderer, style, Delta(entry), rect, matrix, color);
                return true;
            }
            void Sort(i32 column, bool ascending) override
            {
                if (!_rows) return;
                std::stable_sort(_indices.begin(), _indices.end(),
                                 [this, column, ascending](size_t left_index, size_t right_index)
                                 {
                                     const auto &left = (*_rows)[left_index], &right = (*_rows)[right_index];
                                     const auto less = [&]()
                                     {
                                         if (column == 0) return left._domain < right._domain;
                                         if (column == 1) return left._scope + left._metric < right._scope + right._metric;
                                         if (column == 2) return left._a < right._a;
                                         if (column == 3) return left._b < right._b;
                                         const auto magnitude = [](const DiffRow &row) -> u64
                                         {
                                             if (!row._a || !row._b) return 0u;
                                             return *row._b >= *row._a ? *row._b - *row._a : *row._a - *row._b;
                                         };
                                         return magnitude(left) < magnitude(right);
                                     };
                                     if (ascending) return less();
                                     if (column == 0) return right._domain < left._domain;
                                     if (column == 1) return right._scope + right._metric < left._scope + left._metric;
                                     if (column == 2) return right._a < left._a;
                                     if (column == 3) return right._b < left._b;
                                     const auto magnitude = [](const DiffRow &row) -> u64
                                     {
                                         if (!row._a || !row._b) return 0u;
                                         return *row._b >= *row._a ? *row._b - *row._a : *row._a - *row._b;
                                     };
                                     return magnitude(left) > magnitude(right);
                                 });
            }

        private:
            static Color DeltaColor(bool growth, const UI::UIColorTokens &colors)
            {
                // Amber means growth, teal means reduction. Dark uses the reference palette; Light uses darker text for contrast.
                static const Color sLightGrowth = Color::FromSrgb(Color(143.0f / 255.0f, 94.0f / 255.0f, 24.0f / 255.0f, 1.0f));
                static const Color sLightReduction = Color::FromSrgb(Color(32.0f / 255.0f, 118.0f / 255.0f, 107.0f / 255.0f, 1.0f));
                static const Color sDarkGrowth = Color::FromSrgb(Color(217.0f / 255.0f, 174.0f / 255.0f, 109.0f / 255.0f, 1.0f));
                static const Color sDarkReduction = Color::FromSrgb(Color(105.0f / 255.0f, 181.0f / 255.0f, 166.0f / 255.0f, 1.0f));
                const f32 luminance = colors._surface.r * 0.2126f + colors._surface.g * 0.7152f + colors._surface.b * 0.0722f;
                return luminance > 0.35f ? (growth ? sLightGrowth : sLightReduction) : (growth ? sDarkGrowth : sDarkReduction);
            }
            const UI::UITableElement *_table = nullptr;
            const Vector<DiffRow> *_rows = nullptr;
            Vector<size_t> _indices;
        };
    }// namespace

    namespace
    {
        String Share(std::optional<u64> bytes, u64 denominator)
        {
            if (!bytes) return "Unavailable";
            return denominator ? std::format("{:.2f}%", 100.0 * static_cast<f64>(*bytes) / denominator) : "N/A";
        }

        bool CompositionMatches(StringView text, StringView search)
        {
            return search.empty() || std::search(text.begin(), text.end(), search.begin(), search.end(),
                                                 [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != text.end();
        }

        struct CompositionRow
        {
            String _id, _group, _name, _details;
            std::optional<u64> _bytes;
            u64 _domain_bytes = 0u, _group_bytes = 0u;
            size_t _count = 1u, _unavailable = 0u;
        };

        String CompositionTypeLabel(const String &type)
        {
            const auto separator = type.rfind("::");
            return separator == String::npos ? type : type.substr(separator + 2u);
        }

        class SnapshotCompositionSource final : public UI::TableDataSource
        {
        public:
            Vector<CompositionRow> _rows;
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (row < 0 || row >= GetRowCount()) return {};
                const auto &entry = _rows[row];
                switch (column)
                {
                    case 0:
                        return entry._id.empty() ? CompositionTypeLabel(entry._group) : entry._name;
                    case 1:
                        return CompositionTypeLabel(entry._group);
                    case 2:
                        return Bytes(entry._bytes);
                    case 3:
                        return Share(entry._bytes, entry._domain_bytes);
                    case 4:
                        return entry._id.empty() ? "N/A" : Share(entry._bytes, entry._group_bytes);
                    case 5:
                        return entry._unavailable ? std::format("{} ({} N/A)", entry._count, entry._unavailable) : std::to_string(entry._count);
                    default:
                        return {};
                }
            }
            void Sort(i32 column, bool ascending) override
            {
                std::stable_sort(_rows.begin(), _rows.end(),
                                 [column, ascending](const auto &a, const auto &b)
                                 {
                                     int compare = 0;
                                     if (column == 0) compare = a._name.compare(b._name);
                                     else if (column == 1)
                                         compare = a._group.compare(b._group);
                                     else if (column == 5)
                                         compare = a._count < b._count ? -1 : a._count > b._count ? 1 : 0;
                                     else if (column == 4)
                                     {
                                         const f64 left = a._bytes && a._group_bytes ? static_cast<f64>(*a._bytes) / a._group_bytes : -1.0;
                                         const f64 right = b._bytes && b._group_bytes ? static_cast<f64>(*b._bytes) / b._group_bytes : -1.0;
                                         compare = left < right ? -1 : left > right ? 1 : 0;
                                     }
                                     else
                                         compare = a._bytes < b._bytes ? -1 : a._bytes > b._bytes ? 1 : 0;
                                     if (!compare) return a._group + a._id < b._group + b._id;
                                     return ascending ? compare < 0 : compare > 0;
                                 });
            }
        };
    }// namespace
    struct MemoryInsightsSnapshotsPanel::Impl
    {
        SnapshotUi _state;
        Ref<SnapshotSurface> _root = MakeRef<SnapshotSurface>();
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        SnapshotDiffSource _source;
        SnapshotCompositionSource _composition_source;
        UI::VerticalBox *_history = nullptr;
        UI::Dropdown *_a = nullptr, *_b = nullptr;
        UI::UITableElement *_table = nullptr;
        UI::VerticalBox *_distribution = nullptr;
        UI::UITableElement *_composition_table = nullptr;
        MemorySnapshotTreemap *_treemap = nullptr;
        UI::Dropdown *_domain = nullptr;
        UI::Dropdown *_changes = nullptr;
        UI::InputBlock *_object_search = nullptr;
        UI::Text *_composition_summary = nullptr;
        UI::Text *_selection_details = nullptr, *_owner_inspector = nullptr;
        String _selected_type, _selected_object;
        i32 _mode = 0;
        bool _composition_sync = false;
        UI::InputBlock *_directory = nullptr;
        UI::Button *_export = nullptr;
        UI::Text *_history_title = nullptr, *_summary = nullptr, *_status = nullptr;
        UI::Text *_coverage = nullptr;
        Vector<UI::Text *> _labels;
        bool _identities = false;
        bool _owner_mode = false;

        ~Impl()
        {
            _lifetime.reset();
            _root->_theme_changed = {};
            if (_table) _table->SetDataSource(nullptr);
            if (_composition_table) _composition_table->SetDataSource(nullptr);
            if (_root->GetParent()) _root->GetParent()->RemoveChild(_root.get());
            _root->ClearChildren();
        }

        UI::Text *Label(UI::UIElement *parent, const String &content, f32 height = 24.0f)
        {
            auto *text = parent->AddChild<UI::Text>(content);
            text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, height});
            text->FontSize(12.0f);
            text->SetSelectable(true);
            _labels.push_back(text);
            return text;
        }

        UI::Text *DetailsLabel(UI::UIElement *parent, const String &content)
        {
            auto *text = parent->AddChild<UI::Text>(content);
            text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            text->FontSize(12.0f);
            text->SetAutoWrap(true);
            text->_vertical_align = UI::EAlignment::kTop;
            text->SetSelectable(true);
            _labels.push_back(text);
            return text;
        }

        void ApplyTheme()
        {
            const auto *manager = UI::UIManager::Get();
            const auto *theme = manager ? manager->GetTheme() : nullptr;
            const auto colors = theme ? theme->_colors : UI::UIColorTokens{};
            std::function<void(UI::UIElement *)> apply_surfaces = [&](UI::UIElement *element)
            {
                if (auto *border = dynamic_cast<UI::Border *>(element);
                    border && (border == _root.get() || border->Name() == "MemoryInsights.Snapshots.HistorySurface" ||
                               border->Name() == "MemoryInsights.Snapshots.CompareSurface"))
                {
                    UI::UIBrush brush;
                    brush._type = UI::EUIBrushType::kColor;
                    brush._tint = colors._surface;
                    border->GetStyleOverride().SetBackground(brush);
                    border->GetStyleOverride().SetBorderColor(colors._border);
                    border->InvalidateStyle();
                }
                for (const auto &child: element->GetChildren()) apply_surfaces(child.get());
            };
            apply_surfaces(_root.get());
            for (auto *label: _labels)
            {
                label->GetStyleOverride().SetContentColor(colors._text_primary);
                label->InvalidateStyle();
            }
        }

        void BuildDistribution(UI::VerticalBox *parent, UI::VerticalBox *details)
        {
            using namespace UI;
            const Weak<u8> lifetime = _lifetime;
            _distribution = parent->AddChild<VerticalBox>();
            _distribution->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *tools_scroll = _distribution->AddChild<ScrollView>();
            tools_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 32});
            auto *tools = tools_scroll->AddChild<HorizontalBox>();
            _domain = tools->AddChild<Dropdown>(Vector<String>{"GPU logical resources", "CPU asset payload"});
            _domain->Name("MemoryInsights.Snapshots.Domain");
            _domain->SetSelectedIndex(0, false);
            _domain->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({190, 26});
            _domain->_on_selected_changed += [this, lifetime](i32)
            {
                if (lifetime.expired()) return;
                _selected_type.clear();
                _selected_object.clear();
                Refresh(false);
            };
            _object_search = tools->AddChild<InputBlock>(String{});
            _object_search->Name("MemoryInsights.Snapshots.Search");
            _object_search->SetPlaceholder("Search type, object or owner");
            _object_search->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({250, 26}).Margin(Padding(8, 0, 8, 0));
            _object_search->_on_content_changed += [this, lifetime](String)
            {
                if (!lifetime.expired()) RefreshComposition();
            };
            auto *home = tools->AddChild<Button>("All types");
            home->Name("MemoryInsights.Snapshots.Home");
            home->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({90, 26});
            home->OnMouseClick() += [this, lifetime](UIEvent &)
            {
                if (lifetime.expired()) return;
                _selected_type.clear();
                _selected_object.clear();
                RefreshComposition();
            };
            _composition_summary = Label(_distribution, "Capture a snapshot to inspect object shares.", 28);
            _composition_summary->Name("MemoryInsights.Snapshots.CompositionSummary");
            _composition_summary->SetFontRole(EUIFontRole::kMonospace);
            auto *split = _distribution->AddChild<SplitView>();
            split->_is_horizontal = false;
            split->SetRatio(0.56f);
            split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *map_host = split->AddChild<VerticalBox>();
            _treemap = map_host->AddChild<MemorySnapshotTreemap>();
            _treemap->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _treemap->SetSelectionCallback(
                    [this, lifetime](const String &group, const String &id)
                    {
                        if (lifetime.expired()) return;
                        _selected_type = group;
                        _selected_object = id;
                        if (id.empty()) _object_search->SetContent("", false);
                        RefreshComposition();
                    });
            auto *list_host = split->AddChild<VerticalBox>();
            _composition_table = list_host->AddChild<UITableElement>();
            _composition_table->Name("MemoryInsights.Snapshots.CompositionTable");
            _composition_table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            const char *names[] = {"Type / Object", "Type", "Size", "% Captured", "% In type", "Objects"};
            const f32 widths[] = {220, 130, 110, 100, 95, 95};
            for (size_t i = 0; i < 6; ++i)
            {
                TableColumn column;
                column._name = names[i];
                column._width = widths[i];
                column._stretch = i == 0;
                column._sortable = true;
                _composition_table->AddColumn(column);
            }
            _composition_table->GetStyleOverride().SetFontSize(11.5f);
            _composition_table->GetStyleOverride().SetRowHeight(24);
            _composition_table->SetDataSource(&_composition_source);
            _composition_table->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || _composition_sync || row < 0 || row >= _composition_source.GetRowCount()) return;
                const auto entry = _composition_source._rows[row];
                _selected_type = entry._group;
                _selected_object = entry._id;
                if (entry._id.empty())
                {
                    _object_search->SetContent("", false);
                    RefreshComposition();
                }
                else
                {
                    _treemap->Select(entry._group, entry._id);
                    ShowCompositionSelection(entry);
                }
            };
            _selection_details = DetailsLabel(details, "Select a type to drill in; select an object for its share and details.");
            _selection_details->Name("MemoryInsights.Snapshots.SelectionDetails");
            _selection_details->SetFontRole(EUIFontRole::kMonospace);
        }

        void ShowCompositionSelection(const CompositionRow &row)
        {
            const String text = std::format("{} | {} | {} of captured | {} of type\n{}", row._name, Bytes(row._bytes), Share(row._bytes, row._domain_bytes),
                                            Share(row._bytes, row._group_bytes), row._details);
            _selection_details->SetText(text);
            _selection_details->SetTooltip(text);
        }

        void RefreshComposition()
        {
            const auto *snapshot = Find(_state, _state._b);
            _composition_source._rows.clear();
            if (!snapshot)
            {
                _treemap->SetItems({});
                _composition_table->Refresh();
                _composition_summary->SetText("Capture Snapshot to inspect real object memory shares.");
                _selection_details->SetText("Object details: Unavailable (no snapshot)");
                return;
            }
            const bool cpu = _domain->GetSelectedIndex() == 1;
            Vector<CompositionRow> objects;
            if (cpu)
            {
                for (const auto &entry: snapshot->_cpu_objects)
                    objects.push_back(
                            {entry._identity, entry._type, entry._name.empty() ? "Unnamed asset" : entry._name,
                             entry._payload_bytes ? std::format("{} | Capacity: {} | CPU payload subset, not full object allocation.",
                                 entry._coverage_note, Bytes(entry._capacity_bytes)) : entry._unavailable_reason,
                             entry._payload_bytes});
            }
            else
            {
                for (const auto &entry: snapshot->_resources)
                    objects.push_back(
                            {entry._identity, entry._kind, entry._name.empty() ? "Unnamed resource" : entry._name, entry._details, entry._logical_bytes});
            }
            struct Group
            {
                u64 _bytes = 0u;
                size_t _count = 0u, _known = 0u;
                u32 _color_index = 0u;
            };
            std::map<String, Group> groups;
            u64 total = 0u;
            size_t unavailable = 0u;
            for (const auto &entry: objects)
            {
                auto &group = groups[entry._group];
                ++group._count;
                if (!entry._bytes)
                {
                    ++unavailable;
                    continue;
                }
                if (*entry._bytes > std::numeric_limits<u64>::max() - total)
                {
                    _composition_summary->SetText("Unavailable: captured object byte sum overflow.");
                    _treemap->SetItems({});
                    _composition_table->Refresh();
                    return;
                }
                total += *entry._bytes;
                group._bytes += *entry._bytes;
                ++group._known;
            }
            u32 color_index = 0u;
            for (auto &[type, group]: groups) group._color_index = color_index++;
            const String query = _object_search->GetContent();
            Vector<MemorySnapshotTreemapItem> tiles;
            std::map<String, Group> visible_groups;
            u64 visible_bytes = 0u;
            size_t visible_count = 0u;
            for (auto &entry: objects)
            {
                if (!_selected_type.empty() && entry._group != _selected_type) continue;
                if (!CompositionMatches(entry._name + " " + entry._group + " " + entry._details + " " + entry._id, query)) continue;
                ++visible_count;
                auto &visible = visible_groups[entry._group];
                ++visible._count;
                if (entry._bytes)
                {
                    visible._bytes += *entry._bytes;
                    ++visible._known;
                    visible_bytes += *entry._bytes;
                    if (*entry._bytes)
                        tiles.push_back({entry._id, entry._group, entry._name, entry._details, *entry._bytes, total, groups[entry._group]._bytes,
                                         groups[entry._group]._color_index});
                }
                if (!_selected_type.empty())
                {
                    entry._domain_bytes = total;
                    entry._group_bytes = groups[entry._group]._bytes;
                    _composition_source._rows.push_back(std::move(entry));
                }
            }
            if (_selected_type.empty())
                for (const auto &[type, visible]: visible_groups)
                {
                    const auto &full = groups[type];
                    CompositionRow row;
                    row._name = type;
                    row._group = type;
                    row._count = visible._count;
                    row._unavailable = visible._count - visible._known;
                    row._domain_bytes = total;
                    row._group_bytes = full._bytes;
                    if (visible._known) row._bytes = visible._bytes;
                    row._details = std::format("{} objects in this type; {} with unavailable bytes. Select to inspect individual objects.", full._count,
                                               full._count - full._known);
                    _composition_source._rows.push_back(std::move(row));
                }
            const i32 sort = _composition_table->GetSortColumn();
            _composition_source.Sort(sort < 0 ? 2 : sort, sort < 0 ? false : _composition_table->IsSortAscending());
            _composition_sync = true;
            _composition_table->Refresh();
            i32 selected = -1;
            for (i32 i = 0; i < _composition_source.GetRowCount(); ++i)
                if (!_selected_object.empty() && _composition_source._rows[i]._id == _selected_object) selected = i;
            _composition_table->SetSelectedRow(selected);
            _composition_sync = false;
            _treemap->SetItems(std::move(tiles));
            _treemap->Select(_selected_type, _selected_object);
            const bool available = cpu ? snapshot->_cpu_objects_available : snapshot->_gpu_available;
            const bool partial = cpu ? snapshot->_cpu_objects_truncated : snapshot->_truncated;
            const String summary =
                    std::format("B S{} | {} | Known captured {} B | Visible {} B | {} objects | {} size Unavailable{}", snapshot->_id,
                                _selected_type.empty() ? "All types" : CompositionTypeLabel(_selected_type), total, visible_bytes, visible_count, unavailable,
                                !available ? " | Unavailable"
                                : partial  ? " | PARTIAL inventory"
                                           : "");
            _composition_summary->SetText(summary);
            _composition_summary->SetTooltip(summary);
            if (selected >= 0) ShowCompositionSelection(_composition_source._rows[selected]);
            else
                _selection_details->SetText(
                        "Select a type to drill in; All types returns. Shares use fixed captured/type totals; filtering changes visible area.");
        }
        void Build()
        {
            using namespace UI;
            _root->Name("MemoryInsights.Snapshots");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(10.0f));
            const auto lifetime = Weak<u8>(_lifetime);
            _root->_theme_changed = [this, lifetime]
            {
                if (!lifetime.expired()) ApplyTheme();
            };
            auto *layout = _root->AddChild<VerticalBox>();
            layout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *title = Label(layout, "SNAPSHOTS", 28.0f);
            title->SetFontRole(EUIFontRole::kEmphasis);
            Label(layout, "Immutable captures / same session / 8 snapshots / 32 MiB retained payload budget", 22.0f);
            auto *options = layout->AddChild<HorizontalBox>();
            options->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 28.0f});
            auto add_option = [this, options](const char *label, const char *name, bool SnapshotUi::*field)
            {
                auto *check = options->AddChild<CheckBox>();
                check->Name(name);
                check->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({26.0f, 24.0f});
                check->_on_click += [this, lifetime = Weak<u8>(_lifetime), field](bool checked)
                {
                    if (!lifetime.expired()) _state.*field = checked;
                };
                Label(options, label, 26.0f);
            };
            add_option("Extra CPU bin groups for A/B", "MemoryInsights.Snapshots.CpuBins", &SnapshotUi::_cpu_bins);
            add_option("Extra CPU tags for A/B (detailed capture)", "MemoryInsights.Snapshots.CpuTags", &SnapshotUi::_cpu_tags);
            auto *split = layout->AddChild<SplitView>();
            split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            split->SetRatio(0.20f);
            auto *history_frame = split->AddChild<Border>();
            history_frame->Name("MemoryInsights.Snapshots.HistorySurface");
            history_frame->Thickness(0.0f);
            history_frame->SetPadding(Padding(0.0f, 0.0f, 10.0f, 0.0f));
            auto *history_layout = history_frame->AddChild<VerticalBox>();
            history_layout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _history_title = Label(history_layout, "SAVED SNAPSHOTS  0 / 8");
            auto *history_scroll = history_layout->AddChild<ScrollView>();
            history_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _history = history_scroll->AddChild<VerticalBox>();
            _history->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            auto *comparison_frame = split->AddChild<Border>();
            comparison_frame->Name("MemoryInsights.Snapshots.CompareSurface");
            comparison_frame->Thickness(0.0f);
            auto *comparison = comparison_frame->AddChild<VerticalBox>();
            comparison->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *selectors = comparison->AddChild<HorizontalBox>();
            selectors->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 30.0f});
            auto add_selector = [this, selectors, lifetime](const char *label, const char *name, bool baseline)
            {
                auto *caption = Label(selectors, label);
                caption->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({92.0f, 26.0f});
                auto *dropdown = selectors->AddChild<Dropdown>();
                dropdown->Name(name);
                dropdown->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
                dropdown->_on_selected_changed += [this, lifetime, baseline](i32 index)
                {
                    if (lifetime.expired() || index < 0 || index >= static_cast<i32>(_state._history.size())) return;
                    (baseline ? _state._a : _state._b) = _state._history[index]._id;
                    _state._dirty = true;
                    Refresh(false);
                };
                return dropdown;
            };
            _a = add_selector("A / Baseline", "MemoryInsights.Snapshots.Baseline", true);
            _b = add_selector("B / Snapshot", "MemoryInsights.Snapshots.Comparison", false);
            _summary = Label(comparison, "Capture Snapshot in the toolbar to begin.", 30.0f);
            _summary->Name("MemoryInsights.Snapshots.Delta");
            _summary->SetFontRole(EUIFontRole::kMonospace);
            auto *filters = comparison->AddChild<HorizontalBox>();
            filters->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 30.0f});
            auto *view = filters->AddChild<Dropdown>(Vector<String>{"Object distribution", "A/B grouped changes", "A/B GPU resource identities",
                                                                     "A/B object memory owners"});
            view->Name("MemoryInsights.Snapshots.View");
            view->SetSelectedIndex(0, false);
            view->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
            view->_on_selected_changed += [this, lifetime](i32 index)
            {
                if (!lifetime.expired())
                {
                    _mode = index;
                    _identities = index == 2;
                    _owner_mode = index == 3;
                    Refresh(false);
                }
            };
            auto *filter = filters->AddChild<Dropdown>(Vector<String>{"All changes", "Added", "Removed", "Growth", "Reduced", "Retained"});
            _changes = filter;
            filter->Name("MemoryInsights.Snapshots.Filter");
            filter->SetSelectedIndex(0, false);
            filter->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({170.0f, 26.0f});
            filter->_on_selected_changed += [this, lifetime](i32 index)
            {
                if (!lifetime.expired())
                {
                    _state._filter = index;
                    Refresh(false);
                }
            };
            auto *details_split = comparison->AddChild<SplitView>();
            details_split->Name("MemoryInsights.Snapshots.DetailsSplit");
            details_split->_is_horizontal = false;
            details_split->SetRatio(0.72f);
            details_split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *content = details_split->AddChild<VerticalBox>();
            auto *details = details_split->AddChild<VerticalBox>();
            auto *details_scroll = details->AddChild<ScrollView>();
            details_scroll->Name("MemoryInsights.Snapshots.DetailsScroll");
            details_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *details_text = details_scroll->AddChild<VerticalBox>();
            details_text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            BuildDistribution(content, details_text);
            _table = content->AddChild<UITableElement>();
            _source.SetTable(_table);
            _table->Name("MemoryInsights.Snapshots.Diff");
            _table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            const char *columns[] = {"Domain", "Group / Metric", "A", "B", "Delta (B - A)"};
            const f32 widths[] = {120.0f, 260.0f, 112.0f, 112.0f, 130.0f};
            for (size_t i = 0u; i < 5u; ++i)
            {
                TableColumn column;
                column._name = columns[i];
                column._width = widths[i];
                column._sortable = true;
                column._stretch = i == 1u;
                _table->AddColumn(column);
            }
            _table->SetDataSource(&_source);
            _table->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || !_owner_mode) return;
                const auto *entry = _source.VisibleRow(row);
                const auto detail = entry ? _state._owner_details.find(entry->_object_id) : _state._owner_details.end();
                _owner_inspector->SetText(detail != _state._owner_details.end()
                                                  ? detail->second
                                                  : "Select an owner metric to inspect per-domain coverage and CPU tags.");
            };
            _owner_inspector = DetailsLabel(details_text, "Select an owner metric to inspect per-domain coverage and CPU tags.");
            _owner_inspector->Name("MemoryInsights.Snapshots.OwnerInspector");
            _owner_inspector->SetFontRole(EUIFontRole::kMonospace);
            _owner_inspector->SetVisibility(EVisibility::kCollapsed);
            _coverage = DetailsLabel(details_text, "CPU address identity: Unavailable. Growth is not proof of a leak.");
            _coverage->Name("MemoryInsights.Snapshots.Coverage");
            auto *export_row = details->AddChild<HorizontalBox>();
            export_row->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 30.0f});
            _directory = export_row->AddChild<InputBlock>(String(_state._export_directory));
            _directory->Name("MemoryInsights.Snapshots.ExportDirectory");
            _directory->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
            _directory->SetTooltip("Absolute artifact directory. Exports use unique filenames and preserve existing files.");
            _export = export_row->AddChild<Button>("Export A/B JSON");
            _export->Name("MemoryInsights.Snapshots.Export");
            _export->SetStyleId("Primary");
            _export->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({130.0f, 26.0f});
            _export->OnMouseClick() += [this, lifetime](UIEvent &)
            {
                if (lifetime.expired()) return;
                const auto *a = Find(_state, _state._a), *b = Find(_state, _state._b);
                if (!a || !b) return;
                const String directory = _directory->GetContent();
                if (directory.size() >= sizeof(_state._export_directory))
                {
                    _state._status = "Export path is too long.";
                    Refresh(false);
                    return;
                }
                std::copy(directory.begin(), directory.end(), _state._export_directory);
                _state._export_directory[directory.size()] = '\0';
                ExportSnapshots(_state, *a, *b);
                Refresh(false);
            };
            _status = Label(layout, "No snapshots. Capture remains explicit while the workspace is paused.", 24.0f);
            _status->Name("MemoryInsights.Snapshots.Status");
            Refresh(true);
            ApplyTheme();
        }

        void Refresh(bool history_changed)
        {
            using namespace UI;
            if (_state._dirty) BuildDiff(_state);
            if (history_changed)
            {
                _history->ClearChildren();
                Vector<String> items;
                i32 a_index = -1, b_index = -1;
                size_t bytes = 0u;
                for (size_t i = 0u; i < _state._history.size(); ++i)
                {
                    const auto &snapshot = _state._history[i];
                    const String label = std::format("S{} / Frame {}", snapshot._id, Frame(snapshot._end_frame));
                    items.push_back(label);
                    if (snapshot._id == _state._a) a_index = static_cast<i32>(i);
                    if (snapshot._id == _state._b) b_index = static_cast<i32>(i);
                    bytes += snapshot._storage_bytes;
                    auto *button = _history->AddChild<Button>(label);
                    button->Name(std::format("MemoryInsights.Snapshots.History.{}", snapshot._id));
                    button->SetStyleId("Editor.ToolbarButton");
                    button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 32.0f});
                    button->SetTooltip(std::format("{}\nSample {:.2f}s / capture {:.2f} ms{}", snapshot._utc, snapshot._end_time, snapshot._capture_ms,
                                                   snapshot._truncated ? " / partial inventory" : ""));
                    button->OnMouseClick() += [this, lifetime = Weak<u8>(_lifetime), id = snapshot._id](UIEvent &)
                    {
                        if (lifetime.expired()) return;
                        _state._b = id;
                        _state._dirty = true;
                        const auto it = std::find_if(_state._history.begin(), _state._history.end(), [id](const auto &value) { return value._id == id; });
                        _b->SetSelectedIndex(static_cast<i32>(std::distance(_state._history.begin(), it)), false);
                        Refresh(false);
                    };
                }
                _a->SetItems(items);
                _b->SetItems(items);
                _a->SetSelectedIndex(a_index, false);
                _b->SetSelectedIndex(b_index, false);
                _history_title->SetText(std::format("SAVED {}/8 / {:.2f} MiB", items.size(), static_cast<f64>(bytes) / 1048576.0));
            }
            const auto *a = Find(_state, _state._a), *b = Find(_state, _state._b);
            _export->SetInteractiveEnabled(a && b);
            _a->SetInteractiveEnabled(a != nullptr && _mode != 0);
            _b->SetInteractiveEnabled(b != nullptr);
            _distribution->SetVisibility(_mode == 0 ? EVisibility::kVisible : EVisibility::kCollapsed);
            _selection_details->SetVisibility(_mode == 0 ? EVisibility::kVisible : EVisibility::kCollapsed);
            _table->SetVisibility(_mode == 0 ? EVisibility::kCollapsed : EVisibility::kVisible);
            _changes->SetVisibility(_mode == 0 ? EVisibility::kCollapsed : EVisibility::kVisible);
            _owner_inspector->SetVisibility(_owner_mode ? EVisibility::kVisible : EVisibility::kCollapsed);
            _source.SetRows(_state, _identities, _owner_mode);
            _table->Refresh();
            if (_owner_mode) _owner_inspector->SetText("Select an owner metric to inspect per-domain coverage and CPU tags.");
            if (a && b)
            {
                auto delta = [this](const char *domain, const char *scope, const char *metric)
                {
                    const auto it = std::find_if(_state._groups.begin(), _state._groups.end(),
                                                 [=](const auto &row) { return row._domain == domain && row._scope == scope && row._metric == metric; });
                    return it == _state._groups.end() ? String("Unavailable") : Delta(*it);
                };
                _summary->SetText("Private commit delta: " + delta("os_process", "process", "private_usage_bytes") +
                                  "    /    DXGI local delta: " + delta("dxgi", "local", "usage_bytes"));
                String coverage = _state._identity_comparable ? "Same session / non-atomic / complete GPU identity coverage"
                                                              : "Partial / differing capture levels. Added / Removed identities: Unavailable";
                if (!_identities && (_state._filter == 1 || _state._filter == 2 || _state._filter == 5))
                    coverage = "Added / Removed / Retained require the GPU resource identities view.";
                coverage += "\nCPU address identity: Unavailable. Memory growth is not proof of a leak.";
                _coverage->SetText(coverage);
                _coverage->SetTooltip(std::format("A frame {}-{} / B frame {}-{}\n{}\nBuild: {}\nAdapter: {}", Frame(a->_start_frame), Frame(a->_end_frame),
                                                  Frame(b->_start_frame), Frame(b->_end_frame), b->_coverage, b->_build, b->_adapter));
                if (_owner_mode)
                {
                    const auto domain_text = [](const char *name, const MemoryDomainCoverage &coverage)
                    {
                        return std::format("{}: {} ({}/{}, truncated {})", name, MemoryCoverageStatusToCString(coverage._status),
                                           coverage._included_count, coverage._source_count, coverage._truncated_count);
                    };
                    const auto optional_text = [](std::optional<u64> value)
                    { return value ? std::to_string(*value) : String("Unavailable"); };
                    const auto &coverage = b->_object_coverage;
                    _summary->SetText(std::format("Object memory owners | same process session: {} | captured {}/{} objects{}",
                                                  _state._session_comparable ? "yes" : "no", coverage._captured_object_count, coverage._object_count,
                                                  coverage._partial ? " | PARTIAL" : ""));
                    _coverage->SetText(std::format(
                            "CPU Payload and CPU Allocation are separate; GPU Logical and GPU Physical are separate.\n"
                            "GPU retiring bytes are a subset of GPU Physical.\n{} | {}\n{} | {}\n"
                            "Unowned: CPU requested {} B / charge {} B / {} allocations; GPU logical {} B / {} resources; "
                            "GPU physical {} B / {} retiring B / {} allocations.",
                            domain_text("CPU Payload", coverage._cpu_payload), domain_text("CPU Allocation", coverage._cpu_allocation),
                            domain_text("GPU Logical", coverage._gpu_logical), domain_text("GPU Physical", coverage._gpu_physical),
                            optional_text(coverage._unowned_cpu_requested_bytes), optional_text(coverage._unowned_cpu_allocator_charge_bytes),
                            optional_text(coverage._unowned_cpu_allocation_count), optional_text(coverage._unowned_gpu_logical_bytes),
                            optional_text(coverage._unowned_gpu_resource_count), optional_text(coverage._unowned_gpu_physical_bytes),
                            optional_text(coverage._unowned_gpu_retiring_bytes), optional_text(coverage._unowned_gpu_allocation_count)));
                    if (!_state._session_comparable)
                        _coverage->SetText("Owner comparison unavailable: snapshots do not share a nonzero process session. " + _coverage->GetText());
                    _coverage->SetTooltip(std::format("{}\nCPU Payload: {}\nCPU Allocation: {}\nGPU Logical: {}\nGPU Physical: {}",
                                                      coverage._coverage_note, coverage._cpu_payload._note,
                                                      coverage._cpu_allocation._note, coverage._gpu_logical._note,
                                                      coverage._gpu_physical._note));
                }
            }
            if (_mode == 0)
            {
                RefreshComposition();
                _summary->SetText("Snapshot B / Objects by type. Select a type, then inspect the largest objects in that type.");
                _coverage->SetText(
                        "CPU payload and GPU logical sizes are separate. % Captured uses known captured bytes; % In type uses the original type total.\n"
                        "Search changes visible area, not these denominators. Unavailable sizes have no area; these views are not process RAM or GPU "
                        "residency.");
                _coverage->SetTooltip(b ? b->_coverage : "Capture a snapshot to begin.");
            }
            _status->SetText(_state._status.empty() ? "Capture Snapshot in the toolbar to begin." : _state._status);
            _status->SetTooltip(_status->GetText());
        }
    };

    MemoryInsightsSnapshotsPanel::MemoryInsightsSnapshotsPanel() : _impl(MakeScope<Impl>()) { _impl->Build(); }
    MemoryInsightsSnapshotsPanel::~MemoryInsightsSnapshotsPanel() = default;
    Ref<UI::Border> MemoryInsightsSnapshotsPanel::Root() const { return _impl->_root; }
    void MemoryInsightsSnapshotsPanel::Capture()
    {
        CaptureSnapshot(_impl->_state);
        _impl->Refresh(true);
    }
}// namespace Ailu::Editor
