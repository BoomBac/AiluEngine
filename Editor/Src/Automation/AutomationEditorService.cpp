#include "Automation/AutomationEditorService.h"

#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/ViewCaptureService.h"
#include "Common/EditorLogService.h"
#include "Common/EditorStyle.h"
#include "Common/Selection.h"
#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Plugin/PluginManager.h"
#include "Project/ProjectManager.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "UI/TextRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Widgets/StyleThemeEditor.h"
#include "Widgets/UIAnimationDemo.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>

namespace Ailu
{
    namespace Editor
    {
#ifdef _DEBUG
        void RegisterThemePreview(EditorAutomationRegistry &registry);
#endif

        namespace
        {
            String ToLowerAscii(StringView text)
            {
                String out(text);
                std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return out;
            }

            bool ContainsCaseInsensitive(StringView haystack, StringView needle)
            {
                if (needle.empty())
                    return true;
                return ToLowerAscii(haystack).find(ToLowerAscii(needle)) != String::npos;
            }

            bool IsPathWithinRoot(const std::filesystem::path &root, const std::filesystem::path &target)
            {
                auto root_it = root.begin();
                auto target_it = target.begin();
                for (; root_it != root.end(); ++root_it, ++target_it)
                {
                    if (target_it == target.end())
                        return false;
#if defined(_WIN32)
                    if (ToLowerAscii(root_it->string()) != ToLowerAscii(target_it->string()))
                        return false;
#else
                    if (*root_it != *target_it)
                        return false;
#endif
                }
                return target_it != target.end();
            }

            bool ResolveControlledMemoryArtifactPath(StringView raw_path, std::filesystem::path &out_root,
                                                     std::filesystem::path &out_dest, String &out_error)
            {
                if (raw_path.empty())
                {
                    out_error = "output_path must not be empty";
                    return false;
                }
                std::filesystem::path candidate{String(raw_path)};
                for (const auto &part : candidate)
                {
                    if (part == "..")
                    {
                        out_error = "output_path must not contain '..' path traversal";
                        return false;
                    }
                }
                const std::filesystem::path base_root = ProjectManager::Get().HasOpenedProject()
                    ? (std::filesystem::path(ProjectManager::Get().CurrentProject().RootDirectory()) / "Saved" / "Automation" / "MemoryDiagnostics")
                    : (std::filesystem::path(Application::GetAppCachePath()) / "Automation" / "MemoryDiagnostics");
                std::error_code ec;
                out_root = std::filesystem::weakly_canonical(base_root, ec);
                if (ec)
                    out_root = base_root.lexically_normal();

                std::filesystem::path combined;
                if (candidate.is_relative())
                {
                    if (candidate.has_root_name() || candidate.has_root_directory())
                    {
                        out_error = "relative output_path must not specify a drive or root directory";
                        return false;
                    }
                    combined = out_root / candidate;
                }
                else
                {
                    combined = candidate;
                }

                out_dest = std::filesystem::weakly_canonical(combined, ec);
                if (ec)
                    out_dest = combined.lexically_normal();

                if (!IsPathWithinRoot(out_root, out_dest))
                {
                    out_error = std::format("output_path '{}' must stay within controlled artifact root '{}'",
                                            raw_path, out_root.string());
                    return false;
                }
                if (ToLowerAscii(out_dest.extension().string()) != ".json")
                {
                    out_error = "output_path must use a .json extension";
                    return false;
                }
                if (std::filesystem::exists(out_dest, ec))
                {
                    out_error = std::format("refusing to overwrite existing diagnostic file '{}'", out_dest.string());
                    return false;
                }
                return true;
            }

            AutomationValue OptU64ToAutomation(const std::optional<u64> &val, const String &reason)
            {
                return AutomationValue(AutomationObject{
                    {"available", AutomationValue(val.has_value())},
                    {"value", val.has_value() ? AutomationValue(*val) : AutomationValue(nullptr)},
                    {"reason", val.has_value() ? AutomationValue(nullptr) : AutomationValue(reason)}});
            }

            AutomationObject BuildPoolObject(const MemoryPoolStats &p)
            {
                return AutomationObject{
                    {"name", AutomationValue(p._name)},
                    {"domain", AutomationValue(MemoryPoolDomainToCString(p._domain))},
                    {"slot_index", AutomationValue(p._slot_index)},
                    {"in_use_count", AutomationValue(p._in_use_count)},
                    {"pending_fence_count", AutomationValue(p._pending_fence_count)},
                    {"cached_count", AutomationValue(p._cached_count)},
                    {"total_count", AutomationValue(p._total_count)},
                    {"used_bytes", AutomationValue(p._used_bytes)},
                    {"capacity_bytes", AutomationValue(p._capacity_bytes)},
                    {"retired_bytes", AutomationValue(p._retired_bytes)},
                    {"pending_fence_value", AutomationValue(p._pending_fence_value)},
                    {"completed_fence_value", AutomationValue(p._completed_fence_value)},
                    {"fence_pending", AutomationValue(p._fence_pending)},
                    {"shares_backing", AutomationValue(p._shares_backing)},
                    {"backing_group", AutomationValue(p._backing_group)},
                    {"notes", AutomationValue(p._notes)}};
            }

            AutomationObject BuildNativeAllocationObject(const GpuNativeAllocationInfo &a)
            {
                if (a._allocation_id == 0u)
                    return AutomationObject{{"available", AutomationValue(false)}, {"managed", AutomationValue(false)},
                        {"kind", AutomationValue("unknown")}, {"allocation_id", AutomationValue(nullptr)},
                        {"reason", AutomationValue("Native is outside the physical allocator ledger or not materialized")}};
                return AutomationObject{
                    {"available", AutomationValue(true)},
                    {"owner_tag", AutomationValue("unknown")},
                    {"allocation_id", AutomationValue(a._allocation_id)}, {"heap_id", AutomationValue(a._heap_id)},
                    {"heap_offset", AutomationValue(a._heap_offset)}, {"allocation_size", AutomationValue(a._allocation_size)},
                    {"heap_capacity", AutomationValue(a._heap_capacity)}, {"alignment", AutomationValue(a._alignment)},
                    {"kind", AutomationValue(a._placed ? "placed" : "committed")}, {"managed", AutomationValue(a._managed)},
                    {"activated", AutomationValue(a._activated)}, {"retiring", AutomationValue(a._retiring)},
                    {"retire_fence", a._retire_fence ? AutomationValue(*a._retire_fence) : AutomationValue(nullptr)},
                    {"heap_class", AutomationValue(a._heap_class)}, {"fallback_reason", AutomationValue(a._fallback_reason)}};
            }

            AutomationObject BuildGpuMemoryObject(const GpuMemorySnapshot &snapshot)
            {
                AutomationArray classes, heaps, allocations, fallbacks;
                static constexpr const char *kClassNames[] = {"buffer", "texture", "rtds"};
                for (size_t i = 0; i < snapshot._classes.size(); ++i)
                {
                    const auto &c = snapshot._classes[i];
                    classes.emplace_back(AutomationValue(AutomationObject{
                        {"heap_class", AutomationValue(kClassNames[i])}, {"heap_count", AutomationValue(c._heap_count)},
                        {"empty_heap_count", AutomationValue(c._empty_heap_count)}, {"reserved_bytes", AutomationValue(c._reserved_bytes)},
                        {"live_bytes", AutomationValue(c._live_bytes)}, {"retiring_bytes", AutomationValue(c._retiring_bytes)},
                        {"free_bytes", AutomationValue(c._free_bytes)}, {"live_allocation_count", AutomationValue(c._live_allocation_count)},
                        {"retiring_allocation_count", AutomationValue(c._retiring_allocation_count)},
                        {"committed_count", AutomationValue(c._dedicated_allocation_count)}, {"committed_bytes", AutomationValue(c._dedicated_bytes)},
                        {"largest_free_range", AutomationValue(c._largest_free_range)}, {"free_range_count", AutomationValue(c._free_range_count)},
                        {"creating_bytes", AutomationValue(c._creating_bytes)}, {"creating_count", AutomationValue(c._creating_allocation_count)}}));
                }
                for (const auto &h : snapshot._heaps)
                {
                    AutomationArray ranges;
                    for (const auto &r : h._free_ranges)
                        ranges.emplace_back(AutomationValue(AutomationObject{{"offset", AutomationValue(r._offset)}, {"size", AutomationValue(r._size)}}));
                    heaps.emplace_back(AutomationValue(AutomationObject{
                        {"heap_id", AutomationValue(h._heap_id)}, {"heap_class", AutomationValue(h._heap_class)},
                        {"capacity", AutomationValue(h._capacity)}, {"live_bytes", AutomationValue(h._live_bytes)},
                        {"retiring_bytes", AutomationValue(h._retiring_bytes)}, {"free_bytes", AutomationValue(h._free_bytes)},
                        {"creating_bytes", AutomationValue(h._creating_bytes)}, {"largest_free_range", AutomationValue(h._largest_free_range)},
                        {"free_range_count", AutomationValue(h._free_range_count)},
                        {"fragmentation", h._fragmentation ? AutomationValue(*h._fragmentation) : AutomationValue(nullptr)},
                        {"free_ranges", AutomationValue(std::move(ranges))}}));
                }
                for (const auto &a : snapshot._allocations) allocations.emplace_back(AutomationValue(BuildNativeAllocationObject(a)));
                for (const auto &f : snapshot._fallbacks)
                {
                    u64 current_count = 0u, current_bytes = 0u;
                    if (snapshot._details_included)
                        for (const auto &a : snapshot._allocations)
                            if (!a._placed && a._fallback_reason == f._reason) { ++current_count; current_bytes += a._allocation_size; }
                    fallbacks.emplace_back(AutomationValue(AutomationObject{{"reason", AutomationValue(f._reason)},
                        {"scope", AutomationValue("cumulative_successful_managed_requests")},
                        {"count", AutomationValue(f._count)}, {"bytes", AutomationValue(f._bytes)},
                        {"current_managed_count", snapshot._details_included ? AutomationValue(current_count) : AutomationValue(nullptr)},
                        {"current_managed_bytes", snapshot._details_included ? AutomationValue(current_bytes) : AutomationValue(nullptr)},
                        {"current_reason", snapshot._details_included ? AutomationValue(nullptr) : AutomationValue("Request memory.snapshot for current per-reason records")}}));
                }
                return AutomationObject{
                    {"available", AutomationValue(snapshot._available)}, {"details_included", AutomationValue(snapshot._details_included)},
                    {"coverage_note", AutomationValue(snapshot._coverage_note)}, {"submission_failed", AutomationValue(snapshot._submission_failed)},
                    {"classes", AutomationValue(std::move(classes))}, {"heaps", AutomationValue(std::move(heaps))},
                    {"allocations", AutomationValue(std::move(allocations))}, {"fallbacks", AutomationValue(std::move(fallbacks))},
                    {"pending_event_count", AutomationValue(snapshot._pending_event_count)},
                    {"activation_barrier_count", AutomationValue(snapshot._activation_barrier_count)},
                    {"create_attempt_count", AutomationValue(snapshot._create_attempt_count)},
                    {"create_success_count", AutomationValue(snapshot._create_success_count)},
                    {"create_failure_count", AutomationValue(snapshot._create_failure_count)},
                    {"retirement_count", AutomationValue(snapshot._retirement_count)}, {"trimmed_heap_count", AutomationValue(snapshot._trimmed_heap_count)},
                    {"peak_reserved_bytes", AutomationValue(snapshot._peak_reserved_bytes)}, {"peak_allocated_bytes", AutomationValue(snapshot._peak_allocated_bytes)}};
            }

