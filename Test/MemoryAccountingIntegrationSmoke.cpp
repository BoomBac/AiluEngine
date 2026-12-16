#include <optional>
#include "Render/GpuResourceRegistry.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include "Render/GpuResource.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    u32 s_checks = 0u;
    u32 s_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    String Csv(StringView value)
    {
        if (value.find_first_of(",\"\r\n") == StringView::npos) return String(value);
        String escaped{"\""};
        for (const char character : value)
        {
            if (character == '\"') escaped += "\"\"";
            else escaped.push_back(character);
        }
        escaped.push_back('\"');
        return escaped;
    }

    String JsonOptional(const std::optional<u64> &value)
    {
        return value.has_value() ? std::to_string(*value) : "null";
    }

    String ReportOptional(const std::optional<u64> &value)
    {
        return value.has_value() ? std::to_string(*value) : "Unavailable";
    }

    String CsvOptional(const std::optional<u64> &value)
    {
        return value.has_value() ? std::to_string(*value) : "Unavailable";
    }

    void WriteCsvRow(std::ostream &output, const std::array<String, 17u> &fields)
    {
        for (u32 index = 0u; index < fields.size(); ++index)
        {
            if (index != 0u) output << ',';
            output << Csv(fields[index]);
        }
        output << '\n';
    }

    const ObjectMemorySnapshot *FindObject(const EngineMemoryInventorySnapshot &inventory, ObjectId object_id)
    {
        const auto found = std::find_if(inventory._objects.begin(), inventory._objects.end(),
            [object_id](const auto &row) { return row._object_id == object_id; });
        return found == inventory._objects.end() ? nullptr : &*found;
    }

    struct TimingRange
    {
        f64 _median_ms = 0.0;
        f64 _min_ms = 0.0;
        f64 _max_ms = 0.0;
    };

    TimingRange Measure(const std::array<f64, 7> &source)
    {
        auto samples = source;
        std::sort(samples.begin(), samples.end());
        return {samples[samples.size() / 2u], samples.front(), samples.back()};
    }

    template<typename QuickCapture, typename DetailedCapture>
    std::pair<TimingRange, TimingRange> MeasureCaptureCost(QuickCapture &&quick_capture, DetailedCapture &&detailed_capture)
    {
        for (u32 index = 0u; index < 2u; ++index)
        {
            quick_capture();
            detailed_capture();
        }
        std::array<f64, 7> quick_samples{}, detailed_samples{};
        const auto sample = [](auto &&capture)
        {
            const auto start = std::chrono::steady_clock::now();
            capture();
            return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
        };
        for (u32 index = 0u; index < quick_samples.size(); ++index)
        {
            if ((index & 1u) == 0u)
            {
                quick_samples[index] = sample(quick_capture);
                detailed_samples[index] = sample(detailed_capture);
            }
            else
            {
                detailed_samples[index] = sample(detailed_capture);
                quick_samples[index] = sample(quick_capture);
            }
        }
        return {Measure(quick_samples), Measure(detailed_samples)};
    }

    void WriteReport(const std::filesystem::path &out_dir, const EngineMemoryInventorySnapshot &inventory,
                     ObjectId mesh_id, const TimingRange &quick, const TimingRange &detailed,
                     const TimingRange &inventory_without_objects, const TimingRange &inventory_with_objects)
    {
        const auto *mesh = FindObject(inventory, mesh_id);
        std::ofstream csv(out_dir / "mesh-memory-domains.csv", std::ios::binary | std::ios::trunc);
        csv << "object_id,name,type,domain,status,used_bytes,capacity_bytes,requested_bytes,allocator_charge_bytes,count,logical_bytes,physical_total_bytes,live_bytes,retiring_bytes,placed_bytes,committed_bytes,coverage_note\n";
        if (mesh != nullptr)
        {
            const auto id = std::to_string(mesh->_object_id);
            const auto name = mesh->_name;
            const auto type = mesh->_type;
            const String unavailable = "Unavailable";
            const String na = "N/A";
            WriteCsvRow(csv, {id, name, type, "CPU Payload", MemoryCoverageStatusToCString(mesh->_cpu_payload_coverage._status),
                              CsvOptional(mesh->_cpu_payload_used_bytes), CsvOptional(mesh->_cpu_payload_capacity_bytes), unavailable,
                              unavailable, unavailable, na, na, na, na, na, na, mesh->_cpu_payload_coverage._note});
            WriteCsvRow(csv, {id, name, type, "CPU Allocation", MemoryCoverageStatusToCString(mesh->_cpu_allocation_coverage._status),
                              na, na, CsvOptional(mesh->_cpu_allocation_requested_bytes), CsvOptional(mesh->_cpu_allocator_charge_bytes),
                              CsvOptional(mesh->_cpu_allocation_count), na, na, na, na, na, na, mesh->_cpu_allocation_coverage._note});
            for (const auto &tag : mesh->_cpu_tags)
                WriteCsvRow(csv, {id, name, type, String("CPU Allocation Tag ") + String(MemoryTagToString(tag._tag)), "available", na, na,
                                  std::to_string(tag._requested_bytes), std::to_string(tag._allocator_charge_bytes),
                                  std::to_string(tag._allocation_count), na, na, na, na, na, na, "Explicit Debug Owner + Tag capture"});
            WriteCsvRow(csv, {id, name, type, "GPU Logical", MemoryCoverageStatusToCString(mesh->_gpu_logical_coverage._status), na, na,
                              na, na, CsvOptional(mesh->_gpu_resource_count), CsvOptional(mesh->_gpu_logical_bytes), na, na, na, na, na,
                              mesh->_gpu_logical_coverage._note});
            WriteCsvRow(csv, {id, name, type, "GPU Physical", MemoryCoverageStatusToCString(mesh->_gpu_physical_coverage._status), na, na,
                              na, na, CsvOptional(mesh->_gpu_allocation_count), na, CsvOptional(mesh->_gpu_physical_bytes),
                              CsvOptional(mesh->_gpu_live_bytes), CsvOptional(mesh->_gpu_retiring_bytes), CsvOptional(mesh->_gpu_placed_bytes),
                              CsvOptional(mesh->_gpu_committed_bytes), mesh->_gpu_physical_coverage._note});
        }

        std::ofstream gpu_csv(out_dir / "mesh-gpu-allocations.csv", std::ios::binary | std::ios::trunc);
        gpu_csv << "allocation_id,resource_object_id,owner_object_id,allocation_size,placed,retiring,retire_fence\n";
        for (const auto &allocation : inventory._stats._gpu_memory._allocations)
            if (allocation._managed && allocation._owner_object_id == mesh_id)
            {
                gpu_csv << allocation._allocation_id << ',' << allocation._resource_object_id << ',' << allocation._owner_object_id << ','
                        << allocation._allocation_size << ',' << (allocation._placed ? 1 : 0) << ',' << (allocation._retiring ? 1 : 0) << ',';
                if (allocation._retire_fence) gpu_csv << *allocation._retire_fence;
                gpu_csv << '\n';
            }

        std::ofstream json(out_dir / "memory-accounting-integration.json", std::ios::binary | std::ios::trunc);
        json << "{\n  \"session_id\": " << inventory._session_id << ",\n  \"object_count\": " << inventory._object_coverage._object_count
             << ",\n  \"captured_object_count\": " << inventory._object_coverage._captured_object_count
             << ",\n  \"truncated_object_count\": " << inventory._object_coverage._truncated_object_count
             << ",\n  \"mesh_object_id\": " << mesh_id << ",\n  \"quick_capture_ms\": {\"median\": " << quick._median_ms
             << ", \"min\": " << quick._min_ms << ", \"max\": " << quick._max_ms << "},\n  \"detailed_capture_ms\": {\"median\": "
             << detailed._median_ms << ", \"min\": " << detailed._min_ms << ", \"max\": " << detailed._max_ms
             << "},\n  \"inventory_without_objects_ms\": {\"median\": " << inventory_without_objects._median_ms
             << ", \"min\": " << inventory_without_objects._min_ms << ", \"max\": " << inventory_without_objects._max_ms
             << "},\n  \"inventory_with_objects_ms\": {\"median\": " << inventory_with_objects._median_ms
             << ", \"min\": " << inventory_with_objects._min_ms << ", \"max\": " << inventory_with_objects._max_ms << "}";
        if (mesh != nullptr)
            json << ",\n  \"mesh\": {\"id\": " << mesh->_object_id << ", \"payload_used\": "
                 << JsonOptional(mesh->_cpu_payload_used_bytes) << ", \"payload_capacity\": "
                 << JsonOptional(mesh->_cpu_payload_capacity_bytes) << ", \"cpu_requested\": "
                 << JsonOptional(mesh->_cpu_allocation_requested_bytes) << ", \"cpu_allocator_charge\": "
                 << JsonOptional(mesh->_cpu_allocator_charge_bytes) << ", \"cpu_count\": " << JsonOptional(mesh->_cpu_allocation_count)
                 << ", \"gpu_logical\": " << JsonOptional(mesh->_gpu_logical_bytes) << ", \"gpu_resources\": "
                 << JsonOptional(mesh->_gpu_resource_count) << ", \"gpu_physical\": " << JsonOptional(mesh->_gpu_physical_bytes)
                 << ", \"gpu_live\": " << JsonOptional(mesh->_gpu_live_bytes) << ", \"gpu_retiring\": "
                 << JsonOptional(mesh->_gpu_retiring_bytes) << ", \"gpu_allocations\": " << JsonOptional(mesh->_gpu_allocation_count)
                 << ", \"partial\": " << (mesh->_partial ? "true" : "false") << "}";
        json << "\n}\n";

        std::ofstream report(out_dir / "mesh-memory-accounting-report.md", std::ios::binary | std::ios::trunc);
        report << "# Same-session Mesh memory accounting\n\n"
               << "This report was captured from one offscreen Debug process. ObjectId `" << mesh_id << "` is session-local. "
               << "The four domains remain separate and are not added together.\n\n";
        if (mesh == nullptr)
        {
            report << "Mesh row unavailable in the bounded object capture. Global truncation: "
                   << inventory._object_coverage._truncated_object_count << ".\n";
        }
        else
        {
            report << "| Domain | Status | Used / logical | Capacity | Requested | Allocator charge | Count | Physical total | Live physical | Retiring | Placed | Committed |\n"
                      "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
            report << "| CPU Payload | " << MemoryCoverageStatusToCString(mesh->_cpu_payload_coverage._status) << " | "
                   << ReportOptional(mesh->_cpu_payload_used_bytes) << " | " << ReportOptional(mesh->_cpu_payload_capacity_bytes)
                   << " | Unavailable | Unavailable | Unavailable | Unavailable | Unavailable | Unavailable | Unavailable | Unavailable |\n";
            report << "| CPU Allocation | " << MemoryCoverageStatusToCString(mesh->_cpu_allocation_coverage._status)
                   << " | N/A | N/A | " << ReportOptional(mesh->_cpu_allocation_requested_bytes) << " | "
                   << ReportOptional(mesh->_cpu_allocator_charge_bytes) << " | " << ReportOptional(mesh->_cpu_allocation_count)
                   << " | N/A | N/A | N/A | N/A | N/A |\n";
            report << "| GPU Logical | " << MemoryCoverageStatusToCString(mesh->_gpu_logical_coverage._status)
                   << " | " << ReportOptional(mesh->_gpu_logical_bytes) << " | N/A | N/A | N/A | "
                   << ReportOptional(mesh->_gpu_resource_count) << " | N/A | N/A | N/A | N/A | N/A |\n";
            report << "| GPU Physical | " << MemoryCoverageStatusToCString(mesh->_gpu_physical_coverage._status)
                   << " | N/A | N/A | N/A | N/A | " << ReportOptional(mesh->_gpu_allocation_count) << " | "
                   << ReportOptional(mesh->_gpu_physical_bytes) << " | " << ReportOptional(mesh->_gpu_live_bytes) << " | " << ReportOptional(mesh->_gpu_retiring_bytes) << " | "
                   << ReportOptional(mesh->_gpu_placed_bytes) << " | " << ReportOptional(mesh->_gpu_committed_bytes) << " |\n\n"
                   << "## Coverage\n\n"
                   << "- CPU Payload: " << mesh->_cpu_payload_coverage._note << "\n"
                   << "- CPU Allocation: " << mesh->_cpu_allocation_coverage._note << "\n"
                   << "- GPU Logical: " << mesh->_gpu_logical_coverage._note << "\n"
                   << "- GPU Physical: " << mesh->_gpu_physical_coverage._note << "\n";
        }
        report << "\nQuick stats capture median/min/max: " << quick._median_ms << '/' << quick._min_ms << '/' << quick._max_ms
               << " ms. Detailed inventory with object rows: " << detailed._median_ms << '/' << detailed._min_ms << '/'
               << detailed._max_ms << " ms. Same-scope inventory without object rows: " << inventory_without_objects._median_ms << '/'
               << inventory_without_objects._min_ms << '/' << inventory_without_objects._max_ms
               << " ms; with object rows: " << inventory_with_objects._median_ms << '/' << inventory_with_objects._min_ms << '/'
               << inventory_with_objects._max_ms
               << " ms. Seven samples each after two warmups, interleaved. These are fixture/process capture costs, not whole Editor frame overhead.\n";
    }

    void TestSyntheticJoin()
    {
        CpuAssetPayloadStats payload;
        payload._available = true;
        payload._objects_included = true;
        payload._object_count = 1u;
        payload._measured_object_count = 1u;
        CpuAssetPayloadObject payload_row;
        payload_row._object_id = 7001u;
        payload_row._identity = "object:7001";
        payload_row._name = "Synthetic mesh";
        payload_row._type = "Mesh";
        payload_row._payload_bytes = 100u;
        payload_row._capacity_bytes = 128u;
        payload._objects.push_back(payload_row);

        AllocatorOwnerCaptureSnapshot cpu_owner;
        cpu_owner._available = true;
        cpu_owner._source_allocation_count = 2u;
        cpu_owner._included_allocation_count = 2u;
        cpu_owner._rows.push_back({7001u, EMemoryTag::kResource, 200u, 256u, 2u});

        Vector<GpuResourceInventoryEntry> gpu_resources;
        GpuResourceInventoryEntry first_resource;
        first_resource._object_id = 7101u;
        first_resource._allocation_owner_id = 7001u;
        first_resource._logical_bytes = 300u;
        gpu_resources.push_back(first_resource);
        GpuResourceInventoryEntry duplicate_resource = first_resource;
        duplicate_resource._logical_bytes = 300u;
        gpu_resources.push_back(duplicate_resource);

        GpuResourceInventorySummary gpu_summary;
        gpu_summary._available = true;
        gpu_summary._alive_count = 2u;
        gpu_summary._total_count = 2u;
        gpu_summary._total_logical_bytes = 600u;
        GpuOwnerAllocationSnapshot physical;
        physical._available = true;
        GpuOwnerAllocationStats physical_owner;
        physical_owner._owner_id = 7001u;
        physical_owner._live_bytes = 400u;
        physical_owner._retiring_bytes = 50u;
        physical_owner._placed_bytes = 450u;
        physical_owner._allocation_count = 3u;
        physical_owner._retiring_allocation_count = 1u;
        physical._owners.push_back(physical_owner);

        Vector<ObjectMemorySnapshot> rows;
        const auto full = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary, physical, 8u, 55u, rows);
        Check(full._available && !full._partial && rows.size() == 1u, "synthetic four-domain object joins under a typed ObjectId");
        if (!rows.empty())
        {
            Check(rows[0]._object_id == 7001u && rows[0]._cpu_payload_used_bytes == 100u && rows[0]._cpu_allocation_requested_bytes == 200u &&
                  rows[0]._gpu_logical_bytes == 300u && rows[0]._gpu_resource_count == 1u,
                  "synthetic join preserves four independent values and deduplicates repeated logical Resource ObjectId");
            Check(rows[0]._gpu_physical_bytes == 450u && rows[0]._gpu_retiring_bytes == 50u && rows[0]._gpu_live_bytes == 400u,
                  "synthetic physical total is live plus retiring with retiring as a subset");
        }

        Vector<ObjectMemorySnapshot> truncated_rows;
        const auto truncated = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary, physical, 0u, 55u,
                                                                         truncated_rows);
        Check(truncated._partial && truncated._truncated_object_count > 0u && truncated_rows.empty(),
              "zero object-row bound reports truncation rather than complete empty coverage");

        AllocatorOwnerCaptureSnapshot unavailable_cpu;
        unavailable_cpu._available = false;
        unavailable_cpu._rows = cpu_owner._rows;
        unavailable_cpu._unavailable_reason = "Per-owner details unavailable in this build";
        Vector<ObjectMemorySnapshot> missing_cpu_rows;
        const auto missing_cpu = MemoryDebugService::BuildObjectMemoryRows(payload, unavailable_cpu, gpu_resources, gpu_summary, physical,
                                                                            8u, 55u, missing_cpu_rows);
        EngineMemoryInventorySnapshot missing_cpu_inventory;
        missing_cpu_inventory._objects = missing_cpu_rows;
        const auto *missing_cpu_row = FindObject(missing_cpu_inventory, 7001u);
        Check(missing_cpu._cpu_allocation._status == EMemoryCoverageStatus::kUnavailable && missing_cpu_row != nullptr &&
                  !missing_cpu_row->_cpu_allocation_requested_bytes && !missing_cpu_row->_cpu_allocator_charge_bytes &&
                  !missing_cpu_row->_cpu_allocation_count && missing_cpu_row->_cpu_tags.empty() &&
                  missing_cpu_row->_cpu_allocation_coverage._status == EMemoryCoverageStatus::kUnavailable,
              "unavailable CPU Owner domain remains unavailable and null, never a fictitious zero");

        auto unavailable_payload = payload;
        unavailable_payload._available = false;
        unavailable_payload._object_count = 9u;
        unavailable_cpu._source_allocation_count = 9u;
        unavailable_cpu._included_allocation_count = 7u;
        unavailable_cpu._truncated_allocation_count = 2u;
        auto unavailable_logical = gpu_summary;
        unavailable_logical._available = false;
        unavailable_logical._pending_add_count = 3u;
        auto unavailable_physical = physical;
        unavailable_physical._available = false;
        unavailable_physical._source_allocation_count = 9u;
        unavailable_physical._included_allocation_count = 7u;
        unavailable_physical._truncated_allocation_count = 2u;
        Vector<ObjectMemorySnapshot> unavailable_rows;
        const auto unavailable = MemoryDebugService::BuildObjectMemoryRows(unavailable_payload, unavailable_cpu, gpu_resources,
            unavailable_logical, unavailable_physical, 8u, 55u, unavailable_rows);
        const auto no_counts = [](const MemoryDomainCoverage &domain)
        { return domain._status == EMemoryCoverageStatus::kUnavailable && domain._source_count == 0u &&
                 domain._included_count == 0u && domain._truncated_count == 0u; };
        Check(unavailable_rows.empty() && no_counts(unavailable._cpu_payload) && no_counts(unavailable._cpu_allocation) &&
                  no_counts(unavailable._gpu_logical) && no_counts(unavailable._gpu_physical),
              "unavailable sources ignore stale rows and coverage counters across all four domains");
        auto summary_only_payload = payload;
        summary_only_payload._objects_included = false;
        Vector<ObjectMemorySnapshot> summary_only_rows;
        const auto summary_only = MemoryDebugService::BuildObjectMemoryRows(summary_only_payload, unavailable_cpu, {},
            unavailable_logical, unavailable_physical, 8u, 55u, summary_only_rows);
        Check(summary_only_rows.empty() && summary_only._cpu_payload._status == EMemoryCoverageStatus::kUnavailable &&
                  summary_only._cpu_payload._source_count == payload._object_count && summary_only._cpu_payload._included_count == 0u &&
                  summary_only._cpu_payload._truncated_count == 0u,
              "payload summary without requested object rows preserves only the known source count");

        Vector<ObjectMemorySnapshot> capped_rows;
        const auto capped = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary, physical, 1u, 55u,
                                                                        capped_rows);
        Check(capped_rows.size() <= 1u && capped._captured_object_count <= 1u,
              "synthetic builder obeys explicit object row capacity");

        auto second_payload_row = payload_row;
        second_payload_row._object_id = 7002u;
        second_payload_row._identity = "object:7002";
        second_payload_row._name = "Payload-only object";
        payload._objects.push_back(second_payload_row);
        payload._object_count = 2u;
        payload._measured_object_count = 2u;
        Vector<ObjectMemorySnapshot> overflow_rows;
        const auto overflow = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary, physical, 1u, 55u,
                                                                         overflow_rows);
        Check(overflow._partial && overflow._truncated_object_count == 1u && overflow_rows.size() == 1u &&
                  overflow_rows[0]._partial,
              "synthetic object row cap marks retained rows Partial when another ObjectId is omitted");

        Vector<ObjectMemorySnapshot> full_rows;
        const auto full_capture = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary, physical,
                                                                              8u, 55u, full_rows);
        EngineMemoryInventorySnapshot full_inventory;
        full_inventory._objects = full_rows;
        const auto *payload_only = FindObject(full_inventory, 7002u);
        Check(full_capture._captured_object_count == 2u && payload_only != nullptr && payload_only->_cpu_payload_used_bytes &&
                  !payload_only->_cpu_allocation_requested_bytes && !payload_only->_gpu_logical_bytes && !payload_only->_gpu_physical_bytes,
              "Payload-only object stays present while unknown allocation and GPU domains remain null");
        Check(MemoryDebugService::CanCompareObjectMemorySessions(55u, 55u) &&
                  !MemoryDebugService::CanCompareObjectMemorySessions(55u, 56u) &&
                  !MemoryDebugService::CanCompareObjectMemorySessions(0u, 0u),
              "ObjectId comparison requires a matching nonzero process session");
        auto truncated_cpu = cpu_owner;
        truncated_cpu._included_allocation_count = 1u;
        truncated_cpu._truncated_allocation_count = 1u;
        Vector<ObjectMemorySnapshot> cpu_truncated_rows;
        const auto cpu_truncated = MemoryDebugService::BuildObjectMemoryRows(payload, truncated_cpu, gpu_resources, gpu_summary, physical,
                                                                              8u, 55u, cpu_truncated_rows);
        EngineMemoryInventorySnapshot cpu_partial_inventory;
        cpu_partial_inventory._objects = cpu_truncated_rows;
        const auto *cpu_partial_row = FindObject(cpu_partial_inventory, 7001u);
        Check(cpu_truncated._partial && cpu_partial_row != nullptr &&
                  cpu_partial_row->_cpu_allocation_coverage._status == EMemoryCoverageStatus::kPartial && cpu_partial_row->_partial,
              "CPU source allocation truncation propagates Partial coverage to affected ObjectId row");

        auto truncated_payload = payload;
        truncated_payload._objects_truncated = true;
        Vector<ObjectMemorySnapshot> payload_truncated_rows;
        const auto payload_truncated = MemoryDebugService::BuildObjectMemoryRows(truncated_payload, cpu_owner, gpu_resources, gpu_summary,
                                                                                 physical, 8u, 55u, payload_truncated_rows);
        EngineMemoryInventorySnapshot payload_partial_inventory;
        payload_partial_inventory._objects = payload_truncated_rows;
        const auto *payload_partial_row = FindObject(payload_partial_inventory, 7001u);
        Check(payload_truncated._partial && payload_partial_row != nullptr && payload_partial_row->_partial &&
                  payload_partial_row->_cpu_payload_coverage._status == EMemoryCoverageStatus::kPartial,
              "payload provider truncation marks affected ObjectId rows Partial");

        auto truncated_gpu_summary = gpu_summary;
        truncated_gpu_summary._truncated = true;
        Vector<ObjectMemorySnapshot> logical_truncated_rows;
        const auto logical_truncated = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, truncated_gpu_summary,
                                                                                 physical, 8u, 55u, logical_truncated_rows);
        EngineMemoryInventorySnapshot logical_partial_inventory;
        logical_partial_inventory._objects = logical_truncated_rows;
        const auto *logical_partial_row = FindObject(logical_partial_inventory, 7001u);
        Check(logical_truncated._partial && logical_partial_row != nullptr && logical_partial_row->_partial &&
                  logical_partial_row->_gpu_logical_coverage._status == EMemoryCoverageStatus::kPartial,
              "GPU logical resource truncation marks affected ObjectId rows Partial");

        auto truncated_physical = physical;
        truncated_physical._partial = true;
        Vector<ObjectMemorySnapshot> physical_truncated_rows;
        const auto physical_truncated = MemoryDebugService::BuildObjectMemoryRows(payload, cpu_owner, gpu_resources, gpu_summary,
                                                                                   truncated_physical, 8u, 55u, physical_truncated_rows);
        EngineMemoryInventorySnapshot physical_partial_inventory;
        physical_partial_inventory._objects = physical_truncated_rows;
        const auto *physical_partial_row = FindObject(physical_partial_inventory, 7001u);
        Check(physical_truncated._partial && physical_partial_row != nullptr && physical_partial_row->_partial &&
                  physical_partial_row->_gpu_physical_coverage._status == EMemoryCoverageStatus::kPartial,
              "GPU physical owner truncation marks affected ObjectId rows Partial");
    }

    void TestSnapshotCache(MemoryDebugService &service, const EngineMemoryInventorySnapshot &source, ObjectId mesh_id)
    {
        service.ClearTelemetrySnapshots();
        EngineTelemetrySnapshotRecord first;
        EngineTelemetrySnapshotRecord latest;
        String error_code, error_message;
        for (u32 index = 0u; index < kMemoryTelemetrySnapshotCacheCapacity + 3u; ++index)
        {
            const auto record = service.CreateTelemetrySnapshot(false, 60.0);
            if (index == 0u) first = record;
            if (index + 1u == kMemoryTelemetrySnapshotCacheCapacity + 3u)
                Check(service.QueryTelemetrySnapshot(record._snapshot_id, latest, error_code, error_message),
                      "newest bounded user snapshot remains queryable");
        }
        Check(first._inventory._session_id == source._session_id && latest._inventory._session_id == source._session_id &&
                  MemoryDebugService::CanCompareObjectMemorySessions(first._inventory._session_id, latest._inventory._session_id),
              "A/B object identities remain scoped to the same process session");
        Check(first._inventory._stats._gpu_memory._allocations.empty() && latest._inventory._stats._gpu_memory._allocations.empty() &&
                  first._inventory._stats._gpu_memory._heaps.empty() && latest._inventory._stats._gpu_memory._heaps.empty() &&
                  first._inventory._stats._gpu_memory._allocations.capacity() == 0u &&
                  latest._inventory._stats._gpu_memory._allocations.capacity() == 0u &&
                  first._inventory._stats._gpu_memory._heaps.capacity() == 0u &&
                  latest._inventory._stats._gpu_memory._heaps.capacity() == 0u,
              "bounded user telemetry snapshots do not retain per-allocation GPU records");
        Check(FindObject(first._inventory, mesh_id) != nullptr, "bounded user snapshot stores joined object rows");
        Check(service.TelemetrySnapshotCacheCount() == kMemoryTelemetrySnapshotCacheCapacity,
              "owner summary cache stays within existing snapshot capacity");
        const auto gpu_snapshot = service.CreateTelemetrySnapshot(true, 60.0);
        const auto *gpu_mesh = FindObject(gpu_snapshot._inventory, mesh_id);
        Check(gpu_snapshot._inventory._stats._gpu_memory._allocations.empty() && gpu_snapshot._inventory._stats._gpu_memory._heaps.empty() &&
                  gpu_snapshot._inventory._stats._gpu_memory._allocations.capacity() == 0u &&
                  gpu_snapshot._inventory._stats._gpu_memory._heaps.capacity() == 0u &&
                  !gpu_snapshot._inventory._stats._gpu_memory._details_included,
              "GPU-inclusive saved snapshot omits raw allocation and heap free-range records");
        Check(gpu_snapshot._inventory._session_id == source._session_id,
              "GPU-inclusive owner snapshot preserves this process session identity");
        Check(gpu_mesh != nullptr && gpu_mesh->_gpu_physical_bytes.has_value(),
              "GPU-inclusive user snapshot stores bounded physical owner aggregates");
        service.ClearTelemetrySnapshots();
    }

    int Run(const std::filesystem::path &out_dir, const std::filesystem::path &engine_root)
    {
        std::filesystem::create_directories(out_dir);
        const auto run_root = out_dir / "runtime";
        std::filesystem::create_directories(run_root);
        std::filesystem::current_path(run_root);
        Application::SetAppCachePath((run_root / L"Cache").wstring());
        LogMgr::Init();

        ApplicationInitContext init;
        init._runtime_engine_root = engine_root.wstring();
        init._require_project = false;
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._enable_audio = false;
        ApplicationDesc desc;
        desc._window_width = 640u;
        desc._window_height = 360u;
        desc._gameview_width = 640u;
        desc._gameview_height = 360u;

        int result = 0;
        {
            Application app;
            const auto init_result = app.Initialize(desc, init);
            Check(init_result == 0, "offscreen Debug application initializes");
            if (init_result == 0)
            {
                app.SetMultiThreadRendering(false);
                auto &service = MemoryDebugService::Get();
                TestSyntheticJoin();

                auto mesh = MakeRef<Mesh>("MemoryAccountingIntegrationMesh");
                const std::array<Vector3f, 4> vertices{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
                const std::array<Vector3f, 4> normals{{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}}};
                const std::array<Vector4f, 4> tangents{{{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}}};
                const std::array<Vector2f, 4> uvs{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}};
                const std::array<u32, 6> indices_a{{0u, 1u, 2u, 0u, 2u, 3u}};
                const std::array<u32, 3> indices_b{{0u, 3u, 1u}};
                mesh->SetVertices(vertices);
                mesh->SetNormals(normals);
                mesh->SetTangents(tangents);
                mesh->SetUVs(uvs, 0u);
                mesh->AddSubmesh(indices_a);
                mesh->AddSubmesh(indices_b);
                Mesh::ImportedMaterialInfo material;
                material._name = std::string(256u, 'm');
                material._local_id = String(std::string(192u, 'l'));
                mesh->AddCacheMaterial(std::move(material));
                const auto mesh_id = mesh->ID();
                const String uri = "engine://__memory_accounting_integration/mesh";
                const Guid registered_mesh = Guid::Generate();
                AssetCommitEntry mesh_candidate;
                mesh_candidate._guid = registered_mesh;
                mesh_candidate._object = mesh;
                Check(Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get()).CommitGroup(registered_mesh, {std::move(mesh_candidate)}, {},
                                                                            EAssetUpdateReason::kInitialLoad)._success,
                      "accounting fixture uses the single Registry current owner");

                mesh->Apply();
                GraphicsContext::Get().EndFrame();
                GraphicsContext::Get().WaitForGpu();
                GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());

                const auto capture_detailed_inventory = [&]
                {
                    return service.CaptureEngineInventory(kMemoryInventoryMaxExportLimit, 0u, true,
                        kMemoryInventoryMaxExportLimit, true, kMemoryInventoryMaxExportLimit);
                };
                const auto [quick, detailed] = MeasureCaptureCost([&] { (void)service.CaptureEngineStats(true); },
                    [&] { (void)capture_detailed_inventory(); });
                const auto capture_inventory_without_objects = [&]
                {
                    return service.CaptureEngineInventory(kMemoryInventoryMaxExportLimit, 0u, true,
                        kMemoryInventoryMaxExportLimit, false, kMemoryInventoryMaxExportLimit);
                };
                const auto capture_inventory_with_objects = [&]
                {
                    return service.CaptureEngineInventory(kMemoryInventoryMaxExportLimit, 0u, true,
                        kMemoryInventoryMaxExportLimit, true, kMemoryInventoryMaxExportLimit);
                };
                const auto [inventory_without_objects, inventory_with_objects] = MeasureCaptureCost(
                    [&] { (void)capture_inventory_without_objects(); }, [&] { (void)capture_inventory_with_objects(); });
                const auto inventory = capture_detailed_inventory();
                const auto lightweight_stats = service.CaptureEngineStats(true);
                Check(!lightweight_stats._gpu_memory._details_included,
                      "fast engine statistics omit the per-allocation GPU ledger");
                const auto *joined = FindObject(inventory, mesh_id);
                Check(joined != nullptr && inventory._session_id != 0u, "same-session Mesh object row appears with typed ObjectId");
                if (joined != nullptr)
                {
                    Check(joined->_cpu_payload_used_bytes == mesh->GetCpuPayloadUsage()._used_bytes &&
                              joined->_cpu_payload_capacity_bytes == mesh->GetCpuPayloadUsage()._capacity_bytes,
                          "joined CPU Payload matches the live Mesh provider result");
                    Check(joined->_cpu_allocation_requested_bytes && joined->_cpu_allocator_charge_bytes && joined->_cpu_allocation_count &&
                              *joined->_cpu_allocation_requested_bytes > 0u,
                          "joined CPU Owner allocations carry measured requested, charge and count");
                    Check(joined->_gpu_logical_bytes && joined->_gpu_resource_count && *joined->_gpu_resource_count >= 3u,
                          "joined GPU logical totals include vertex streams and two index resource wrappers");
                    Vector<std::pair<ObjectId, u64>> logical_resources;
                    for (const auto &resource : inventory._gpu_resources)
                    {
                        if (resource._allocation_owner_id != mesh_id) continue;
                        const auto seen = std::find_if(logical_resources.begin(), logical_resources.end(),
                            [&](const auto &entry) { return entry.first == resource._object_id; });
                        if (seen == logical_resources.end()) logical_resources.emplace_back(resource._object_id, resource._logical_bytes);
                    }
                    const u64 independent_logical = std::accumulate(logical_resources.begin(), logical_resources.end(), u64{0u},
                        [](u64 total, const auto &entry) { return total + entry.second; });
                    Check(joined->_gpu_logical_bytes == independent_logical && joined->_gpu_resource_count == logical_resources.size(),
                          "joined GPU logical totals match independently deduplicated inventory Resource ObjectIds");
                    Check(joined->_gpu_physical_bytes && joined->_gpu_allocation_count && *joined->_gpu_allocation_count >= 6u,
                          "joined GPU physical total includes unique allocations for all Mesh streams and submeshes");
                    if (joined->_gpu_physical_bytes && joined->_gpu_live_bytes && joined->_gpu_retiring_bytes)
                        Check(*joined->_gpu_physical_bytes == *joined->_gpu_live_bytes + *joined->_gpu_retiring_bytes,
                              "GPU physical total reconciles to live plus retiring subset");
                    Check(joined->_cpu_payload_coverage._status != EMemoryCoverageStatus::kUnavailable &&
                              joined->_cpu_allocation_coverage._status != EMemoryCoverageStatus::kUnavailable &&
                              joined->_gpu_logical_coverage._status != EMemoryCoverageStatus::kUnavailable &&
                              joined->_gpu_physical_coverage._status != EMemoryCoverageStatus::kUnavailable,
                          "all four coverage domains report measured status for the owned Mesh fixture");
                }

                Vector<AllocatorAllocationSnapshot> active_cpu;
                Allocator::Get().CaptureActiveAllocations(active_cpu);
                u64 independent_cpu_requested = 0u;
                u64 independent_cpu_charge = 0u;
                u64 independent_cpu_count = 0u;
                for (const auto &allocation : active_cpu)
                    if (allocation._owner_id == mesh_id)
                    {
                        independent_cpu_requested += allocation._requested_size;
                        independent_cpu_charge += allocation._allocator_charge_bytes;
                        ++independent_cpu_count;
                    }
                Check(joined != nullptr && joined->_cpu_allocation_requested_bytes == independent_cpu_requested &&
                          joined->_cpu_allocator_charge_bytes == independent_cpu_charge &&
                          joined->_cpu_allocation_count == independent_cpu_count,
                      "Object CPU owner totals match independently enumerated active allocation records");
                if (joined != nullptr)
                {
                    u64 tag_requested = 0u, tag_charge = 0u, tag_count = 0u;
                    for (const auto &tag : joined->_cpu_tags)
                    {
                        tag_requested += tag._requested_bytes;
                        tag_charge += tag._allocator_charge_bytes;
                        tag_count += tag._allocation_count;
                    }
                    Check(joined->_cpu_allocation_requested_bytes == tag_requested &&
                              joined->_cpu_allocator_charge_bytes == tag_charge && joined->_cpu_allocation_count == tag_count,
                          "per-Tag requested, charge and count reconcile to joined CPU Owner domain");
                }

                const auto gpu_aggregate = MemoryDebugService::AggregateGpuAllocations(inventory._stats._gpu_memory);
                const auto gpu_owner = std::find_if(gpu_aggregate._owners.begin(), gpu_aggregate._owners.end(),
                    [mesh_id](const auto &row) { return row._owner_id == mesh_id; });
                u64 independent_physical = 0u;
                u64 independent_retiring = 0u;
                u64 independent_physical_count = 0u;
                for (const auto &allocation : inventory._stats._gpu_memory._allocations)
                    if (allocation._managed && allocation._owner_object_id == mesh_id)
                    {
                        if (allocation._retiring) independent_retiring += allocation._allocation_size;
                        independent_physical += allocation._allocation_size;
                        ++independent_physical_count;
                    }
                Check(joined != nullptr && gpu_owner != gpu_aggregate._owners.end() &&
                          joined->_gpu_physical_bytes == gpu_owner->_live_bytes + gpu_owner->_retiring_bytes &&
                          joined->_gpu_retiring_bytes == gpu_owner->_retiring_bytes &&
                          joined->_gpu_physical_bytes == independent_physical && joined->_gpu_retiring_bytes == independent_retiring &&
                          joined->_gpu_allocation_count == independent_physical_count,
                      "joined physical and retiring fields match unique ledger AllocationIds for Mesh owner");

                const auto cache_before = service.TelemetrySnapshotCacheCount();
                TestSnapshotCache(service, inventory, mesh_id);
                Check(service.TelemetrySnapshotCacheCount() == cache_before, "snapshot cache cleanup restores its prior bounded size");

                WriteReport(out_dir, inventory, mesh_id, quick, detailed, inventory_without_objects, inventory_with_objects);
                Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get()).Unregister(registered_mesh);
                mesh.reset();
                GraphicsContext::Get().WaitForGpu();
                GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
                app.Finalize();
            }
            else
                result = 1;
        }
        LogMgr::Shutdown();

        std::ofstream summary(out_dir / "integration-smoke.txt");
        summary << "checks=" << s_checks << " failures=" << s_failures << '\n';
        if (s_failures != 0u) result = 1;
        return result;
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path out_dir = L"F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/integration-smoke";
    std::filesystem::path engine_root;
    for (int index = 1; index + 1 < argc; ++index)
    {
        if (std::string_view(argv[index]) == "--out") out_dir = argv[index + 1];
        else if (std::string_view(argv[index]) == "--engine-root") engine_root = argv[index + 1];
    }
    const auto result = Run(out_dir, engine_root);
    std::cout << "MemoryAccountingIntegrationSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return result;
}
