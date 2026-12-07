#include "Framework/Common/Application.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/Buffer.h"
#include "Render/FrameAllocator.h"
#include "Render/FrameResource.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "RHI/Types/Format.h"
#include "Scene/Scene.h"
#include "CpuPayloadRenderCases.h"
#include "CpuPayloadAnimationCases.h"
#include "CpuPayloadDocumentCases.h"

#include <map>
#include <chrono>
#include <array>
#include <algorithm>
#include <limits>
#include <type_traits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <d3dcommon.h>
#include <set>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    u32 g_checks = 0u;
    u32 g_failures = 0u;

    void Check(bool condition, const char *message)
    {
        ++g_checks;
        if (condition)
            return;
        ++g_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    String JsonEscape(StringView s)
    {
        String out;
        out.reserve(s.size() + 8u);
        for (char c : s)
        {
            switch (c)
            {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
            }
        }
        return out;
    }

    String OptU64ToJson(const std::optional<u64> &val, const String &reason)
    {
        if (val.has_value())
            return std::format("{{\"available\": true, \"value\": {}, \"reason\": null}}", *val);
        return std::format("{{\"available\": false, \"value\": null, \"reason\": \"{}\"}}", JsonEscape(reason));
    }

    u64 ExpectedTextureLogicalBytes(const RHI::TextureDesc &desc)
    {
        u64 per_layer = 0u;
        for (u32 mip = 0u; mip < desc._mip_levels; ++mip)
        {
            const u32 mw = std::max<u32>(1u, desc._extent._width >> mip);
            const u32 mh = std::max<u32>(1u, desc._extent._height >> mip);
            const u32 md = desc._dimension == RHI::ETextureDimension::k3D ? std::max<u32>(1u, desc._extent._depth >> mip) : 1u;
            RHI::FormatFootprint fp{};
            if (RHI::CalculateFormatFootprint(desc._format, mw, mh, md, fp) != RHI::EFormatStatus::kSuccess)
                return 0u;
            per_layer += fp._total_bytes;
        }
        return per_layer * std::max<u64>(1u, desc._array_layers) * std::max<u64>(1u, desc._sample_count);
    }

    CpuAssetPayloadTypeStats FindPayloadType(const CpuAssetPayloadStats &stats, const String &name)
    {
        const auto it = std::find_if(stats._types.begin(), stats._types.end(), [&](const auto &row) { return row._type == name; });
        return it == stats._types.end() ? CpuAssetPayloadTypeStats{} : *it;
    }

    std::map<String, Guid> s_payload_fixture_ids;

    void RegisterPayloadFixture(ResourceMgr &resources, const String &uri, Ref<Object> object)
    {
        const Guid guid = Guid::Generate();
        AssetCommitEntry candidate;
        candidate._guid = guid;
        candidate._object = std::move(object);
        auto result = resources.GetMutableAssetRegistry().CommitGroup(guid, {std::move(candidate)}, {}, EAssetUpdateReason::kInitialLoad);
        Check(result._success, "Payload fixture publishes solely into Registry current ownership");
        s_payload_fixture_ids.emplace(uri, guid);
    }

    void UnregisterPayloadFixture(ResourceMgr &resources, const String &uri)
    {
        const auto asset = s_payload_fixture_ids.find(uri);
        Check(asset != s_payload_fixture_ids.end(), "Payload fixture identity remains available until cleanup");
        resources.GetMutableAssetRegistry().Unregister(asset->second);
        s_payload_fixture_ids.erase(asset);
    }

    class PayloadFixtureAsset final : public Object, public ICpuPayloadProvider
    {
    public:
        CpuPayloadUsage GetCpuPayloadUsage() const override
        {
            auto usage = CpuPayloadUsage::Known("New provider fixture, no ResourceMgr type-specific registration");
            usage.AddBytes(17u, 31u);
            return usage;
        }
    };

    void CheckUnifiedPayload(MemoryDebugService &service)
    {
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Shader>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, ComputeShader>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Material>);
        auto zero = CpuPayloadUsage::Known("fixture");
        zero.AddBytes(0u, 0u);
        Check(zero._available && zero._used_bytes == 0u && zero._capacity_bytes == 0u, "Known zero is available");
        auto overflow = CpuPayloadUsage::Known("fixture");
        overflow.AddBytes(std::numeric_limits<u64>::max(), std::numeric_limits<u64>::max());
        overflow.AddBytes(1u, 1u);
        Check(!overflow._available, "Payload addition rejects overflow");
        auto unknown = CpuPayloadUsage::Known("fixture");
        unknown.AddUsage(CpuPayloadUsage::Unavailable("custom data unavailable"));
        Check(!unknown._available, "Nested unavailable payload preserves unknown state");
        auto empty_material = MakeRef<Material>();
        const auto empty_usage = empty_material->GetCpuPayloadUsage();
        Check(empty_usage._available && empty_usage._used_bytes == 0u, "Empty Material has known zero parameter payload");
        auto compute = MakeRef<ComputeShader>();
        const u64 compute_bytes = 2u * ComputeShader::kCBufferSize;
        Check(compute->GetCpuPayloadUsage()._used_bytes == compute_bytes, "Compute CPU constant arrays are counted");
        auto compiled_compute = ResourceMgr::Get().LoadSnapshot<ComputeShader>("Shaders/hlsl/Compute/blur.alasset");
        Check(compiled_compute != nullptr && compiled_compute->GetCpuPayloadUsage()._used_bytes > compute_bytes,
              "DX12 Compute payload includes compiled bytecode and root-signature bytes");
        auto material = Material::CreateStandard("TelemetryMaterialPayload");
        auto *shader = material->GetShader();
        Check(shader != nullptr && shader->PassCount() > 0, "Standard material fixture has a loaded Shader");
        if (shader == nullptr || shader->PassCount() == 0) return;
        u64 block_bytes = 0u;
        for (u16 pass = 0u; pass < shader->PassCount(); ++pass) block_bytes += material->GetPropertyBlock(pass)->_size;
        const auto material_payload = material->GetCpuPayloadUsage();
        Check(block_bytes >= 256u * shader->PassCount() && material_payload._used_bytes > block_bytes &&
              material_payload._capacity_bytes >= material_payload._used_bytes, "Material counts aligned blocks and independent cached values");
        auto instance = material->CreateInstance();
        Check(instance->GetShader() == shader && instance->GetCpuPayloadUsage()._used_bytes == material_payload._used_bytes,
              "Material instance owns its parameter payload while sharing Shader");
        u64 bytecode_bytes = 0u;
        std::set<ID3DBlob *> blobs;
        for (u16 pass = 0u; pass < shader->PassCount(); ++pass)
            for (const auto &[variant_hash, variant] : shader->GetPassInfo(pass)._variants)
            {
                if (shader->GetVariantState(pass, variant_hash) != EShaderVariantState::kReady) continue;
                for (auto stage : {EShaderType::kVertex, EShaderType::kPixel, EShaderType::kGeometry})
                {
                    auto *blob = static_cast<ID3DBlob *>(shader->GetByteCode(stage, pass, variant_hash));
                    if (blob != nullptr && blobs.insert(blob).second) bytecode_bytes += blob->GetBufferSize();
                }
            }
        Check(bytecode_bytes > 0u && shader->GetCpuPayloadUsage()._used_bytes == bytecode_bytes,
              "Graphics payload matches unique retained stage bytecode");
        auto &resources = ResourceMgr::Get();
        const auto before = service.CaptureEngineStats(false)._cpu_assets;
        const String material_type = material->GetType()->FullName(), compute_type = compute->GetType()->FullName();
        const auto before_material = FindPayloadType(before, material_type), before_compute = FindPayloadType(before, compute_type);
        const String prefix = "engine://__telemetry_payload_test/";
        RegisterPayloadFixture(resources, prefix + "material", material);
        RegisterPayloadFixture(resources, prefix + "material_alias", material);
        RegisterPayloadFixture(resources, prefix + "instance", instance);
        RegisterPayloadFixture(resources, prefix + "empty", empty_material);
        RegisterPayloadFixture(resources, prefix + "compute", compute);
        RegisterPayloadFixture(resources, prefix + "shader_alias", shader->SharedFromThis());
        const auto after = service.CaptureEngineStats(false, kMemoryInventoryMaxExportLimit)._cpu_assets;
        const auto after_material = FindPayloadType(after, material_type), after_compute = FindPayloadType(after, compute_type);
        Check(after_material._object_count == before_material._object_count + 3u &&
              after_material._used_bytes == before_material._used_bytes + material_payload._used_bytes + instance->GetCpuPayloadUsage()._used_bytes,
              "Generic type summary deduplicates aliases and counts independent Material instances");
        Check(after_compute._object_count == before_compute._object_count + 1u && after_compute._used_bytes == before_compute._used_bytes + compute_bytes,
              "Generic Compute summary counts retained constants once");
        auto type_total = CpuPayloadUsage::Known("type totals");
        u64 object_count = 0u, measured_count = 0u, unavailable_count = 0u;
        for (const auto &type : after._types)
        {
            type_total.AddBytes(type._used_bytes, type._capacity_bytes);
            object_count += type._object_count;
            measured_count += type._measured_count;
            unavailable_count += type._unavailable_count;
        }
        Check(type_total._available && type_total._used_bytes == after._total_tracked_cpu_bytes &&
              type_total._capacity_bytes == after._total_tracked_cpu_capacity_bytes && object_count == after._object_count &&
              measured_count == after._measured_object_count && unavailable_count == after._unavailable_object_count,
              "Generic type counts and used/capacity sums exactly match engine payload totals");
        for (const auto &object : {std::static_pointer_cast<Object>(material), std::static_pointer_cast<Object>(empty_material),
                                   std::static_pointer_cast<Object>(compute), shader->SharedFromThis()})
        {
            const String identity = std::format("object:{}", object->ID());
            const auto row = std::find_if(after._objects.begin(), after._objects.end(), [&](const auto &entry) { return entry._identity == identity; });
            const auto expected = dynamic_cast<const ICpuPayloadProvider *>(object.get())->GetCpuPayloadUsage();
            Check(row != after._objects.end() && row->_object_id == object->ID() &&
                  row->_payload_bytes == expected._used_bytes && row->_capacity_bytes == expected._capacity_bytes &&
                  !row->_coverage_note.empty() && row->_unavailable_reason.empty(), "Object/Treemap rows expose used/capacity and coverage, including zero");
        }
        for (const auto *name : {"material", "material_alias", "instance", "empty", "compute", "shader_alias"})
            UnregisterPayloadFixture(resources, prefix + name);
        Check(FindPayloadType(service.CaptureEngineStats(false)._cpu_assets, material_type)._used_bytes == before_material._used_bytes,
              "Unregistered assets leave the generic statistics domain");

        const auto generic_before = service.CaptureEngineStats(false)._cpu_assets;
        auto extra = MakeRef<PayloadFixtureAsset>();
        auto unsupported = MakeRef<Object>();
        RegisterPayloadFixture(resources, prefix + "new_provider", extra);
        RegisterPayloadFixture(resources, prefix + "new_provider_alias", extra);
        RegisterPayloadFixture(resources, prefix + "unsupported", unsupported);
        const auto generic_after = service.CaptureEngineStats(false, kMemoryInventoryMaxExportLimit)._cpu_assets;
        Check(generic_after._object_count == generic_before._object_count + 2u &&
              generic_after._total_tracked_cpu_bytes == generic_before._total_tracked_cpu_bytes + 17u &&
              generic_after._total_tracked_cpu_capacity_bytes == generic_before._total_tracked_cpu_capacity_bytes + 31u &&
              generic_after._unavailable_object_count == generic_before._unavailable_object_count + 1u,
              "New provider types automatically join generic totals; unsupported objects are counted as unavailable");
        const String unknown_identity = std::format("object:{}", unsupported->ID());
        const auto unknown_row = std::find_if(generic_after._objects.begin(), generic_after._objects.end(),
            [&](const auto &row) { return row._identity == unknown_identity; });
        Check(unknown_row != generic_after._objects.end() && unknown_row->_object_id == unsupported->ID() &&
              !unknown_row->_payload_bytes && !unknown_row->_capacity_bytes &&
              !unknown_row->_unavailable_reason.empty(), "Unknown payload remains null with a reason instead of fictitious zero bytes");
        for (const auto *name : {"new_provider", "new_provider_alias", "unsupported"}) UnregisterPayloadFixture(resources, prefix + name);

        auto mesh = MakeRef<Mesh>("OwnerPayloadFixture");
        const std::array<Vector3f, 3> vertices{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
        mesh->SetVertices(vertices);
        RegisterPayloadFixture(resources, prefix + "mesh", mesh);
        RegisterPayloadFixture(resources, prefix + "mesh_alias", mesh);
        const auto mesh_capture = service.CaptureEngineStats(false, kMemoryInventoryMaxExportLimit)._cpu_assets;
        const auto mesh_rows = std::count_if(mesh_capture._objects.begin(), mesh_capture._objects.end(),
            [&](const auto &row) { return row._object_id == mesh->ID(); });
        const auto mesh_row = std::find_if(mesh_capture._objects.begin(), mesh_capture._objects.end(),
            [&](const auto &row) { return row._object_id == mesh->ID(); });
        const auto mesh_usage = mesh->GetCpuPayloadUsage();
        Check(mesh_rows == 1 && mesh_row->_payload_bytes == mesh_usage._used_bytes && mesh_row->_capacity_bytes == mesh_usage._capacity_bytes,
              "Mesh aliases join to one typed ObjectId payload row with independent used/capacity metrics");
        Check(std::none_of(mesh_capture._objects.begin(), mesh_capture._objects.end(),
                           [](const auto &row) { return row._identity == "resource_mgr:default_font"; }),
              "Native font stays with RenderDefaults and is not fabricated as a registered asset");
        UnregisterPayloadFixture(resources, prefix + "mesh");
        UnregisterPayloadFixture(resources, prefix + "mesh_alias");

        SkeletonMesh skeleton_mesh("PreviousVerticesOwnerFixture");
        skeleton_mesh.SetVertices(vertices);
        skeleton_mesh.BuildDerivedData();
        const auto before_previous = skeleton_mesh.GetCpuPayloadUsage();
        skeleton_mesh.Apply();
        Vector<AllocatorAllocationSnapshot> owner_allocations;
        Allocator::Get().CaptureActiveAllocations(owner_allocations);
        const auto previous = skeleton_mesh.GetPreviousVertices();
        const auto previous_allocation = std::find_if(owner_allocations.begin(), owner_allocations.end(),
            [&](const auto &entry) { return entry._address == reinterpret_cast<u64>(previous.data()); });
        Check(previous.size() == vertices.size() && previous_allocation != owner_allocations.end() &&
              previous_allocation->_owner_id == skeleton_mesh.ID(), "Retained previous vertices are allocated under SkeletonMesh ObjectId");
        const auto after_previous = skeleton_mesh.GetCpuPayloadUsage();
        Check(previous_allocation != owner_allocations.end() &&
              after_previous._used_bytes == before_previous._used_bytes + vertices.size() * sizeof(Vector3f) &&
              after_previous._capacity_bytes == before_previous._capacity_bytes + previous_allocation->_requested_size,
              "SkeletonMesh previous-vertex payload remains independent from allocator charge");
    }

    void WriteReportJson(const std::filesystem::path &path, const EngineMemoryStatsSnapshot &stats,
                         const EngineMemoryInventorySnapshot &inv, bool bounded_ok, bool buffer_ok, bool texture_ok,
                         bool pool_fence_ok)
    {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "{\n";
        out << "  \"build_config\": \"" << JsonEscape(stats._build_config) << "\",\n";
        out << "  \"frame\": " << stats._frame << ",\n";
        out << "  \"checks\": " << g_checks << ",\n";
        out << "  \"failures\": " << g_failures << ",\n";
        out << "  \"bounded_telemetry_ok\": " << (bounded_ok ? "true" : "false") << ",\n";
        out << "  \"buffer_generation_and_size_ok\": " << (buffer_ok ? "true" : "false") << ",\n";
        out << "  \"texture_mip_cube_size_ok\": " << (texture_ok ? "true" : "false") << ",\n";
        out << "  \"pool_fence_state_ok\": " << (pool_fence_ok ? "true" : "false") << ",\n";
        out << "  \"process\": {\n";
        out << "    \"working_set_bytes\": " << OptU64ToJson(stats._process._working_set_bytes, stats._process._unavailable_reason) << ",\n";
        out << "    \"private_usage_bytes\": " << OptU64ToJson(stats._process._private_usage_bytes, stats._process._unavailable_reason) << "\n";
        out << "  },\n";
        out << "  \"allocator\": {\n";
        out << "    \"available\": " << (stats._allocator._available ? "true" : "false") << ",\n";
        out << "    \"detailed_tracking_available\": " << (stats._allocator._detailed_tracking_available ? "true" : "false") << ",\n";
        out << "    \"detailed_unavailable_reason\": "
            << (stats._allocator._detailed_tracking_available ? "null"
                                                             : ("\"" + JsonEscape(stats._allocator._detailed_unavailable_reason) + "\""))
            << ",\n";
        out << "    \"requested_bytes\": " << OptU64ToJson(stats._allocator._requested_bytes, "Unavailable") << ",\n";
        out << "    \"reserved_bytes\": " << OptU64ToJson(stats._allocator._reserved_bytes, "Unavailable") << ",\n";
        out << "    \"saved_snapshot_count\": " << stats._allocator._saved_snapshot_count << ",\n";
        out << "    \"saved_snapshot_capacity\": " << stats._allocator._saved_snapshot_capacity << "\n";
        out << "  },\n";
        out << "  \"dxgi\": {\n";
        out << "    \"available\": " << (stats._dxgi._available ? "true" : "false") << ",\n";
        out << "    \"adapter_name\": \"" << JsonEscape(stats._dxgi._adapter_name) << "\",\n";
        out << "    \"local_budget_bytes\": " << stats._dxgi._local_budget_bytes << ",\n";
        out << "    \"local_current_usage_bytes\": " << stats._dxgi._local_current_usage_bytes << ",\n";
        out << "    \"non_local_current_usage_bytes\": " << stats._dxgi._non_local_current_usage_bytes << "\n";
        out << "  },\n";
        out << "  \"cpu_assets\": {\n";
        out << "    \"available\": " << (stats._cpu_assets._available ? "true" : "false") << ",\n";
        out << "    \"object_count\": " << stats._cpu_assets._object_count << ",\n";
        out << "    \"measured_object_count\": " << stats._cpu_assets._measured_object_count << ",\n";
        out << "    \"unavailable_object_count\": " << stats._cpu_assets._unavailable_object_count << ",\n";
        out << "    \"total_tracked_cpu_bytes\": " << stats._cpu_assets._total_tracked_cpu_bytes << ",\n";
        out << "    \"total_tracked_cpu_capacity_bytes\": " << stats._cpu_assets._total_tracked_cpu_capacity_bytes << ",\n";
        out << "    \"types\": [";
        bool first_type = true;
        for (const auto &type : stats._cpu_assets._types)
        {
            if (!first_type) out << ',';
            first_type = false;
            out << "{\"type\":\"" << JsonEscape(type._type) << "\",\"object_count\":" << type._object_count
                << ",\"measured_count\":" << type._measured_count << ",\"unavailable_count\":" << type._unavailable_count
                << ",\"used_bytes\":" << (type._measured_count != 0u ? std::to_string(type._used_bytes) : "null")
                << ",\"capacity_bytes\":" << (type._measured_count != 0u ? std::to_string(type._capacity_bytes) : "null") << '}';
        }
        out << "],\n";
        out << "    \"coverage_note\": \"" << JsonEscape(stats._cpu_assets._coverage_note) << "\"\n";
        out << "  },\n";
        out << "  \"gpu_summary\": {\n";
        out << "    \"alive_count\": " << inv._stats._gpu_summary._alive_count << ",\n";
        out << "    \"retiring_count\": " << inv._stats._gpu_summary._retiring_count << ",\n";
        out << "    \"total_logical_bytes\": " << inv._stats._gpu_summary._total_logical_bytes << ",\n";
        out << "    \"unique_native_backing_bytes\": " << inv._stats._gpu_summary._unique_native_backing_bytes << "\n";
        out << "  },\n";
        out << "  \"pools_count\": " << stats._pools.size() << ",\n";
        out << "  \"markers_count\": " << stats._recent_markers.size() << "\n";
        out << "}\n";
    }
}// namespace