            AutomationObject BuildGpuResourceObject(const GpuResourceInventoryEntry &e)
            {
                return AutomationObject{
                    {"handle_index", AutomationValue(e._handle_index)},
                    {"handle_generation", AutomationValue(e._handle_generation)},
                    {"native_resource_id", AutomationValue(std::format("0x{:X}", e._native_resource_id))},
                    {"shared_backing_id", AutomationValue(std::format("0x{:X}", e._shared_backing_id))},
                    {"native_version", AutomationValue(e._native_version)},
                    {"name", AutomationValue(e._name)},
                    {"owner_tag", AutomationValue(e._owner_tag)},
                    {"kind", AutomationValue(GpuInventoryKindToCString(e._kind))},
                    {"state", AutomationValue(GpuResourceLifecycleStateToCString(e._state))},
                    {"ownership", AutomationValue(GpuBackingOwnershipToCString(e._ownership))},
                    {"logical_bytes", AutomationValue(e._logical_bytes)},
                    {"allocation", AutomationValue(BuildNativeAllocationObject(e._allocation))},
                    {"native_allocation_bytes", e._native_allocation_bytes.has_value() ? AutomationValue(*e._native_allocation_bytes) : AutomationValue(nullptr)},
                    {"native_allocation_reason", e._native_allocation_bytes.has_value() ? AutomationValue(nullptr) : AutomationValue(e._native_allocation_unavailable_reason)},
                    {"used_bytes", AutomationValue(e._used_bytes)},
                    {"create_frame", AutomationValue(e._create_frame)},
                    {"last_used_frame", AutomationValue(e._last_used_frame)},
                    {"retire_fence", AutomationValue(e._retire_fence)},
                    {"buffer_size", AutomationValue(e._buffer_size)},
                    {"buffer_element_count", AutomationValue(e._buffer_element_count)},
                    {"buffer_element_stride", AutomationValue(e._buffer_element_stride)},
                    {"width", AutomationValue(e._width)},
                    {"height", AutomationValue(e._height)},
                    {"depth", AutomationValue(e._depth)},
                    {"mip_levels", AutomationValue(e._mip_levels)},
                    {"array_size", AutomationValue(e._array_size)},
                    {"sample_count", AutomationValue(e._sample_count)},
                    {"dimension", AutomationValue(e._dimension)},
                    {"format", AutomationValue(e._format)},
                    {"usage_flags", AutomationValue(e._usage_flags)}};
            }

            AutomationObject BuildCpuAssetStats(const CpuAssetPayloadStats &stats)
            {
                AutomationArray types, objects;
                for (const auto &type : stats._types)
                    types.emplace_back(AutomationObject{
                        {"type", AutomationValue(type._type)}, {"object_count", AutomationValue(type._object_count)},
                        {"measured_count", AutomationValue(type._measured_count)}, {"unavailable_count", AutomationValue(type._unavailable_count)},
                        {"used_bytes", type._measured_count != 0u ? AutomationValue(type._used_bytes) : AutomationValue(nullptr)},
                        {"capacity_bytes", type._measured_count != 0u ? AutomationValue(type._capacity_bytes) : AutomationValue(nullptr)}});
                for (const auto &object : stats._objects)
                    objects.emplace_back(AutomationObject{
                        {"object_id", object._object_id != kInvalidObjectId ? AutomationValue(object._object_id) : AutomationValue(nullptr)},
                        {"identity", AutomationValue(object._identity)}, {"name", AutomationValue(object._name)}, {"type", AutomationValue(object._type)},
                        {"payload_bytes", object._payload_bytes ? AutomationValue(*object._payload_bytes) : AutomationValue(nullptr)},
                        {"capacity_bytes", object._capacity_bytes ? AutomationValue(*object._capacity_bytes) : AutomationValue(nullptr)},
                        {"coverage_note", AutomationValue(object._coverage_note)}, {"unavailable_reason", AutomationValue(object._unavailable_reason)}});
                return AutomationObject{
                    {"available", AutomationValue(stats._available)},
                    {"reason", stats._available ? AutomationValue(nullptr) : AutomationValue(stats._unavailable_reason)},
                    {"asset_count", AutomationValue(stats._asset_count)}, {"sub_asset_count", AutomationValue(stats._sub_asset_count)},
                    {"object_count", AutomationValue(stats._object_count)}, {"measured_object_count", AutomationValue(stats._measured_object_count)},
                    {"unavailable_object_count", AutomationValue(stats._unavailable_object_count)},
                    {"runtime_cooked_payload_count", AutomationValue(stats._runtime_cooked_payload_count)},
                    {"total_tracked_cpu_bytes", AutomationValue(stats._total_tracked_cpu_bytes)},
                    {"total_tracked_cpu_capacity_bytes", AutomationValue(stats._total_tracked_cpu_capacity_bytes)},
                    {"objects_included", AutomationValue(stats._objects_included)}, {"objects_truncated", AutomationValue(stats._objects_truncated)},
                    {"types", AutomationValue(std::move(types))}, {"objects", AutomationValue(std::move(objects))},
                    {"coverage_note", AutomationValue(stats._coverage_note)}};
            }

            AutomationObject BuildMemoryDomainCoverageObject(const MemoryDomainCoverage &coverage)
            {
                return AutomationObject{
                    {"status", AutomationValue(MemoryCoverageStatusToCString(coverage._status))},
                    {"source_count", AutomationValue(coverage._source_count)},
                    {"included_count", AutomationValue(coverage._included_count)},
                    {"truncated_count", AutomationValue(coverage._truncated_count)},
                    {"note", AutomationValue(coverage._note)}};
            }

            AutomationValue NullableU64(const std::optional<u64> &value)
            {
                return value ? AutomationValue(*value) : AutomationValue(nullptr);
            }

            AutomationObject BuildObjectMemoryRow(const ObjectMemorySnapshot &row)
            {
                AutomationArray cpu_tags;
                cpu_tags.reserve(row._cpu_tags.size());
                for (const auto &tag : row._cpu_tags)
                    cpu_tags.emplace_back(AutomationValue(AutomationObject{
                        {"owner_id", AutomationValue(tag._owner_id)},
                        {"tag", AutomationValue(String(MemoryTagToString(tag._tag)))},
                        {"requested_bytes", AutomationValue(tag._requested_bytes)},
                        {"allocator_charge_bytes", AutomationValue(tag._allocator_charge_bytes)},
                        {"allocation_count", AutomationValue(tag._allocation_count)}}));
                return AutomationObject{
                    {"object_id", AutomationValue(row._object_id)},
                    {"name", AutomationValue(row._name)},
                    {"type", AutomationValue(row._type)},
                    {"asset_guid", row._asset_guid ? AutomationValue(*row._asset_guid) : AutomationValue(nullptr)},
                    {"cpu_payload_used_bytes", NullableU64(row._cpu_payload_used_bytes)},
                    {"cpu_payload_capacity_bytes", NullableU64(row._cpu_payload_capacity_bytes)},
                    {"cpu_allocation_requested_bytes", NullableU64(row._cpu_allocation_requested_bytes)},
                    {"cpu_allocator_charge_bytes", NullableU64(row._cpu_allocator_charge_bytes)},
                    {"cpu_allocation_count", NullableU64(row._cpu_allocation_count)},
                    {"cpu_tags", AutomationValue(std::move(cpu_tags))},
                    {"gpu_logical_bytes", NullableU64(row._gpu_logical_bytes)},
                    {"gpu_resource_count", NullableU64(row._gpu_resource_count)},
                    {"gpu_physical_bytes", NullableU64(row._gpu_physical_bytes)},
                    {"gpu_live_bytes", NullableU64(row._gpu_live_bytes)},
                    {"gpu_retiring_bytes", NullableU64(row._gpu_retiring_bytes)},
                    {"gpu_placed_bytes", NullableU64(row._gpu_placed_bytes)},
                    {"gpu_committed_bytes", NullableU64(row._gpu_committed_bytes)},
                    {"gpu_allocation_count", NullableU64(row._gpu_allocation_count)},
                    {"gpu_retiring_allocation_count", NullableU64(row._gpu_retiring_allocation_count)},
                    {"cpu_payload_coverage", AutomationValue(BuildMemoryDomainCoverageObject(row._cpu_payload_coverage))},
                    {"cpu_allocation_coverage", AutomationValue(BuildMemoryDomainCoverageObject(row._cpu_allocation_coverage))},
                    {"gpu_logical_coverage", AutomationValue(BuildMemoryDomainCoverageObject(row._gpu_logical_coverage))},
                    {"gpu_physical_coverage", AutomationValue(BuildMemoryDomainCoverageObject(row._gpu_physical_coverage))},
                    {"partial", AutomationValue(row._partial)}};
            }

