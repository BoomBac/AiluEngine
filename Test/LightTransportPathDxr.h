// Included inside the standalone probe's anonymous namespace after its resource helpers.
// Test-owned resources stay alive until Dispatch's queue fence has completed.
void CreateDxrPipeline(GpuContext &context, const std::vector<uint8_t> &library)
{
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u};
    ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1u, 0u, 0u, 0u};
    D3D12_ROOT_PARAMETER parameters[3]{};
    for (UINT index = 0u; index < 2u; ++index)
    {
        parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[index].DescriptorTable = {1u, &ranges[index]};
        parameters[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameters[2].Descriptor = {1u, 0u};
    parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.NumParameters = 3u;
    root_desc.pParameters = parameters;
    ComPtr<ID3DBlob> root_blob;
    ComPtr<ID3DBlob> errors;
    CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors), "Serialize DXR root signature");
    CheckHr(context._device->CreateRootSignature(0u, root_blob->GetBufferPointer(), root_blob->GetBufferSize(),
                                                IID_PPV_ARGS(&context._root_signature)), "Create DXR root signature");
    context._srv_table = 0u;
    context._uav_table = 1u;

    D3D12_EXPORT_DESC exports[] = {{L"ProbeRayGen", nullptr, D3D12_EXPORT_FLAG_NONE},
                                 {L"ProbeMiss", nullptr, D3D12_EXPORT_FLAG_NONE},
                                 {L"ProbeClosestHit", nullptr, D3D12_EXPORT_FLAG_NONE}};
    D3D12_DXIL_LIBRARY_DESC library_desc{};
    library_desc.DXILLibrary = {library.data(), library.size()};
    library_desc.NumExports = 3u;
    library_desc.pExports = exports;
    D3D12_HIT_GROUP_DESC hit_group{};
    hit_group.HitGroupExport = L"ProbeHitGroup";
    hit_group.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES;
    hit_group.ClosestHitShaderImport = L"ProbeClosestHit";
    // ProbeTriangleHit: distance/u/v + triangle/front + geometric normal = 32 bytes.
    D3D12_RAYTRACING_SHADER_CONFIG shader_config{32u, 8u};
    D3D12_RAYTRACING_PIPELINE_CONFIG pipeline_config{1u};
    ID3D12RootSignature *global_root = context._root_signature.Get();
    D3D12_STATE_SUBOBJECT subobjects[] = {
        {D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &library_desc},
        {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &hit_group},
        {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &shader_config},
        {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipeline_config},
        {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global_root}};
    D3D12_STATE_OBJECT_DESC pipeline_desc{D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 5u, subobjects};
    ComPtr<ID3D12Device5> ray_device;
    CheckHr(context._device.As(&ray_device), "Query DXR device");
    CheckHr(ray_device->CreateStateObject(&pipeline_desc, IID_PPV_ARGS(&context._dxr_pipeline)), "Create DXR state object");
    ComPtr<ID3D12StateObjectProperties> properties;
    CheckHr(context._dxr_pipeline.As(&properties), "Query DXR shader identifiers");
    context._shader_table = CreateBuffer(context._device.Get(), 192u, D3D12_HEAP_TYPE_UPLOAD,
                                         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RANGE no_read{0u, 0u};
    void *mapped = nullptr;
    CheckHr(context._shader_table->Map(0u, &no_read, &mapped), "Map DXR shader table");
    std::memset(mapped, 0, 192u);
    const wchar_t *entry_names[] = {L"ProbeRayGen", L"ProbeMiss", L"ProbeHitGroup"};
    for (UINT index = 0u; index < 3u; ++index)
    {
        const void *identifier = properties->GetShaderIdentifier(entry_names[index]);
        Require(identifier != nullptr, "DXR shader table export is missing");
        std::memcpy(static_cast<uint8_t *>(mapped) + index * 64u, identifier, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
    }
    context._shader_table->Unmap(0u, nullptr);
}

void BuildDxrScene(GpuContext &context)
{
    ComPtr<ID3D12Device5> ray_device;
    ComPtr<ID3D12GraphicsCommandList4> ray_list;
    CheckHr(context._device.As(&ray_device), "Query AS device");
    CheckHr(context._command_list.As(&ray_list), "Query AS command list");
    const auto triangles = MakeTriangles();
    std::array<float, kTriangleCount * 9u> positions{};
    for (UINT triangle = 0u; triangle < kTriangleCount; ++triangle)
        std::memcpy(positions.data() + triangle * 9u, triangles[triangle].data(), 9u * sizeof(float));
    context._dxr_vertices = CreateBuffer(context._device.Get(), sizeof(positions), D3D12_HEAP_TYPE_UPLOAD,
                                         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RANGE no_read{0u, 0u};
    void *mapped = nullptr;
    CheckHr(context._dxr_vertices->Map(0u, &no_read, &mapped), "Map AS vertices");
    std::memcpy(mapped, positions.data(), sizeof(positions));
    context._dxr_vertices->Unmap(0u, nullptr);

    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    geometry.Triangles.VertexCount = kTriangleCount * 3u;
    geometry.Triangles.VertexBuffer = {context._dxr_vertices->GetGPUVirtualAddress(), 3u * sizeof(float)};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    inputs.NumDescs = 1u;
    inputs.pGeometryDescs = &geometry;
    inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
    ray_device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
    Require(sizes.ResultDataMaxSizeInBytes > 0u && sizes.ScratchDataSizeInBytes > 0u, "invalid BLAS prebuild size");
    context._blas = CreateBuffer(context._device.Get(), sizes.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    context._blas_scratch = CreateBuffer(context._device.Get(), sizes.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build{};
    build.Inputs = inputs;
    build.DestAccelerationStructureData = context._blas->GetGPUVirtualAddress();
    build.ScratchAccelerationStructureData = context._blas_scratch->GetGPUVirtualAddress();
    ray_list->BuildRaytracingAccelerationStructure(&build, 0u, nullptr);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = context._blas.Get();
    ray_list->ResourceBarrier(1u, &barrier);

    D3D12_RAYTRACING_INSTANCE_DESC instance{};
    instance.Transform[0][0] = instance.Transform[1][1] = instance.Transform[2][2] = 1.0f;
    instance.InstanceMask = 0xffu;
    instance.AccelerationStructure = context._blas->GetGPUVirtualAddress();
    context._instances = CreateBuffer(context._device.Get(), sizeof(instance), D3D12_HEAP_TYPE_UPLOAD,
                                      D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    CheckHr(context._instances->Map(0u, &no_read, &mapped), "Map TLAS instance");
    std::memcpy(mapped, &instance, sizeof(instance));
    context._instances->Unmap(0u, nullptr);
    inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    inputs.InstanceDescs = context._instances->GetGPUVirtualAddress();
    sizes = {};
    ray_device->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
    Require(sizes.ResultDataMaxSizeInBytes > 0u && sizes.ScratchDataSizeInBytes > 0u, "invalid TLAS prebuild size");
    context._tlas = CreateBuffer(context._device.Get(), sizes.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
    context._tlas_scratch = CreateBuffer(context._device.Get(), sizes.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    build.Inputs = inputs;
    build.DestAccelerationStructureData = context._tlas->GetGPUVirtualAddress();
    build.ScratchAccelerationStructureData = context._tlas_scratch->GetGPUVirtualAddress();
    ray_list->BuildRaytracingAccelerationStructure(&build, 0u, nullptr);
    barrier.UAV.pResource = context._tlas.Get();
    ray_list->ResourceBarrier(1u, &barrier);
}

double CompareGpuLanes(const std::vector<uint32_t> &compute, const std::vector<uint32_t> &dxr)
{
    Require(compute.size() == kOutputWordCount && dxr.size() == kOutputWordCount, "invalid GPU record count");
    double max_abs_error = 0.0;
    for (UINT record = 0u; record < kRecordCount; ++record)
    {
        const bool path_record = record > 0u && record <= kPathModeCount * kSampleCount;
        const bool receiver_record = record > kPathModeCount * kSampleCount &&
            record <= (kPathModeCount + 2u * kReceiverPointCount) * kSampleCount;
        const UINT words = record == 0u ? 6u : kWordsPerRecord;
        for (UINT word = 0u; word < words; ++word)
        {
            const bool float_word = record == 0u ? word == 0u || word >= 4u :
                path_record ? word < 9u || (word >= 14u && word <= 21u) :
                receiver_record ? word < 9u || (word >= 13u && word <= 15u) :
                word < 9u || word == 13u || (word >= 15u && word <= 17u) || word == 21u || word == 22u;
            const size_t offset = size_t(record) * kWordsPerRecord + word;
            if (float_word)
            {
                const float reference = std::bit_cast<float>(compute[offset]);
                const float value = std::bit_cast<float>(dxr[offset]);
                const float error = std::abs(reference - value);
                Require(std::isfinite(reference) && std::isfinite(value) && error <= kToleranceAbsolute + kToleranceRelative * std::abs(reference),
                        "Compute/DXR floating-point record differs beyond registered tolerance");
                max_abs_error = std::max(max_abs_error, double(error));
            }
            else Require(compute[offset] == dxr[offset], "Compute/DXR integer, hit ID or RNG differs");
        }
    }
    return max_abs_error;
}

void ValidateGpuComparisonControls(const std::vector<uint32_t> &output, const fs::path &path)
{
    Require(CompareGpuLanes(output, output) == 0.0, "GPU comparator accepts identical records");
    for (UINT control = 0u; control < 3u; ++control)
    {
        auto changed = output;
        const size_t word = kWordsPerRecord + (control == 1u ? 10u : 0u);
        changed[word] = control == 0u ? std::bit_cast<uint32_t>(100.0f) :
                        control == 1u ? output[word] ^ 1u : std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN());
        bool rejected = false;
        try { (void)CompareGpuLanes(output, changed); }
        catch (const std::runtime_error &) { rejected = true; }
        Require(rejected, "GPU comparator must reject changed energy, RNG and nonfinite negative controls");
    }
    std::ofstream report(path);
    report << "{\"scope\":\"comparator controls only; no DXR execution\",\"identical\":\"pass\","
              "\"changed_energy\":\"rejected\",\"changed_rng\":\"rejected\",\"nan\":\"rejected\"}\n";
    Require(report.good(), "write comparator negative controls");
}

void WriteGpuLaneComparison(double max_abs_error, const fs::path &path)
{
    std::ofstream report(path);
    report << "{\"status\":\"pass\",\"cpu_compute\":\"pass\",\"cpu_dxr\":\"pass\",\"compute_dxr\":\"pass\","
              "\"samples\":" << (kRecordCount - 1u) << ",\"max_abs_error\":" << max_abs_error << "}\n";
    Require(report.good(), "write three-backend comparison");
}