int main(int argc, char **argv)
{
    namespace fs = std::filesystem;
    fs::path out_dir = fs::path(L"F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M4_20261125");
    fs::path engine_root;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--out")
            out_dir = fs::path(argv[i + 1]);
        else if (std::string_view(argv[i]) == "--engine-root")
            engine_root = fs::path(argv[i + 1]);
    }
    const auto run_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path run_root = out_dir / ("smoke-run-" + std::to_string(run_id));
    fs::create_directories(run_root);
    fs::current_path(run_root);
    Application::SetAppCachePath((run_root / L"Cache").wstring());

    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender);

    ApplicationInitContext context;
    context._runtime_engine_root = engine_root.wstring();
    context._require_project = false;
    context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    ApplicationDesc desc;
    desc._window_width = 320u;
    desc._window_height = 200u;
    desc._gameview_width = 320u;
    desc._gameview_height = 200u;

    {
        Application app;
        const int init_rc = app.Initialize(desc, context);
        Check(init_rc == 0, "Application::Initialize offscreen succeeded");
        if (init_rc != 0)
        {
            app.Finalize();
            LogMgr::Shutdown();
            return 1;
        }

        auto &mem_svc = MemoryDebugService::Get();
        CheckUnifiedPayload(mem_svc);
        CpuPayloadTests::CheckRenderPayload(Check);
        CpuPayloadTests::CheckAnimationPayload(Check);
        CpuPayloadTests::CheckDocumentPayload(Check);

        const auto cpu_summary = mem_svc.CaptureEngineStats(false)._cpu_assets;
        Check(!cpu_summary._objects_included && cpu_summary._objects.empty(), "Quick CPU telemetry does not enumerate object records");
        if (cpu_summary._available)
        {
            const auto cpu_objects = mem_svc.CaptureEngineStats(false, 1u)._cpu_assets;
            Check(cpu_objects._objects_included && cpu_objects._objects.size() <= 1u &&
                  cpu_objects._objects_truncated == (cpu_objects._object_count > 1u), "Explicit CPU object inventory respects its requested bound");
        }

        // 1. Bounded telemetry & L0 zero-detail contract
        Check(!mem_svc.IsTrackLeaksEnabled(), "MemoryDebugService disables live allocation tracking by default");
        for (int i = 0; i < 400; ++i)
            mem_svc.Tick(0.25f);
        Check(mem_svc.Timeline().size() <= kMemoryDebugTimelineCapacity, "Timeline stays bounded at kMemoryDebugTimelineCapacity");
        Check(mem_svc.CurrentSnapshot()._allocations.empty(), "L0 Tick does not populate full _allocations");
        for (int i = 0; i < 50; ++i)
            mem_svc.CreateSnapshot(false);
        const bool bounded_ok = mem_svc.SavedSnapshots().size() == kMemoryDebugSavedSnapshotCapacity;
        Check(bounded_ok, "SavedSnapshots caps at kMemoryDebugSavedSnapshotCapacity");
        mem_svc.ClearSavedSnapshots();

        // 2. Buffer with data generation update
        BufferDesc buf_desc;
        buf_desc._target = EGPUBufferTarget::kStructured;
        buf_desc._element_size = 16u;
        buf_desc._element_num = 8u;
        buf_desc._size = 128u;
        Ref<GPUBuffer> test_buf = GPUBuffer::CreateSync(buf_desc, "M4TelemetryTestBuffer");
        const std::array<u32, 32> payload_v1{};
        test_buf->SetData(reinterpret_cast<const u8 *>(payload_v1.data()), 128u);
        const u64 gen1 = test_buf->DataGeneration();
        test_buf->SetData(reinterpret_cast<const u8 *>(payload_v1.data()), 128u);
        const u64 gen2 = test_buf->DataGeneration();
        Check(gen2 > gen1, "GPUBuffer DataGeneration increments across updates");

        // Allocation bytes do not imply an element layout. Typed/default raw views own their own geometry.
        const RHI::BufferDesc physical_desc{128u, RHI::EBufferUsage::kShaderResource | RHI::EBufferUsage::kCopyDestination,
                                            RHI::EMemoryUsage::kGpuOnly};
        auto physical_buf = GPUBuffer::CreateSync(physical_desc, "M3TelemetryPhysicalBuffer");
        Check(physical_buf->GetDefaultBufferViewDesc() == nullptr && physical_buf->GetDefaultBufferViewDesc(true) == nullptr &&
              !physical_buf->HasCounter(), "Physical creation has no default view or implicit counter");
        auto typed_desc = buf_desc;
        typed_desc._target = EGPUBufferTarget::kNone;
        typed_desc._element_num = 4u;
        typed_desc._element_size = 1u; // Dormant authoring stride must not describe a float4 typed view.
        typed_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        auto typed_buf = GPUBuffer::CreateSync(typed_desc, "M3TelemetryTypedBuffer");
        auto raw_desc = buf_desc;
        raw_desc._target = EGPUBufferTarget::kRaw;
        raw_desc._element_size = 1u;
        raw_desc._element_num = 1u;
        auto raw_buf = GPUBuffer::CreateSync(raw_desc, "M3TelemetryRawBuffer");
        auto storage_desc = buf_desc;
        storage_desc._is_create_srv = false;
        auto storage_buf = GPUBuffer::CreateSync(storage_desc, "M3TelemetryStorageBuffer");

        // 3. Cubemap texture with full mip chain
        Ref<CubeMap> test_cube = CubeMap::Create(32u, true, ETextureFormat::kRGBA32, false, false);
        test_cube->Name("M4TelemetryTestCube");
        test_cube->ApplySync();

        // 4. Frame pool + pending fence transition + resize
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        auto upload = FrameResourceManager::Get().AllocFrameUpload(1024u, 256u);
        Check(upload._cpu_ptr != nullptr && upload._size >= 1024u, "FrameResourceManager AllocFrameUpload returns valid upload");
        TextureDesc pool_rt_desc(64u, 64u, ERenderTargetFormat::kDefault, ETextureDimension::kTex2D);
        auto pooled_tex = FrameResourceManager::Get().AllocTexture(pool_rt_desc);
        Check(pooled_tex._res != nullptr, "FrameResourceManager AllocTexture returns valid handle");
        FrameResourceManager::Get().FreeTexture(pooled_tex);

        // Advance slot to put free handle into _retired_texture_frees before next NewFrame completes
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        const auto mid_stats = mem_svc.CaptureEngineStats(true);
        bool saw_pool_entry = false;
        for (const auto &p : mid_stats._pools)
        {
            if (p._name == "FrameResource.TexturePool" && p._total_count >= 1u)
                saw_pool_entry = true;
        }
        Check(saw_pool_entry, "FrameResource.TexturePool stats reported");

        // 5. Sync & capture inventory (must include our live Buffer and CubeMap with exact metrics)
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        const auto inv = mem_svc.CaptureEngineInventory(0u, 0u, true);

        bool found_buf = false;
        bool buffer_ok = false;
        bool found_cube = false;
        bool texture_ok = false;
        u32 view_geometry_checks = 0u;
        for (const auto &e : inv._gpu_resources)
        {
            if (e._name == "M4TelemetryTestBuffer")
            {
                found_buf = true;
                buffer_ok = (e._kind == EGpuInventoryKind::kBuffer && e._buffer_size == 128u &&
                             e._buffer_element_count == 8u && e._buffer_element_stride == 16u &&
                             e._logical_bytes == 128u && e._native_version >= gen2);
            }
            if (e._name == "M4TelemetryTestCube")
            {
                found_cube = true;
                const u64 expected_cube_bytes = ExpectedTextureLogicalBytes(test_cube->GetPhysicalTextureDesc());
                texture_ok = (e._kind == EGpuInventoryKind::kTexture && e._width == 32u && e._height == 32u &&
                              e._array_size == 6u && e._mip_levels > 1u &&
                              e._logical_bytes == expected_cube_bytes && expected_cube_bytes > 32u * 32u * 4u * 6u);
            }
            if (e._name == "M3TelemetryPhysicalBuffer")
            {
                ++view_geometry_checks;
                Check(e._buffer_size == 128u && e._logical_bytes == 128u && e._buffer_element_count == 0u && e._buffer_element_stride == 0u,
                      "Physical-only inventory preserves bytes and leaves element geometry unknown");
            }
            if (e._name == "M3TelemetryTypedBuffer")
            {
                ++view_geometry_checks;
                Check(e._buffer_size == 128u && e._logical_bytes == 128u && e._buffer_element_count == 4u && e._buffer_element_stride == 16u,
                      "Typed inventory uses the default view range and format rather than dormant authoring stride");
            }
            if (e._name == "M3TelemetryRawBuffer")
            {
                ++view_geometry_checks;
                Check(e._buffer_element_count == 32u && e._buffer_element_stride == 4u,
                      "Raw inventory describes complete four-byte view elements");
            }
            if (e._name == "M3TelemetryStorageBuffer")
            {
                ++view_geometry_checks;
                Check(e._buffer_element_count == 8u && e._buffer_element_stride == 16u,
                      "Storage-only inventory obtains geometry from the available UAV");
            }
        }
        Check(view_geometry_checks == 4u, "Inventory contains all default-view geometry regression fixtures");
        Check(found_buf && buffer_ok, "GPU inventory matched M4TelemetryTestBuffer descriptor, generation, and logical bytes");
        Check(found_cube && texture_ok, "GPU inventory matched M4TelemetryTestCube cubemap+mip logical bytes");

        // Release local refs BEFORE GPU idle so GpuResourceRegistry retires cleanly across fence wait
        test_buf.reset();
        physical_buf.reset();
        typed_buf.reset();
        raw_buf.reset();
        storage_buf.reset();
        test_cube.reset();

        Check(app.ResizeOffscreenTarget(400u, 300u), "Offscreen resize succeeded");
        GraphicsContext::Get().WaitForGpu();
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);

        const auto final_stats = mem_svc.CaptureEngineStats(true);
        Check(final_stats._process._working_set_bytes.value_or(0u) > 0u, "Process working set > 0");
        Check(final_stats._process._private_usage_bytes.value_or(0u) > 0u, "Process private bytes > 0");
        Check(final_stats._allocator._available, "Allocator telemetry available");
        Check(final_stats._dxgi._available && final_stats._dxgi._local_budget_bytes > 0u, "DXGI adapter telemetry available");
        Check(final_stats._cpu_assets._available && !final_stats._cpu_assets._coverage_note.empty(), "CPU asset payload coverage note present");