            AutomationObject BuildObjectMemoryCoverageObject(const ObjectMemoryCoverageSummary &coverage)
            {
                const auto optional_bytes = [](const std::optional<u64> &value)
                { return value ? AutomationValue(*value) : AutomationValue(nullptr); };
                return AutomationObject{
                    {"available", AutomationValue(coverage._available)},
                    {"partial", AutomationValue(coverage._partial)},
                    {"object_count", AutomationValue(coverage._object_count)},
                    {"captured_object_count", AutomationValue(coverage._captured_object_count)},
                    {"truncated_object_count", AutomationValue(coverage._truncated_object_count)},
                    {"cpu_payload", AutomationValue(BuildMemoryDomainCoverageObject(coverage._cpu_payload))},
                    {"cpu_allocation", AutomationValue(BuildMemoryDomainCoverageObject(coverage._cpu_allocation))},
                    {"gpu_logical", AutomationValue(BuildMemoryDomainCoverageObject(coverage._gpu_logical))},
                    {"gpu_physical", AutomationValue(BuildMemoryDomainCoverageObject(coverage._gpu_physical))},
                    {"unowned_cpu_requested_bytes", optional_bytes(coverage._unowned_cpu_requested_bytes)},
                    {"unowned_cpu_allocator_charge_bytes", optional_bytes(coverage._unowned_cpu_allocator_charge_bytes)},
                    {"unowned_cpu_allocation_count", optional_bytes(coverage._unowned_cpu_allocation_count)},
                    {"unowned_gpu_logical_bytes", optional_bytes(coverage._unowned_gpu_logical_bytes)},
                    {"unowned_gpu_resource_count", optional_bytes(coverage._unowned_gpu_resource_count)},
                    {"unowned_gpu_physical_bytes", optional_bytes(coverage._unowned_gpu_physical_bytes)},
                    {"unowned_gpu_retiring_bytes", optional_bytes(coverage._unowned_gpu_retiring_bytes)},
                    {"unowned_gpu_allocation_count", optional_bytes(coverage._unowned_gpu_allocation_count)},
                    {"coverage_note", AutomationValue(coverage._coverage_note)}};
            }

            AutomationObject BuildAvailabilitySummary(const EngineMemoryStatsSnapshot &stats, bool include_gpu)
            {
                auto domain_status = [](bool available, const String &reason) -> AutomationValue
                {
                    return AutomationValue(AutomationObject{
                        {"available", AutomationValue(available)},
                        {"reason", available ? AutomationValue(nullptr) : AutomationValue(reason)}});
                };
                return AutomationObject{
                    {"process", domain_status(stats._process._working_set_bytes.has_value(), stats._process._unavailable_reason)},
                    {"allocator", domain_status(stats._allocator._available, "Allocator telemetry unavailable")},
                    {"allocator_detailed", domain_status(stats._allocator._detailed_tracking_available, stats._allocator._detailed_unavailable_reason)},
                    {"dxgi", domain_status(stats._dxgi._available, stats._dxgi._unavailable_reason)},
                    {"pools", domain_status(include_gpu && stats._gpu_summary._available, stats._gpu_summary._unavailable_reason)},
                    {"cpu_assets", domain_status(stats._cpu_assets._available, stats._cpu_assets._unavailable_reason)},
                    {"gpu_summary", domain_status(stats._gpu_summary._available, stats._gpu_summary._unavailable_reason)}};
            }