#ifdef _DEBUG
        Check(final_stats._allocator._detailed_tracking_available, "Debug build enables detailed allocator tracking");
#else
        Check(!final_stats._allocator._detailed_tracking_available && !final_stats._allocator._detailed_unavailable_reason.empty(),
              "Release build reports null/reason for unavailable detailed allocator tracking");
#endif

        bool found_ready_marker = false;
        bool found_idle_marker = false;
        for (const auto &m : final_stats._recent_markers)
        {
            if (m._category == "engine_ready")
                found_ready_marker = true;
            if (m._category == "gpu_idle")
                found_idle_marker = true;
        }
        Check(found_ready_marker, "Lifecycle markers contain engine_ready");
        Check(found_idle_marker, "Lifecycle markers contain gpu_idle");

        // 6. Bounded read-only telemetry snapshot cache + TTL expiration
        mem_svc.ClearTelemetrySnapshots();
        for (u32 i = 0u; i < kMemoryTelemetrySnapshotCacheCapacity + 3u; ++i)
            mem_svc.CreateTelemetrySnapshot(false, 60.0);
        Check(mem_svc.TelemetrySnapshotCacheCount() == kMemoryTelemetrySnapshotCacheCapacity,
              "Telemetry snapshot cache stays bounded at kMemoryTelemetrySnapshotCacheCapacity");

        const auto expiring_snap = mem_svc.CreateTelemetrySnapshot(false, 0.02);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        EngineTelemetrySnapshotRecord queried_snap;
        String snap_err_code;
        String snap_err_msg;
        const bool snap_ok = mem_svc.QueryTelemetrySnapshot(expiring_snap._snapshot_id, queried_snap, snap_err_code, snap_err_msg);
        Check(!snap_ok && snap_err_code == "snapshot_expired", "Expired telemetry snapshot reports snapshot_expired");
        mem_svc.ClearTelemetrySnapshots();

        WriteReportJson(out_dir / "telemetry_smoke_report.json", final_stats, inv, bounded_ok, buffer_ok, texture_ok, saw_pool_entry);
        app.Finalize();
    }

    LogMgr::Shutdown();
    std::cout << "MemoryTelemetrySmoke: checks=" << g_checks << " failures=" << g_failures << '\n';
    return g_failures == 0u ? 0 : 1;
}