            AutomationObject BuildMemoryStatsPayload(const EngineMemoryStatsSnapshot &stats, bool include_gpu)
            {
                AutomationArray pools;
                pools.reserve(stats._pools.size());
                for (const auto &p : stats._pools)
                    pools.emplace_back(AutomationValue(BuildPoolObject(p)));

                AutomationArray markers;
                markers.reserve(stats._recent_markers.size());
                for (const auto &m : stats._recent_markers)
                {
                    markers.emplace_back(AutomationValue(AutomationObject{
                        {"sequence", AutomationValue(m._sequence)},
                        {"frame", AutomationValue(m._frame)},
                        {"time_sec", AutomationValue(m._time_sec)},
                        {"category", AutomationValue(m._category)},
                        {"detail", AutomationValue(m._detail)}}));
                }

                AutomationObject dxgi{
                    {"available", AutomationValue(stats._dxgi._available)},
                    {"reason", stats._dxgi._available ? AutomationValue(nullptr) : AutomationValue(stats._dxgi._unavailable_reason)},
                    {"adapter_name", AutomationValue(stats._dxgi._adapter_name)},
                    {"adapter_luid_low", AutomationValue(stats._dxgi._adapter_luid_low)},
                    {"adapter_luid_high", AutomationValue(static_cast<i64>(stats._dxgi._adapter_luid_high))},
                    {"node_index", AutomationValue(stats._dxgi._node_index)},
                    {"local_budget_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._local_budget_bytes) : AutomationValue(nullptr)},
                    {"local_current_usage_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._local_current_usage_bytes) : AutomationValue(nullptr)},
                    {"local_available_for_reservation_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._local_available_for_reservation_bytes) : AutomationValue(nullptr)},
                    {"local_current_reservation_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._local_current_reservation_bytes) : AutomationValue(nullptr)},
                    {"non_local_budget_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._non_local_budget_bytes) : AutomationValue(nullptr)},
                    {"non_local_current_usage_bytes", stats._dxgi._available ? AutomationValue(stats._dxgi._non_local_current_usage_bytes) : AutomationValue(nullptr)}};

                AutomationObject allocator_obj{
                    {"available", AutomationValue(stats._allocator._available)},
                    {"detailed_tracking_available", AutomationValue(stats._allocator._detailed_tracking_available)},
                    {"detailed_unavailable_reason", stats._allocator._detailed_tracking_available ? AutomationValue(nullptr) : AutomationValue(stats._allocator._detailed_unavailable_reason)},
                    {"requested_bytes", OptU64ToAutomation(stats._allocator._requested_bytes, "Unavailable")},
                    {"reserved_bytes", OptU64ToAutomation(stats._allocator._reserved_bytes, "Unavailable")},
                    {"peak_requested_bytes", OptU64ToAutomation(stats._allocator._peak_requested_bytes, "Unavailable")},
                    {"peak_reserved_bytes", OptU64ToAutomation(stats._allocator._peak_reserved_bytes, "Unavailable")},
                    {"active_allocation_count", OptU64ToAutomation(stats._allocator._active_allocation_count, stats._allocator._detailed_unavailable_reason)},
                    {"total_allocation_count", OptU64ToAutomation(stats._allocator._total_allocation_count, "Unavailable")},
                    {"total_free_count", OptU64ToAutomation(stats._allocator._total_free_count, "Unavailable")},
                    {"page_count", OptU64ToAutomation(stats._allocator._page_count, "Unavailable")},
                    {"cached_empty_page_count", OptU64ToAutomation(stats._allocator._cached_empty_page_count, "Unavailable")},
                    {"system_allocation_count", OptU64ToAutomation(stats._allocator._system_allocation_count, "Unavailable")},
                    {"system_reserved_bytes", OptU64ToAutomation(stats._allocator._system_reserved_bytes, "Unavailable")},
                    {"saved_snapshot_count", AutomationValue(stats._allocator._saved_snapshot_count)},
                    {"saved_snapshot_capacity", AutomationValue(stats._allocator._saved_snapshot_capacity)}};

                auto cpu_assets = BuildCpuAssetStats(stats._cpu_assets);

                const auto &svc = MemoryDebugService::Get();
                AutomationObject freshness{
                    {"mode", AutomationValue("on_demand_read_only")},
                    {"live_on_call", AutomationValue(true)},
                    {"sample_frame", AutomationValue(stats._frame)},
                    {"sample_time_sec", AutomationValue(stats._time_sec)},
                    {"service_refresh_interval_sec", AutomationValue(static_cast<f64>(svc.RefreshInterval()))},
                    {"service_paused", AutomationValue(svc.IsPaused())},
                    {"detailed_tracking_enabled", AutomationValue(svc.IsTrackLeaksEnabled())}};

                return AutomationObject{
                    {"frame", AutomationValue(stats._frame)},
                    {"time_sec", AutomationValue(stats._time_sec)},
                    {"build_config", AutomationValue(stats._build_config)},
                    {"freshness", AutomationValue(std::move(freshness))},
                    {"scope", AutomationValue(include_gpu ? "process_allocator_dxgi_pools_cpu_assets_gpu_summary" : "process_allocator_cpu_assets")},
                    {"availability", AutomationValue(BuildAvailabilitySummary(stats, include_gpu))},
                    {"process", AutomationValue(AutomationObject{
                        {"working_set_bytes", OptU64ToAutomation(stats._process._working_set_bytes, stats._process._unavailable_reason)},
                        {"private_usage_bytes", OptU64ToAutomation(stats._process._private_usage_bytes, stats._process._unavailable_reason)},
                        {"peak_working_set_bytes", OptU64ToAutomation(stats._process._peak_working_set_bytes, stats._process._unavailable_reason)}})},
                    {"allocator", AutomationValue(std::move(allocator_obj))},
                    {"dxgi", AutomationValue(std::move(dxgi))},
                    {"gpu_memory", AutomationValue(BuildGpuMemoryObject(stats._gpu_memory))},
                    {"pools", AutomationValue(std::move(pools))},
                    {"cpu_assets", AutomationValue(std::move(cpu_assets))},
                    {"gpu_summary", AutomationValue(AutomationObject{
                        {"available", AutomationValue(stats._gpu_summary._available)},
                        {"reason", stats._gpu_summary._available ? AutomationValue(nullptr) : AutomationValue(stats._gpu_summary._unavailable_reason)},
                        {"alive_count", AutomationValue(stats._gpu_summary._alive_count)},
                        {"retiring_count", AutomationValue(stats._gpu_summary._retiring_count)},
                        {"pending_add_count", AutomationValue(stats._gpu_summary._pending_add_count)},
                        {"total_count", AutomationValue(stats._gpu_summary._total_count)}})},
                    {"recent_markers", AutomationValue(std::move(markers))}};
            }

            AutomationResult HandleMemoryStatsRequest(EditorAutomationContext &, const AutomationObject &arguments)
            {
                bool include_gpu = true;
                if (auto it = arguments.find("include_gpu"); it != arguments.end() && it->second.IsBool())
                    include_gpu = it->second.AsBool();
                const auto stats = MemoryDebugService::Get().CaptureEngineStats(include_gpu);
                return AutomationResult::Ok(AutomationValue(BuildMemoryStatsPayload(stats, include_gpu)));
            }
        }// namespace

        void RegisterEditorAutomationMethods(EditorAutomationRegistry &registry, ViewCaptureService *view_capture)
        {
#ifdef _DEBUG
            AutomationMethodDesc animation_demo_desc;
            animation_demo_desc._name = "editor.ui_animation_demo";
            animation_demo_desc._description = "Control temporary native UI transform/style animation demos (Debug only).";
            animation_demo_desc._permission = EAutomationPermission::kSafeWrite;
            animation_demo_desc._input_schema.AddParam("action", "Transform, fade, style and opt-in Popup demo actions.", EAutomationValueType::kString);
            animation_demo_desc._input_schema._params.back()._enum_values = {"show", "start", "reverse", "remove", "close", "fade", "popup_show", "popup_close",
                "visual_show", "visual_close", "visual_normal", "visual_hover", "visual_pressed", "visual_focused", "visual_fade",
                "visual_slow", "visual_fast"};
            registry.Register("editor.ui_animation_demo", std::move(animation_demo_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    if (!UI::UIManager::Get())
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "UIManager unavailable");
                    const auto action_it = arguments.find("action");
                    const String action = action_it == arguments.end() ? "show" : action_it->second.AsString();
                    if (!RunUIAnimationDemoAction(action))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid action, demo closed, or animation targets removed");
                    return AutomationResult::Ok(AutomationValue(true));
                });

            AutomationMethodDesc chrome_desc;
            chrome_desc._name = "editor.chrome";
            chrome_desc._description = "Inspect actual arranged chrome and Dock widget geometry (Debug only).";
            chrome_desc._permission = EAutomationPermission::kReadOnly;
            registry.Register("editor.chrome", std::move(chrome_desc),
                [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                {
                    AutomationArray widgets;
                    auto rect_value = [](Vector4f rect)
                    {
                        return AutomationValue(AutomationArray{AutomationValue((double)rect.x), AutomationValue((double)rect.y),
                            AutomationValue((double)rect.z), AutomationValue((double)rect.w)});
                    };
                    for (const auto &widget : UI::UIManager::Get()->_widgets)
                    {
                        if (!widget || !widget->Root() || widget->_visibility != UI::EVisibility::kVisible) continue;
                        AutomationObject entry;
                        entry.emplace("name", AutomationValue(widget->Name()));
                        entry.emplace("sort_order", AutomationValue(widget->_sort_order));
                        if (const auto *host = widget->Parent())
                            entry.emplace("native_handle", AutomationValue(std::to_string(
                                reinterpret_cast<u64>(host->GetNativeWindowPtr()))));
                        entry.emplace("rect", rect_value(widget->Root()->GetArrangeRect()));
                        const auto cache_status = UI::UIRenderer::Get()->GetWidgetTextureCacheStatus(widget.get());
                        entry.emplace("texture_cache_status", AutomationValue(cache_status == UI::EWidgetTextureCacheStatus::kHit ? "Hit" :
                            cache_status == UI::EWidgetTextureCacheStatus::kRepaint ? "Repaint" : "Geometry"));
                        entry.emplace("invalidation_count", AutomationValue(widget->GetInvalidationCount()));
                        AutomationArray elements;
                        auto visit = [&](auto &&self, UI::UIElement *element) -> void
                        {
                            if (!element || !element->IsVisible()) return;
                            AutomationObject item;
                            item.emplace("name", AutomationValue(element->Name()));
                            item.emplace("rect", rect_value(element->GetArrangeRect()));
                            const auto transform = element->GetTransform();
                            item.emplace("presented_transform", AutomationValue(AutomationArray{
                                AutomationValue((double)transform._position.x), AutomationValue((double)transform._position.y),
                                AutomationValue((double)transform._scale.x), AutomationValue((double)transform._scale.y),
                                AutomationValue((double)transform._rotation)}));
                            if (element->Name().starts_with("UIVisualAnimation"))
                            {
                                item.emplace("opacity", AutomationValue((double)element->GetOpacity()));
                                item.emplace("opacity_multiplier", AutomationValue((double)element->GetAnimatedOpacityMultiplier()));
                                if (const auto *visual = element->GetPresentedVisual())
                                {
                                    auto color_value = [](Color color)
                                    {
                                        return AutomationValue(AutomationArray{AutomationValue((double)color.r), AutomationValue((double)color.g),
                                            AutomationValue((double)color.b), AutomationValue((double)color.a)});
                                    };
                                    item.emplace("background", color_value(visual->_background._tint));
                                    item.emplace("content", color_value(visual->_content_color));
                                    item.emplace("border", color_value(visual->_border_color));
                                    item.emplace("visual_opacity", AutomationValue((double)visual->_opacity));
                                }
                            }
                            if (auto *text = dynamic_cast<UI::Text *>(element)) item.emplace("text", AutomationValue(text->GetText()));
                            if (!element->GetTooltip().empty()) item.emplace("tooltip", AutomationValue(element->GetTooltip()));
                            if (auto *input = dynamic_cast<UI::InputBlock *>(element))
                            {
                                item.emplace("input_text", AutomationValue(input->GetContent()));
                                item.emplace("input_right_aligned", AutomationValue(input->IsTextRightAligned()));
                                item.emplace("input_cursor_pos", AutomationValue(input->CursorPosition()));
                                item.emplace("input_selection_start", AutomationValue(input->SelectionStart()));
                                item.emplace("input_selection_end", AutomationValue(input->SelectionEnd()));
                                item.emplace("input_content_rect", rect_value(input->GetContentRect()));
                                const auto text_size = input->TextRectSize();
                                item.emplace("input_text_size", AutomationValue(AutomationArray{AutomationValue(text_size.x), AutomationValue(text_size.y)}));
                            }
                            if (auto *checkbox = dynamic_cast<UI::CheckBox *>(element))
                            {
                                item.emplace("checked", AutomationValue(checkbox->IsChecked()));
                                item.emplace("mixed", AutomationValue(checkbox->IsMixed()));
                            }
                            if (auto *button = dynamic_cast<UI::Button *>(element)) item.emplace("style_id", AutomationValue(button->GetStyleId()));
                            if (auto *split = dynamic_cast<UI::SplitView *>(element))
                            {
                                item.emplace("split_ratio", AutomationValue(split->GetRatio()));
                                item.emplace("split_horizontal", AutomationValue(split->_is_horizontal));
                            }
                            item.emplace("enabled", AutomationValue(element->IsInteractiveEnabled()));
                            item.emplace("hovered", AutomationValue(element->IsHovered()));
                            item.emplace("pressed", AutomationValue(element->IsPressed()));
                            item.emplace("focused", AutomationValue(element->IsFocused()));
                            elements.emplace_back(AutomationValue(std::move(item)));
                            for (const auto &child : element->GetChildren()) self(self, child.get());
                        };
                        visit(visit, widget->Root());
                        entry.emplace("elements", AutomationValue(std::move(elements)));
                        widgets.emplace_back(AutomationValue(std::move(entry)));
                    }
                    AutomationObject result;
                    result.emplace("widgets", AutomationValue(std::move(widgets)));
                    const auto &animation_stats = UI::UIManager::Get()->Animations().Stats();
                    result.emplace("animation_active_count", AutomationValue(UI::UIManager::Get()->Animations().ActiveCount()));
                    result.emplace("animation_evaluated_count", AutomationValue(animation_stats._evaluated_count));
                    result.emplace("animation_tick_ms", AutomationValue(animation_stats._tick_time_ms));
                    AutomationArray dock_nodes;
                    auto &dock_manager = DockManager::Get();
                    for (const auto &node : dock_manager.GetDebugNodes())
                    {
                        AutomationArray tabs;
                        for (const auto &title : node._tabs)
                            tabs.emplace_back(AutomationValue(title));
                        dock_nodes.emplace_back(AutomationValue(AutomationObject{
                            {"id", AutomationValue(node._id)}, {"parent_id", AutomationValue(node._parent_id)},
                            {"type", AutomationValue(node._type)}, {"native_handle", AutomationValue(std::to_string(node._native_handle))},
                            {"rect", rect_value(node._rect)}, {"drag_rect", rect_value(node._drag_rect)},
                            {"split_ratio", AutomationValue(node._split_ratio)},
                            {"vertical", AutomationValue(node._is_vertical_split)}, {"title", AutomationValue(node._title)},
                            {"tabs", AutomationValue(std::move(tabs))}}));
                    }
                    result.emplace("dock_nodes", AutomationValue(std::move(dock_nodes)));
                    result.emplace("dock_drag_active", AutomationValue(dock_manager.IsDockDragActive()));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
#endif

            AutomationMethodDesc content_scale_desc;
            content_scale_desc._name = "editor.content_scale";
            content_scale_desc._description =
                "Query or override the main window's effective pixels per logical UI unit (Debug acceptance).";
            content_scale_desc._permission = EAutomationPermission::kExternalEffect;
            content_scale_desc._input_schema.AddParam("scale",
                                                      "Positive override; omit to query the current host scale.",
                                                      EAutomationValueType::kFloat);
            registry.Register("editor.content_scale", std::move(content_scale_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto &window = Application::Get().GetWindow();
                    const auto scale_it = arguments.find("scale");
                    if (scale_it != arguments.end())
                    {
                        const f64 scale = scale_it->second.AsFloat(0.0);
                        if (!std::isfinite(scale) || scale < 0.5 || scale > 3.0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "scale must be within [0.5, 3.0]");
                        window.SetContentScaleOverride(static_cast<f32>(scale));
                    }
                    const auto [client_width, client_height] = window.GetClientSize();
                    AutomationObject result{
                        {"scale", AutomationValue(window.GetContentScale())},
                        {"client_width", AutomationValue(static_cast<u32>(client_width))},
                        {"client_height", AutomationValue(static_cast<u32>(client_height))}};
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });

            AutomationMethodDesc theme_desc;
            theme_desc._name = "editor.theme";
            theme_desc._description = "Query or apply the Editor theme pair; optional snapshot saves both reflected objects.";
            theme_desc._permission = EAutomationPermission::kExternalEffect;
            theme_desc._input_schema.AddParam("preset", "Dark or Light preset.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("ui_path", "Custom UITheme file.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("style_path", "Custom EditorStyle file.", EAutomationValueType::kString);
            theme_desc._input_schema.AddParam("snapshot_directory", "Absolute existing directory for theme snapshots.", EAutomationValueType::kString);
            registry.Register("editor.theme", std::move(theme_desc),
                [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto &config = EditorApp::GetEditor()->GetEditorConfig();
                    bool applied = true;
                    const auto preset = arguments.find("preset"), ui = arguments.find("ui_path"), shell = arguments.find("style_path");
                    if (ui != arguments.end() || shell != arguments.end())
                        applied = ApplyEditorTheme(preset != arguments.end() ? preset->second.AsString() : config._theme_preset,
                            shell != arguments.end() ? Path(shell->second.AsString()) : GetActiveEditorStylePath(),
                            ui != arguments.end() ? Path(ui->second.AsString()) : GetActiveUIThemePath());
                    else if (preset != arguments.end()) applied = ApplyEditorThemePreset(preset->second.AsString());
                    if (!applied) return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Theme rejected; active pair retained");
                    const auto snapshot = arguments.find("snapshot_directory");
                    if (snapshot != arguments.end())
                    {
                        const Path directory(snapshot->second.AsString());
                        if (!directory.is_absolute() || !std::filesystem::is_directory(directory) ||
                            !SaveUIThemeToFile(directory / "UITheme.json") || !SaveEditorStyleToFile(directory / "EditorStyle.json"))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Snapshot directory must exist and be writable");
                    }
                    const auto *popup = g_editor_ui_theme.FindButtonStyle("Popup");
                    const auto *font = UI::TextRenderer::GetDefaultFont();
                    const auto *emphasis_font = UI::TextRenderer::GetFont(UI::EUIFontRole::kEmphasis);
                    auto *monospace_font = UI::TextRenderer::GetFont(UI::EUIFontRole::kMonospace);
                    AutomationObject state{
                        {"preset", AutomationValue(config._theme_preset)},
                        {"font_mode", AutomationValue(g_editor_style._ui_font_mode)},
                        {"font_hinting", AutomationValue(g_editor_style._ui_font_hinting)},
                        {"font_ttf_uri", AutomationValue(g_editor_style._ui_font_ttf)},
                        {"emphasis_font_ttf_uri", AutomationValue(g_editor_style._ui_emphasis_font_ttf)},
                        {"monospace_font_ttf_uri", AutomationValue(g_editor_style._ui_monospace_font_ttf)},
                        {"dynamic_fonts", AutomationValue(font != nullptr && font->_raster_face != nullptr)},
                        {"font_atlas_uri", AutomationValue(font && !font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(font->_pages[0]._file)) : String{})},
                        {"emphasis_font_atlas_uri", AutomationValue(emphasis_font && !emphasis_font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(emphasis_font->_pages[0]._file)) : String{})},
                        {"monospace_font_atlas_uri", AutomationValue(monospace_font && !monospace_font->_pages.empty() ?
                            ResourceMgr::GetAssetUri(Path(monospace_font->_pages[0]._file)) : String{})},
                        {"monospace_narrow_advance", AutomationValue(monospace_font ?
                            (double)monospace_font->GetChar('1')._xadvance : 0.0)},
                        {"monospace_wide_advance", AutomationValue(monospace_font ?
                            (double)monospace_font->GetChar('W')._xadvance : 0.0)},
                        {"monospace_narrow_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize(
                            "111111", 12.0f, monospace_font).x)},
                        {"monospace_wide_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize(
                            "WWWWWW", 12.0f, monospace_font).x)},
                        {"font_sample_width", AutomationValue((double)UI::TextRenderer::CalculateTextSize("Workspace", 12.0f).x)},
                        {"ui_path", AutomationValue(config._theme_ui_path)},
                        {"style_path", AutomationValue(config._theme_style_path)},
                        {"revision", AutomationValue(g_editor_ui_theme.Revision())},
                        {"primary", AutomationValue(g_editor_ui_theme.FindButtonStyle("Primary") != nullptr)},
                        {"popup_button", AutomationValue(popup != nullptr)},
                        {"popup_input", AutomationValue(g_editor_ui_theme.FindInputStyle("Popup") != nullptr)},
                        {"popup_border", AutomationValue(g_editor_ui_theme.FindBorderStyle("Popup") != nullptr)},
                        {"dropdown_popup", AutomationValue(g_editor_ui_theme.FindListViewStyle("DropdownPopup") != nullptr)},
                        {"popup_blur", AutomationValue(popup && popup->_normal._background._type == UI::EUIBrushType::kBackdropBlur)},
                        {"button_min_width", AutomationValue(g_editor_ui_theme._button_style._min_size.x)},
                        {"toolbar_height", AutomationValue(g_editor_style._toolbar_height)}
                    };
                    return AutomationResult::Ok(AutomationValue(std::move(state)));
                });

            {
                AutomationMethodDesc desc;
                desc._name = "editor.play_mode";
                desc._description = "Enter, stop or toggle Editor Play mode for interactive runs; returns the resulting mode.";
                desc._permission = EAutomationPermission::kSafeWrite;
                AutomationParamDesc &action = desc._input_schema.AddParam(
                    "action", "play, stop or toggle.", EAutomationValueType::kEnum);
                action._enum_values = {"play", "stop", "toggle"};
                registry.Register("editor.play_mode", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto action_it = arguments.find("action");
                        const String action = action_it != arguments.end() && action_it->second.IsString()
                                                  ? action_it->second.AsString()
                                                  : String("toggle");
                        SceneManagement::SceneMgr &scene_manager = SceneManagement::SceneMgr::Get();
                        const bool was_playing = scene_manager.IsPlaying();
                        if (action == "play")
                        {
                            if (!was_playing)
                                scene_manager.EnterPlayMode();
                        }
                        else if (action == "stop")
                        {
                            if (was_playing)
                                scene_manager.ExitPlayMode();
                        }
                        else if (action == "toggle")
                        {
                            if (was_playing)
                                scene_manager.ExitPlayMode();
                            else
                                scene_manager.EnterPlayMode();
                        }
                        else
                        {
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "action must be play, stop or toggle");
                        }
                        AutomationObject result;
                        result.emplace("play_mode", AutomationValue(scene_manager.IsPlaying()));
                        result.emplace("editor_mode", AutomationValue(scene_manager.IsPlaying() ? "play" : "edit"));
                        result.emplace("scene_guid", AutomationValue(
                            scene_manager.ActiveScene() != nullptr
                                ? scene_manager.ActiveScene()->AssetGuid().ToString()
                                : String{}));
                        return AutomationResult::Ok(AutomationValue(std::move(result)));
                    });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "editor.observe";
                desc._description =
                    "Bounded structured observation of editor mode, scene revisions, selection, entity summaries, "
                    "recent warning/error logs and the last completed view capture id.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("since_revision", "Only include entity summaries when the scene edit revision differs.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("since_log_id", "Only include warning/error logs newer than this sequence id.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("max_entities", "Maximum entity summaries (1 to 128, default 32).",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("max_logs", "Maximum warning/error logs (0 to 50, default 8).",
                                            EAutomationValueType::kInteger);
                registry.Register("editor.observe", std::move(desc),
                    [view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto arg_int = [&arguments](const char *key, i64 fallback) -> i64
                        {
                            const auto it = arguments.find(key);
                            return it != arguments.end() && it->second.IsInt() ? it->second.AsInt() : fallback;
                        };
                        const i64 since_revision = arg_int("since_revision", -1);
                        const i64 since_log_id = arg_int("since_log_id", -1);
                        const u32 max_entities = static_cast<u32>(std::clamp<i64>(arg_int("max_entities", 32), 1, 128));
                        const u32 max_logs = static_cast<u32>(std::clamp<i64>(arg_int("max_logs", 8), 0, 50));

                        AutomationObject result;
                        const char *mode = Application::Get()._is_playing_mode ? "play" :
                            (Application::Get()._is_simulate_mode ? "simulate" : "edit");
                        result.emplace("editor_mode", AutomationValue(mode));
                        result.emplace("project_path", AutomationValue(ProjectManager::Get().HasOpenedProject()
                            ? ToChar(ProjectManager::Get().CurrentProject().RootDirectory()) : String{}));

                        SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        AutomationObject scene_info;
                        const bool scene_changed = scene != nullptr &&
                            (since_revision < 0 || scene->EditRevision() != static_cast<u64>(since_revision));
                        if (scene != nullptr)
                        {
                            scene_info.emplace("guid", AutomationValue(scene->AssetGuid().ToString()));
                            scene_info.emplace("name", AutomationValue(scene->Name()));
                            scene_info.emplace("structure_revision", AutomationValue(scene->StructureRevision()));
                            scene_info.emplace("edit_revision", AutomationValue(scene->EditRevision()));
                            scene_info.emplace("entity_count", AutomationValue(scene->EntityNum()));
                        }
                        result.emplace("scene", AutomationValue(std::move(scene_info)));
                        result.emplace("scene_changed", AutomationValue(scene_changed));

                        AutomationArray selection;
                        for (const ECS::Entity entity : Selection::SelectedEntities())
                        {
                            if (selection.size() >= 64u)
                                break;
                            const Guid *guid = scene != nullptr ? scene->FindEntityGuid(entity) : nullptr;
                            if (guid != nullptr)
                                selection.emplace_back(AutomationValue(guid->ToString()));
                        }
                        result.emplace("selection", AutomationValue(std::move(selection)));

                        AutomationArray entities;
                        u32 total_entities = 0u;
                        if (scene != nullptr && scene_changed)
                        {
                            for (const ECS::Entity entity : scene->EntityView())
                            {
                                if (entity == scene->SceneRoot())
                                    continue;
                                ++total_entities;
                                if (entities.size() >= max_entities)
                                    continue;
                                const Guid *guid = scene->FindEntityGuid(entity);
                                if (guid == nullptr)
                                    continue;
                                const ECS::TagComponent *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                                AutomationObject entry;
                                entry.emplace("guid", AutomationValue(guid->ToString()));
                                entry.emplace("name", AutomationValue(tag != nullptr ? tag->_name : String{}));
                                entry.emplace("enabled", AutomationValue(scene->IsEntityEnabled(entity)));
                                if (const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
                                    hierarchy != nullptr)
                                {
                                    const Guid *parent_guid = scene->FindEntityGuid(hierarchy->_parent);
                                    entry.emplace("parent_guid", AutomationValue(parent_guid != nullptr
                                        ? parent_guid->ToString() : String{}));
                                }
                                AutomationArray components;
                                for (const ECS::ComponentTypeId type : scene->GetRegister().GetEntityComponentTypes(entity))
                                    components.emplace_back(AutomationValue(ComponentStableTypeName(type)));
                                entry.emplace("components", AutomationValue(std::move(components)));
                                entities.emplace_back(AutomationValue(std::move(entry)));
                            }
                        }
                        result.emplace("entities", AutomationValue(std::move(entities)));
                        result.emplace("entities_truncated", AutomationValue(total_entities > max_entities));

                        AutomationArray logs;
                        u64 log_revision = 0u;
                        if (EditorLogService *log_service = EditorApp::GetEditor() != nullptr
                            ? EditorApp::GetEditor()->GetLogService() : nullptr)
                        {
                            log_service->DrainPending(128u, std::chrono::microseconds(1000));
                            log_revision = log_service->Revision();
                            Vector<EditorLogRecord> records;
                            log_service->GetSnapshot(records);
                            for (auto it = records.rbegin(); it != records.rend() && logs.size() < max_logs; ++it)
                            {
                                if (it->_level < ELogLevel::kWarning)
                                    continue;
                                if (since_log_id >= 0 && it->_sequence <= static_cast<u64>(since_log_id))
                                    continue;
                                AutomationObject entry;
                                entry.emplace("id", AutomationValue(it->_sequence));
                                entry.emplace("level", AutomationValue(it->_level == ELogLevel::kError ? "error" : "warning"));
                                entry.emplace("message", AutomationValue(it->_message));
                                entry.emplace("file", AutomationValue(String(it->_file)));
                                entry.emplace("line", AutomationValue(it->_line));
                                entry.emplace("timestamp_ms", AutomationValue(static_cast<i64>(
                                    std::chrono::duration_cast<std::chrono::milliseconds>(
                                        it->_timestamp.time_since_epoch()).count())));
                                logs.emplace_back(AutomationValue(std::move(entry)));
                            }
                        }
                        std::reverse(logs.begin(), logs.end());
                        result.emplace("logs", AutomationValue(std::move(logs)));
                        result.emplace("log_revision", AutomationValue(log_revision));
                        result.emplace("last_capture_id", AutomationValue(
                            view_capture != nullptr ? view_capture->LastCompletedCaptureId() : 0u));
                        return AutomationResult::Ok(AutomationValue(std::move(result)));
                    });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "plugin.list";
                desc._description = "List discovered and loaded Editor/runtime plugins.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("plugin.list", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        if (manager == nullptr)
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "PluginManager unavailable");
                        AutomationArray discovered;
                        for (const PluginManifest &manifest : manager->DiscoveredPlugins())
                        {
                            discovered.emplace_back(AutomationValue(AutomationObject{
                                {"id", AutomationValue(manifest._id)},
                                {"name", AutomationValue(manifest._name)},
                                {"version", AutomationValue(manifest._version)},
                                {"autoload", AutomationValue(manifest._autoload)},
                                {"loaded", AutomationValue(manager->IsLoaded(manifest._id))}}));
                        }
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugins", AutomationValue(std::move(discovered))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "plugin.load";
                desc._description = "Load a discovered plugin by id (destructive: executes plugin code in-process).";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("plugin_id", "Manifest plugin id.", EAutomationValueType::kString, true);
                registry.Register("plugin.load", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        const auto id_it = arguments.find("plugin_id");
                        if (manager == nullptr || id_it == arguments.end() || !id_it->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "plugin_id and PluginManager are required");
                        const String plugin_id = id_it->second.AsString();
                        if (!manager->LoadPlugin(plugin_id))
                            return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                                          std::format("plugin '{}' did not load", plugin_id));
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugin_id", AutomationValue(plugin_id)},
                            {"loaded", AutomationValue(manager->IsLoaded(plugin_id))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "plugin.unload";
                desc._description = "Unload a loaded plugin by id; registered methods and UI owners must be released first.";
                desc._permission = EAutomationPermission::kDestructiveWrite;
                desc._input_schema.AddParam("plugin_id", "Manifest plugin id.", EAutomationValueType::kString, true);
                registry.Register("plugin.unload", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        EditorApp *editor = EditorApp::GetEditor();
                        PluginManager *manager = editor != nullptr ? editor->GetPluginManager() : nullptr;
                        const auto id_it = arguments.find("plugin_id");
                        if (manager == nullptr || id_it == arguments.end() || !id_it->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "plugin_id and PluginManager are required");
                        const String plugin_id = id_it->second.AsString();
                        if (!manager->UnloadPlugin(plugin_id))
                            return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                                          std::format("plugin '{}' did not unload", plugin_id));
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"plugin_id", AutomationValue(plugin_id)},
                            {"loaded", AutomationValue(manager->IsLoaded(plugin_id))},
                            {"loaded_count", AutomationValue(manager->LoadedPluginCount())}}));
                    });
            }

            {
                AutomationMethodDesc desc;
                desc._name = "memory.stats";
                desc._description = "Read bounded O(1) engine memory telemetry across process, allocator, DXGI, pools, CPU assets, and GPU summary with freshness and availability.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("include_gpu", "Include GPU DXGI/pool/registry telemetry (default true).", EAutomationValueType::kBool, false);
                registry.Register("memory.stats", std::move(desc), HandleMemoryStatsRequest);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "memory.status";
                desc._description = "Read bounded O(1) engine memory status summary (alias of memory.stats with freshness, scope, and availability).";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("include_gpu", "Include GPU DXGI/pool/registry telemetry (default true).", EAutomationValueType::kBool, false);
                registry.Register("memory.status", std::move(desc), HandleMemoryStatsRequest);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "memory.snapshot";
                desc._description = "Capture a bounded read-only engine memory snapshot with typed ObjectId summaries and return snapshot_id for consistent inventory pagination.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("include_gpu", "Include GPU DXGI/pool/registry telemetry and inventory (default true).", EAutomationValueType::kBool, false);
                desc._input_schema.AddParam("ttl_sec", "Snapshot cache TTL in seconds [1, 600] (default 120).", EAutomationValueType::kFloat, false)
                    .SetRange(1.0, 600.0);
                registry.Register("memory.snapshot", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        bool include_gpu = true;
                        f64 ttl_sec = kMemoryTelemetrySnapshotDefaultTtlSec;
                        if (auto it = arguments.find("include_gpu"); it != arguments.end() && it->second.IsBool())
                            include_gpu = it->second.AsBool();
                        if (auto it = arguments.find("ttl_sec"); it != arguments.end())
                            ttl_sec = it->second.AsFloat(kMemoryTelemetrySnapshotDefaultTtlSec);

                        const auto &svc = MemoryDebugService::Get();
                        const EngineTelemetrySnapshotRecord record = svc.CreateTelemetrySnapshot(include_gpu, ttl_sec);
                        AutomationObject out = BuildMemoryStatsPayload(record._inventory._stats, include_gpu);
                        out.emplace("snapshot_id", AutomationValue(record._snapshot_id));
                        out.emplace("session_id", AutomationValue(record._inventory._session_id));
                        out.emplace("object_coverage", AutomationValue(BuildObjectMemoryCoverageObject(record._inventory._object_coverage)));
                        out.emplace("sequence", AutomationValue(record._sequence));
                        out.emplace("ttl_sec", AutomationValue(record._ttl_sec));
                        out.emplace("expires_in_sec", AutomationValue(record._expires_in_sec));
                        out.emplace("cache_count", AutomationValue(svc.TelemetrySnapshotCacheCount()));
                        out.emplace("cache_capacity", AutomationValue(kMemoryTelemetrySnapshotCacheCapacity));
                        out.emplace("sampling_interval", AutomationValue(AutomationObject{
                            {"start_frame", AutomationValue(record._start_frame)},
                            {"end_frame", AutomationValue(record._end_frame)},
                            {"start_time_sec", AutomationValue(record._start_time_sec)},
                            {"end_time_sec", AutomationValue(record._end_time_sec)}}));
                        out.emplace("inventory_counts", AutomationValue(AutomationObject{
                            {"gpu_resources", AutomationValue(static_cast<u64>(record._inventory._gpu_resources.size()))},
                            {"objects", AutomationValue(static_cast<u64>(record._inventory._objects.size()))},
                            {"object_count", AutomationValue(record._inventory._object_coverage._object_count)},
                            {"objects_truncated", AutomationValue(record._inventory._object_coverage._truncated_object_count)},
                            {"pools", AutomationValue(static_cast<u64>(record._inventory._stats._pools.size()))},
                            {"cpu_assets", AutomationValue(record._inventory._stats._cpu_assets._asset_count)}}));
                        return AutomationResult::Ok(AutomationValue(std::move(out)));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "memory.inventory";
                desc._description = "Read bounded, snapshot-consistent GPU, pool, CPU asset or four-domain ObjectId inventory filtered by domain/owner/type, or export JSON into the controlled diagnostic artifact directory.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("snapshot_id", "Snapshot ID returned by memory.snapshot or page 0 of memory.inventory (required when offset > 0).", EAutomationValueType::kString, false);
                auto &domain_param = desc._input_schema.AddParam("domain", "Inventory domain filter: all, gpu_resource, pool, cpu_asset, or object_memory (default gpu_resource).", EAutomationValueType::kString, false);
                domain_param._enum_values = {"all", "gpu_resource", "pool", "cpu_asset", "object_memory"};
                desc._input_schema.AddParam("owner", "Optional case-insensitive owner substring filter (resource owner_tag, pool name, or ObjectId/name/type).", EAutomationValueType::kString, false);
                desc._input_schema.AddParam("type", "Optional case-insensitive resource kind, pool domain, or object type filter.", EAutomationValueType::kString, false);
                desc._input_schema.AddParam("max_entries", "Finite page limit ([1, 1024] inline, [1, 8192] for controlled file export; default 256).", EAutomationValueType::kInteger, false)
                    .SetRange(1.0, static_cast<f64>(kMemoryInventoryMaxExportLimit));
                desc._input_schema.AddParam("offset", "Pagination offset (default 0; requires snapshot_id when > 0).", EAutomationValueType::kInteger, false)
                    .SetRange(0.0, 1000000.0);
                desc._input_schema.AddParam("include_retiring", "Include fence-retiring GPU resource rows (default true); object_memory always reports retiring bytes separately.", EAutomationValueType::kBool, false);
                desc._input_schema.AddParam("output_path", "Optional .json path restricted inside the controlled MemoryDiagnostics artifact directory (no traversal or overwrite).", EAutomationValueType::kString, false);
                registry.Register("memory.inventory", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        String snapshot_id;
                        String domain = "gpu_resource";
                        String owner_filter;
                        String type_filter;
                        u32 max_entries = kMemoryInventoryDefaultLimit;
                        u32 offset = 0u;
                        bool include_retiring = true;
                        String output_path;

                        if (auto it = arguments.find("snapshot_id"); it != arguments.end() && it->second.IsString())
                            snapshot_id = it->second.AsString();
                        if (auto it = arguments.find("domain"); it != arguments.end() && it->second.IsString())
                            domain = it->second.AsString();
                        if (auto it = arguments.find("owner"); it != arguments.end() && it->second.IsString())
                            owner_filter = it->second.AsString();
                        if (auto it = arguments.find("type"); it != arguments.end() && it->second.IsString())
                            type_filter = it->second.AsString();
                        if (auto it = arguments.find("offset"); it != arguments.end() && it->second.IsInt())
                            offset = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                        if (auto it = arguments.find("include_retiring"); it != arguments.end() && it->second.IsBool())
                            include_retiring = it->second.AsBool();
                        if (auto it = arguments.find("output_path"); it != arguments.end() && it->second.IsString())
                            output_path = it->second.AsString();

                        const bool is_export = !output_path.empty();
                        if (auto it = arguments.find("max_entries"); it != arguments.end() && it->second.IsInt())
                        {
                            const i64 raw_limit = it->second.AsInt();
                            const u32 upper = is_export ? kMemoryInventoryMaxExportLimit : kMemoryInventoryMaxPageLimit;
                            if (raw_limit <= 0 || raw_limit > static_cast<i64>(upper))
                            {
                                return AutomationResult::Fail(
                                    AutomationErrors::kInvalidArgument,
                                    std::format("max_entries must be within [1, {}]", upper));
                            }
                            max_entries = static_cast<u32>(raw_limit);
                        }
                        else if (is_export)
                        {
                            max_entries = 4096u;
                        }

                        if (offset > 0u && snapshot_id.empty())
                        {
                            return AutomationResult::Fail(
                                AutomationErrors::kInvalidArgument,
                                "snapshot_id is required when offset > 0 to avoid cross-sample pagination drift");
                        }

                        std::filesystem::path artifact_root;
                        std::filesystem::path resolved_dest;
                        if (is_export)
                        {
                            String path_error;
                            if (!ResolveControlledMemoryArtifactPath(output_path, artifact_root, resolved_dest, path_error))
                                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, std::move(path_error));
                        }

                        const auto &svc = MemoryDebugService::Get();
                        EngineTelemetrySnapshotRecord record;
                        if (!snapshot_id.empty())
                        {
                            String err_code;
                            String err_msg;
                            if (!svc.QueryTelemetrySnapshot(snapshot_id, record, err_code, err_msg))
                            {
                                const char *mapped_code = err_code == "snapshot_expired"
                                    ? AutomationErrors::kTimeout
                                    : AutomationErrors::kCaptureNotFound;
                                AutomationError err = AutomationError::Make(mapped_code, std::move(err_msg));
                                err._details.emplace("snapshot_id", AutomationValue(snapshot_id));
                                err._details.emplace("reason", AutomationValue(err_code));
                                return AutomationResult::Fail(std::move(err));
                            }
                        }
                        else
                        {
                            record = svc.CreateTelemetrySnapshot(true);
                        }

                        const String owner_lower = ToLowerAscii(owner_filter);
                        const String type_lower = ToLowerAscii(type_filter);

                        Vector<const GpuResourceInventoryEntry *> filtered_gpu;
                        if (domain == "gpu_resource" || domain == "all")
                        {
                            filtered_gpu.reserve(record._inventory._gpu_resources.size());
                            for (const auto &e : record._inventory._gpu_resources)
                            {
                                if (!include_retiring && e._state == EGpuResourceLifecycleState::kRetiring)
                                    continue;
                                if (!owner_lower.empty() && !ContainsCaseInsensitive(e._owner_tag, owner_lower) &&
                                    !ContainsCaseInsensitive(e._name, owner_lower))
                                    continue;
                                if (!type_lower.empty() && ToLowerAscii(GpuInventoryKindToCString(e._kind)) != type_lower)
                                    continue;
                                filtered_gpu.push_back(&e);
                            }
                        }

                        Vector<const ObjectMemorySnapshot *> filtered_objects;
                        if (domain == "object_memory")
                        {
                            filtered_objects.reserve(record._inventory._objects.size());
                            for (const auto &object : record._inventory._objects)
                            {
                                if (!owner_lower.empty())
                                {
                                    const String object_id = std::to_string(object._object_id);
                                    const bool owner_match = ContainsCaseInsensitive(object._name, owner_lower) ||
                                        ContainsCaseInsensitive(object._type, owner_lower) ||
                                        ContainsCaseInsensitive(object_id, owner_lower) ||
                                        (object._asset_guid && ContainsCaseInsensitive(*object._asset_guid, owner_lower));
                                    if (!owner_match) continue;
                                }
                                if (!type_lower.empty() && ToLowerAscii(object._type) != type_lower) continue;
                                filtered_objects.push_back(&object);
                            }
                        }

                        Vector<const MemoryPoolStats *> filtered_pools;
                        if (domain == "pool" || domain == "all")
                        {
                            filtered_pools.reserve(record._inventory._stats._pools.size());
                            for (const auto &p : record._inventory._stats._pools)
                            {
                                if (!owner_lower.empty() && !ContainsCaseInsensitive(p._name, owner_lower) &&
                                    !ContainsCaseInsensitive(p._backing_group, owner_lower))
                                    continue;
                                if (!type_lower.empty() && ToLowerAscii(MemoryPoolDomainToCString(p._domain)) != type_lower)
                                    continue;
                                filtered_pools.push_back(&p);
                            }
                        }

                        AutomationArray gpu_entries;
                        AutomationArray pool_entries;
                        AutomationArray object_entries;
                        u64 total_matching = 0u;
                        u64 returned_count = 0u;
                        bool has_more = false;
                        u64 next_offset = 0u;

                        if (domain == "gpu_resource" || domain == "all")
                        {
                            const u64 gpu_total = static_cast<u64>(filtered_gpu.size());
                            const u64 start = std::min<u64>(offset, gpu_total);
                            const u64 end = std::min<u64>(start + max_entries, gpu_total);
                            gpu_entries.reserve(static_cast<size_t>(end - start));
                            for (u64 i = start; i < end; ++i)
                                gpu_entries.emplace_back(AutomationValue(BuildGpuResourceObject(*filtered_gpu[i])));
                            if (domain == "gpu_resource")
                            {
                                total_matching = gpu_total;
                                returned_count = end - start;
                                has_more = end < gpu_total;
                                next_offset = end;
                            }
                        }
                        if (domain == "pool" || domain == "all")
                        {
                            const u64 pool_total = static_cast<u64>(filtered_pools.size());
                            const u64 start = domain == "pool" ? std::min<u64>(offset, pool_total) : 0u;
                            const u64 end = domain == "pool" ? std::min<u64>(start + max_entries, pool_total) : pool_total;
                            pool_entries.reserve(static_cast<size_t>(end - start));
                            for (u64 i = start; i < end; ++i)
                                pool_entries.emplace_back(AutomationValue(BuildPoolObject(*filtered_pools[i])));
                            if (domain == "pool")
                            {
                                total_matching = pool_total;
                                returned_count = end - start;
                                has_more = end < pool_total;
                                next_offset = end;
                            }
                        }
                        if (domain == "all")
                        {
                            total_matching = static_cast<u64>(filtered_gpu.size());
                            returned_count = static_cast<u64>(gpu_entries.size());
                            has_more = (offset + returned_count) < total_matching;
                            next_offset = offset + returned_count;
                        }
                        else if (domain == "cpu_asset")
                        {
                            total_matching = record._inventory._stats._cpu_assets._available ? 1u : 0u;
                            returned_count = offset == 0u ? total_matching : 0u;
                            has_more = false;
                            next_offset = returned_count;
                        }
                        else if (domain == "object_memory")
                        {
                            const u64 object_total = static_cast<u64>(filtered_objects.size());
                            const u64 start = std::min<u64>(offset, object_total);
                            const u64 end = std::min<u64>(start + max_entries, object_total);
                            object_entries.reserve(static_cast<size_t>(end - start));
                            for (u64 index = start; index < end; ++index)
                                object_entries.emplace_back(AutomationValue(BuildObjectMemoryRow(*filtered_objects[index])));
                            total_matching = object_total;
                            returned_count = end - start;
                            has_more = end < object_total;
                            next_offset = end;
                        }

                        const auto &gs = record._inventory._stats._gpu_summary;
                        AutomationObject summary{
                            {"available", AutomationValue(gs._available)},
                            {"alive_count", AutomationValue(gs._alive_count)},
                            {"retiring_count", AutomationValue(gs._retiring_count)},
                            {"pending_add_count", AutomationValue(gs._pending_add_count)},
                            {"total_count", AutomationValue(gs._total_count)},
                            {"returned_count", AutomationValue(static_cast<u64>(gpu_entries.size()))},
                            {"total_logical_bytes", AutomationValue(gs._total_logical_bytes)},
                            {"unique_native_backing_bytes", AutomationValue(gs._unique_native_backing_bytes)},
                            {"placed_allocation_bytes", AutomationValue(gs._placed_allocation_bytes)},
                            {"backing_scope", AutomationValue("complete managed ledger plus inventory-observed unmanaged backings; not residency")},
                            {"truncated", AutomationValue(has_more || gs._truncated)}};

                        AutomationObject pagination{
                            {"snapshot_id", AutomationValue(record._snapshot_id)},
                            {"expires_in_sec", AutomationValue(record._expires_in_sec)},
                            {"session_id", AutomationValue(record._inventory._session_id)},
                            {"object_coverage", AutomationValue(BuildObjectMemoryCoverageObject(record._inventory._object_coverage))},
                            {"domain", AutomationValue(domain)},
                            {"offset", AutomationValue(offset)},
                            {"max_entries", AutomationValue(max_entries)},
                            {"total_matching_count", AutomationValue(total_matching)},
                            {"returned_count", AutomationValue(returned_count)},
                            {"has_more", AutomationValue(has_more)},
                            {"next_offset", has_more ? AutomationValue(next_offset) : AutomationValue(nullptr)}};

                        GpuMemorySnapshot gpu_memory = record._inventory._stats._gpu_memory;
                        if (domain == "object_memory")
                        {
                            gpu_memory._allocations.clear();
                            gpu_memory._heaps.clear();
                            gpu_memory._details_included = false;
                            gpu_memory._coverage_note += " Object memory projection returns bounded owner aggregates instead of raw allocation and heap ranges.";
                        }

                        AutomationObject payload{
                            {"snapshot_id", AutomationValue(record._snapshot_id)},
                            {"expires_in_sec", AutomationValue(record._expires_in_sec)},
                            {"frame", AutomationValue(record._inventory._stats._frame)},
                            {"time_sec", AutomationValue(record._inventory._stats._time_sec)},
                            {"build_config", AutomationValue(record._inventory._stats._build_config)},
                            {"domain", AutomationValue(domain)},
                            {"session_id", AutomationValue(record._inventory._session_id)},
                            {"object_coverage", AutomationValue(BuildObjectMemoryCoverageObject(record._inventory._object_coverage))},
                            {"gpu_memory", AutomationValue(BuildGpuMemoryObject(gpu_memory))},
                            {"summary", AutomationValue(summary)},
                            {"pagination", AutomationValue(pagination)},
                            {"gpu_resources", AutomationValue(std::move(gpu_entries))}};
                        if (domain == "pool" || domain == "all")
                            payload.emplace("pools", AutomationValue(std::move(pool_entries)));
                        if (domain == "cpu_asset" || domain == "all")
                        {
                            payload.emplace("cpu_assets", AutomationValue(BuildCpuAssetStats(record._inventory._stats._cpu_assets)));
                        }
                        if (domain == "object_memory")
                            payload.emplace("objects", AutomationValue(std::move(object_entries)));

                        if (is_export)
                        {
                            std::error_code ec;
                            if (resolved_dest.has_parent_path())
                                std::filesystem::create_directories(resolved_dest.parent_path(), ec);
                            std::ofstream file(resolved_dest, std::ios::binary | std::ios::trunc);
                            if (!file.is_open())
                                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Failed to open controlled memory inventory output_path");
                            const String serialized = AutomationJson::Write(AutomationValue(payload));
                            file.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
                            file.flush();
                            const bool write_ok = file.good();
                            file.close();
                            if (!write_ok)
                                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Failed while writing memory inventory JSON");
                            return AutomationResult::Ok(AutomationValue(AutomationObject{
                                {"exported", AutomationValue(true)},
                                {"snapshot_id", AutomationValue(record._snapshot_id)},
                                {"output_path", AutomationValue(resolved_dest.string())},
                                {"artifact_root", AutomationValue(artifact_root.string())},
                                {"session_id", AutomationValue(record._inventory._session_id)},
                                {"object_coverage", AutomationValue(BuildObjectMemoryCoverageObject(record._inventory._object_coverage))},
                                {"pagination", AutomationValue(std::move(pagination))},
                                {"summary", AutomationValue(std::move(summary))}}));
                        }
                        return AutomationResult::Ok(AutomationValue(std::move(payload)));
                    });
            }

#ifdef _DEBUG
            RegisterThemePreview(registry);
#endif
        }
    }// namespace Editor
}// namespace Ailu
