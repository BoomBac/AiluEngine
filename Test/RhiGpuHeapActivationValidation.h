#pragma once
#include "Render/GraphicsContext.h"

#include "RhiGpuHeapValidation.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <d3dcompiler.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace Ailu::Tests
{
#if defined(_DEBUG)
    namespace GpuHeapActivationValidation
    {
        using namespace RHI;
        using namespace RHI::DX12;
        using GpuHeapValidation::BuildBufferDesc;
        using GpuHeapValidation::BuildTextureDesc;
        using GpuHeapValidation::Create;
        using GpuHeapValidation::CreateCpuBuffer;
        using GpuHeapValidation::ReadBytes;
        using GpuHeapValidation::UploadBytes;
        using ActivationTraceEntry = D3DContext::GpuActivationTraceEntry;

        inline void RequireActivation(bool condition, const char *message)
        {
            if (!condition) std::cerr << "GPU-HEAP-ACTIVATION assertion: " << message << std::endl;
            RequirePool(condition, message);
        }

        inline u64 NativeId(ID3D12Resource *resource) { return static_cast<u64>(reinterpret_cast<std::uintptr_t>(resource)); }

        inline std::vector<u32> MakeWords(u32 seed, u32 count)
        {
            std::vector<u32> words(count);
            for (u32 index = 0u; index < count; ++index) words[index] = seed ^ (index * 0x9e3779b9u);
            return words;
        }

        inline void WriteWords(const std::filesystem::path &path, const char *label, const std::vector<u32> &expected, const std::vector<u32> &actual)
        {
            RequireActivation(expected.size() == actual.size(), "GPU readback word counts differ");
            std::ofstream output(path);
            output << "resource,index,expected,actual\n";
            bool matches = true;
            for (u32 index = 0u; index < expected.size(); ++index)
            {
                output << label << ',' << index << ',' << expected[index] << ',' << actual[index] << '\n';
                matches &= expected[index] == actual[index];
            }
            RequireActivation(matches, "GPU heap activation readback differs from its fixed CPU oracle");
        }

        class ActivationTraceScope final
        {
        public:
            explicit ActivationTraceScope(D3DContext &context) : _context(context) { _context.EnableGpuActivationTrace(true); }
            ActivationTraceScope(const ActivationTraceScope &) = delete;
            ActivationTraceScope &operator=(const ActivationTraceScope &) = delete;
            ~ActivationTraceScope() { _context.EnableGpuActivationTrace(false); }

        private:
            D3DContext &_context;
        };

        inline void WriteTrace(const std::filesystem::path &directory, const char *case_name, const Vector<ActivationTraceEntry> &trace)
        {
            std::ofstream output(directory / "activation-trace.csv", std::ios::app);
            for (const auto &entry: trace)
                output << case_name << ',' << entry._allocation_id << ',' << entry._native_resource << ',' << entry._before_native_resource << ','
                       << entry._submitted_fence << ',' << entry._list_index << ',' << entry._barrier_index << ',' << entry._barrier_type << ','
                       << entry._state_before << ',' << entry._state_after << ',' << entry._is_activation << '\n';
        }

        inline u64 CheckActivationTrace(D3DContext &context, const std::filesystem::path &directory, const char *case_name, const GpuAllocationInfo &allocation,
                                        ID3D12Resource *resource, D3D12_RESOURCE_STATES expected_transition_state, u32 expected_list)
        {
            const auto trace = context.ReadGpuActivationTrace();
            WriteTrace(directory, case_name, trace);
            std::vector<const ActivationTraceEntry *> activation_rows;
            std::vector<const ActivationTraceEntry *> transition_rows;
            for (const auto &entry: trace)
            {
                if (entry._allocation_id != allocation._allocation_id || entry._native_resource != NativeId(resource)) continue;
                if (entry._is_activation) activation_rows.push_back(&entry);
                if (entry._barrier_type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) transition_rows.push_back(&entry);
            }
            RequireActivation(activation_rows.size() == 1u, "First placed use must emit exactly one activation");
            const auto &activation = *activation_rows.front();
            RequireActivation(activation._barrier_type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING && activation._before_native_resource == 0u &&
                                      activation._list_index == expected_list && activation._submitted_fence != 0u,
                              "Activation trace must identify null-to-native barrier, list order, and successful fence");
            if (expected_transition_state != D3D12_RESOURCE_STATE_COMMON)
            {
                const auto transition = std::find_if(transition_rows.begin(), transition_rows.end(), [&](const auto *entry)
                                                     { return entry->_list_index == expected_list && entry->_state_after == expected_transition_state; });
                RequireActivation(transition != transition_rows.end() && activation._barrier_index < (*transition)->_barrier_index,
                                  "Activation must precede the first native state transition in the same prelude");
            }
            return activation._submitted_fence;
        }

        inline void CheckNoActivation(D3DContext &context, const std::filesystem::path &directory, const char *case_name, const GpuAllocationInfo &allocation,
                                      ID3D12Resource *resource = nullptr)
        {
            const auto trace = context.ReadGpuActivationTrace();
            WriteTrace(directory, case_name, trace);
            RequireActivation(std::none_of(trace.begin(), trace.end(), [&](const ActivationTraceEntry &entry)
                                           { return entry._allocation_id == allocation._allocation_id && entry._is_activation; }),
                              "Previously activated or committed native must not receive another activation");
            if (resource != nullptr && allocation._kind == EGpuAllocationKind::kCommitted)
                RequireActivation(std::none_of(trace.begin(), trace.end(), [&](const ActivationTraceEntry &entry)
                                               { return entry._native_resource == NativeId(resource) && entry._is_activation; }),
                                  "Committed native resource must not be activated");
        }

        inline void SubmitAndWait(Render::GraphicsContext &graphics, D3DContext &context, Ref<Render::RHICommandBuffer> &recording)
        {
            const u64 fence_value = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({recording.get()});
            graphics.WaitForFence(fence_value);
            RequireActivation(Render::GraphicsContext::Get().GetFenceValueGPU() >= fence_value,
                              "Activation fixture waits for the actual submitted queue fence");
            Render::RHICommandBufferPool::Release(recording);
            Render::RHICommandBufferPool::ReleaseCompletedTrackedResources();
        }

        inline D3DGpuResourceResult CreatePlacedBuffer(D3DGpuMemoryAllocator &allocator, ID3D12Device *device, u64 size,
                                                       D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON)
        {
            const auto desc = BuildBufferDesc(device, size);
            return Create(allocator, desc, EGpuHeapClass::kBuffer, initial_state);
        }

        inline void ValidateTrackedCopyActivation(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                                  u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 1024u;
            const auto expected = MakeWords(seed, kWordCount);
            auto placed = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            D3DResource resource(placed._resource);
            const auto allocation = placed._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));

            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION tracked first copy");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));
            command->RequireState(resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, expected.size() * sizeof(u32));
            SubmitAndWait(graphics, native_context, recording);

            const auto activation_fence =
                    CheckActivationTrace(native_context, directory, "tracked_copy", allocation, resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, 0u);
            std::vector<u32> actual(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "copy-readback.csv", "placed_copy", expected, actual);
            ++checks;

            native_context.EnableGpuActivationTrace(true);
            auto second_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION already activated use");
            command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(second_readback.Get(), 0u, resource.Get(), 0u, expected.size() * sizeof(u32));
            SubmitAndWait(graphics, native_context, recording);
            CheckNoActivation(native_context, directory, "repeat_use", allocation, resource.Get());
            actual.assign(actual.size(), 0u);
            ReadBytes(second_readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "repeat-readback.csv", "placed_repeat", expected, actual);
            RequireActivation(Render::GraphicsContext::Get().GetFenceValueCPU() > activation_fence, "Repeated use completed in a later queue submission");
            checks += 2u;
            resource.Reset();
            placed._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidateZeroTransitionActivation(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                                     u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0x812bu, kWordCount);
            auto placed = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32), D3D12_RESOURCE_STATE_COPY_DEST);
            D3DResource resource(placed._resource);
            const auto allocation = placed._allocation;
            native_context.SetExternalState(resource, Render::EResourceState::kCopyDest);
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION zero transition");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));
            command->RequireState(resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, expected.size() * sizeof(u32));
            SubmitAndWait(graphics, native_context, recording);

            const auto trace = native_context.ReadGpuActivationTrace();
            WriteTrace(directory, "zero_transition", trace);
            const auto activated = std::count_if(trace.begin(), trace.end(),
                                                 [&](const ActivationTraceEntry &entry) {
                                                     return entry._allocation_id == allocation._allocation_id && entry._is_activation &&
                                                            entry._native_resource == NativeId(resource.Get());
                                                 });
            const auto copy_dest_transition = std::count_if(trace.begin(), trace.end(),
                                                            [&](const ActivationTraceEntry &entry)
                                                            {
                                                                return entry._allocation_id == allocation._allocation_id &&
                                                                       entry._barrier_type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                                                                       entry._state_after == D3D12_RESOURCE_STATE_COPY_DEST;
                                                            });
            RequireActivation(activated == 1u && copy_dest_transition == 0u,
                              "New placed native is activated on first access even when its actual initial state needs no transition");
            auto actual = std::vector<u32>(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "zero-transition-readback.csv", "zero_transition", expected, actual);
            ++checks;
            resource.Reset();
            placed._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidateRetainOnlyActivation(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                                 u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0x513bu, kWordCount);
            auto placed = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            const auto allocation = placed._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION explicit native retention");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RetainResource(placed._resource.Get());
            const auto to_destination =
                    GpuHeapValidation::TransitionBarrier(placed._resource.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            command->NativeCmdList()->ResourceBarrier(1u, &to_destination);
            command->NativeCmdList()->CopyBufferRegion(placed._resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));
            const auto to_source =
                    GpuHeapValidation::TransitionBarrier(placed._resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            command->NativeCmdList()->ResourceBarrier(1u, &to_source);
            command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, placed._resource.Get(), 0u, expected.size() * sizeof(u32));
            SubmitAndWait(graphics, native_context, recording);
            CheckActivationTrace(native_context, directory, "raw_retain", allocation, placed._resource.Get(), D3D12_RESOURCE_STATE_COMMON, 0u);
            auto actual = std::vector<u32>(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "raw-retain-readback.csv", "raw_retain", expected, actual);
            ++checks;
            placed._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidateBatchReverseOrder(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                              u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0xa551u, kWordCount);
            auto placed = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            D3DResource writer_resource(placed._resource);
            D3DResource reader_rewrap(placed._resource);
            const auto allocation = placed._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));

            auto reader = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION record reader first");
            auto *reader_command = static_cast<D3DCommandBuffer *>(reader.get());
            reader_command->RetainResource(reader_rewrap.Get());
            const auto to_source = GpuHeapValidation::TransitionBarrier(reader_rewrap.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            reader_command->NativeCmdList()->ResourceBarrier(1u, &to_source);
            reader_command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, reader_rewrap.Get(), 0u, expected.size() * sizeof(u32));
            auto writer = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION record writer second");
            auto *writer_command = static_cast<D3DCommandBuffer *>(writer.get());
            writer_command->RequireState(writer_resource, Render::EResourceState::kCopyDest);
            writer_command->NativeCmdList()->CopyBufferRegion(writer_resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));

            native_context.EnableGpuActivationTrace(true);
            const u64 fence_value = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({writer.get(), reader.get()});
            graphics.WaitForFence(fence_value);
            Render::RHICommandBufferPool::Release(writer);
            Render::RHICommandBufferPool::Release(reader);
            Render::RHICommandBufferPool::ReleaseCompletedTrackedResources();
            const auto trace = native_context.ReadGpuActivationTrace();
            WriteTrace(directory, "reverse_record_batch", trace);
            std::vector<const ActivationTraceEntry *> activation_rows;
            for (const auto &entry: trace)
                if (entry._allocation_id == allocation._allocation_id && entry._is_activation) activation_rows.push_back(&entry);
            RequireActivation(activation_rows.size() == 1u && activation_rows[0]->_list_index == 0u &&
                                      activation_rows[0]->_native_resource == NativeId(placed._resource.Get()),
                              "Actual submission order, not recording order, selects one activation list for native identity");
            std::vector<u32> actual(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "reverse-record-readback.csv", "reverse_record", expected, actual);
            ++checks;
            reader_rewrap.Reset();
            writer_resource.Reset();
            placed._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidatePreExecuteRetryAndCancel(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                                     u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0x31f7u, kWordCount);
            auto canceled = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            D3DResource canceled_resource(canceled._resource);
            const auto canceled_allocation = canceled._allocation;
            native_context.EnableGpuActivationTrace(true);
            auto canceled_recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION canceled list");
            auto *canceled_command = static_cast<D3DCommandBuffer *>(canceled_recording.get());
            canceled_command->RequireState(canceled_resource, Render::EResourceState::kCopyDest);
            canceled_recording->CancelRecording();
            Render::RHICommandBufferPool::Release(canceled_recording);
            CheckNoActivation(native_context, directory, "cancelled_recording", canceled_allocation, canceled_resource.Get());

            auto retried = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            D3DResource retried_resource(retried._resource);
            const auto retried_allocation = retried._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION pre-execute retry");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(retried_resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(retried_resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));
            command->RequireState(retried_resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, retried_resource.Get(), 0u, expected.size() * sizeof(u32));
            const u64 before_fence = Render::GraphicsContext::Get().GetFenceValueCPU();
            native_context.EnableGpuActivationTrace(true);
            native_context.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kBeforeExecute);
            bool rejected = false;
            try
            {
                Render::GraphicsContext::Get().ExecuteRHICommandBuffers({recording.get()});
            }
            catch (const std::runtime_error &)
            {
                rejected = true;
            }
            CheckNoActivation(native_context, directory, "pre_execute_rejected", retried_allocation, retried_resource.Get());
            RequireActivation(rejected && !native_context.ValidationSubmissionStopped() && Render::GraphicsContext::Get().GetFenceValueCPU() == before_fence,
                              "Pre-execute failure leaves the native allocation unactivated and queue retryable");
            const u64 fence_value = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({recording.get()});
            graphics.WaitForFence(fence_value);
            Render::RHICommandBufferPool::Release(recording);
            Render::RHICommandBufferPool::ReleaseCompletedTrackedResources();
            CheckActivationTrace(native_context, directory, "pre_execute_retry", retried_allocation, retried_resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                 0u);
            auto actual = std::vector<u32>(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "retry-readback.csv", "retry", expected, actual);
            ++checks;

            canceled_resource.Reset();
            canceled._resource.Reset();
            retried_resource.Reset();
            retried._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline Microsoft::WRL::ComPtr<ID3DBlob> Compile(const char *source, const char *entry, const char *profile)
        {
            Microsoft::WRL::ComPtr<ID3DBlob> shader, errors;
            const HRESULT result = D3DCompile(source, std::strlen(source), "HeapActivationShader", nullptr, nullptr, entry, profile,
                                              D3DCOMPILE_ENABLE_STRICTNESS, 0u, &shader, &errors);
            if (FAILED(result) && errors) std::cerr.write(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize());
            RequireActivation(SUCCEEDED(result), "GPU heap activation shader compilation");
            return shader;
        }

        inline void ValidateComputeUav(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory, u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const u32 kSeed = seed ^ 0x77aau;
            const auto expected = MakeWords(kSeed, kWordCount);
            D3D12_ROOT_PARAMETER parameters[2]{};
            parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[0].Descriptor.ShaderRegister = 0u;
            parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            parameters[1].Constants.ShaderRegister = 0u;
            parameters[1].Constants.Num32BitValues = 1u;
            D3D12_ROOT_SIGNATURE_DESC root_desc{2u, parameters, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
            Microsoft::WRL::ComPtr<ID3DBlob> root_blob, errors;
            RequireActivation(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors)),
                              "Compute activation root signature serialization");
            Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature;
            RequireActivation(
                    SUCCEEDED(device->CreateRootSignature(0u, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root_signature))),
                    "Compute activation root signature creation");
            constexpr const char *kSource = "RWByteAddressBuffer output : register(u0); cbuffer Values : register(b0) { uint seed; }; "
                                            "[numthreads(64,1,1)] void Main(uint3 id : SV_DispatchThreadID) { output.Store(id.x * 4, seed ^ "
                                            "(id.x * 0x9e3779b9)); }";
            auto shader = Compile(kSource, "Main", "cs_5_0");
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
            pipeline_desc.pRootSignature = root_signature.Get();
            pipeline_desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
            RequireActivation(SUCCEEDED(device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline))), "Compute activation pipeline creation");

            auto placed = CreatePlacedBuffer(allocator, device, kWordCount * sizeof(u32));
            D3DResource resource(placed._resource);
            const auto allocation = placed._allocation;
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION compute UAV first use");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RetainPipelineObject(root_signature.Get());
            command->RetainPipelineObject(pipeline.Get());
            command->RequireState(resource, Render::EResourceState::kUnorderedAccess);
            command->NativeCmdList()->SetComputeRootSignature(root_signature.Get());
            command->SetComputePipelineState(pipeline.Get());
            command->NativeCmdList()->SetComputeRootUnorderedAccessView(0u, resource->GetGPUVirtualAddress());
            command->NativeCmdList()->SetComputeRoot32BitConstant(1u, kSeed, 0u);
            command->NativeCmdList()->Dispatch(1u, 1u, 1u);
            command->UavBarrier(resource);
            command->RequireState(resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, expected.size() * sizeof(u32));
            native_context.EnableGpuActivationTrace(true);
            SubmitAndWait(graphics, native_context, recording);
            CheckActivationTrace(native_context, directory, "compute_uav_first_use", allocation, resource.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0u);
            std::vector<u32> actual(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "compute-readback.csv", "compute_uav", expected, actual);
            ++checks;
            resource.Reset();
            placed._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidateRasterUavTexture(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                             u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWidth = 4u, kHeight = 4u;
            const auto texture_desc =
                    BuildTextureDesc(device, kWidth, kHeight, RHI::ETextureUsage::kStorage | RHI::ETextureUsage::kCopySource, RHI::EPixelFormat::kRGBA32Float);
            auto placed = Create(allocator, texture_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            const auto allocation = placed._allocation;
            D3D12_CLEAR_VALUE target_clear{};
            target_clear.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            target_clear.Color[0] = target_clear.Color[1] = target_clear.Color[2] = 0.0f;
            target_clear.Color[3] = 1.0f;
            TextureDesc target_physical;
            target_physical._dimension = RHI::ETextureDimension::k2D;
            target_physical._format = RHI::EPixelFormat::kRGBA32Float;
            target_physical._extent = {kWidth, kHeight, 1u};
            target_physical._array_layers = target_physical._mip_levels = target_physical._sample_count = 1u;
            target_physical._usage = RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kCopySource;
            Microsoft::WRL::ComPtr<ID3D12Resource> target;
            const auto create_target =
                    CreateCommittedTexture(device, target_physical, D3D12_RESOURCE_STATE_RENDER_TARGET, &target_clear, target.GetAddressOf());
            RequireActivation(static_cast<bool>(create_target) && target != nullptr, "Committed activation raster target creation");

            D3D12_DESCRIPTOR_HEAP_DESC uav_heap_desc{};
            uav_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            uav_heap_desc.NumDescriptors = 1u;
            uav_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> uav_heap;
            RequireActivation(SUCCEEDED(device->CreateDescriptorHeap(&uav_heap_desc, IID_PPV_ARGS(&uav_heap))), "Raster activation UAV descriptor heap");
            device->CreateUnorderedAccessView(placed._resource.Get(), nullptr, nullptr, uav_heap->GetCPUDescriptorHandleForHeapStart());
            D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc{};
            rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rtv_heap_desc.NumDescriptors = 1u;
            Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap;
            RequireActivation(SUCCEEDED(device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&rtv_heap))), "Raster activation RTV descriptor heap");
            device->CreateRenderTargetView(target.Get(), nullptr, rtv_heap->GetCPUDescriptorHandleForHeapStart());

            D3D12_DESCRIPTOR_RANGE range{};
            range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            range.NumDescriptors = 1u;
            range.BaseShaderRegister = 1u;
            D3D12_ROOT_PARAMETER root_parameter{};
            root_parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            root_parameter.DescriptorTable.NumDescriptorRanges = 1u;
            root_parameter.DescriptorTable.pDescriptorRanges = &range;
            D3D12_ROOT_SIGNATURE_DESC root_desc{1u, &root_parameter, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
            Microsoft::WRL::ComPtr<ID3DBlob> root_blob, errors;
            RequireActivation(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors)),
                              "Raster activation root signature serialization");
            Microsoft::WRL::ComPtr<ID3D12RootSignature> root_signature;
            RequireActivation(
                    SUCCEEDED(device->CreateRootSignature(0u, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root_signature))),
                    "Raster activation root signature creation");
            constexpr const char *kVertexSource = "float4 MainVS(uint id : SV_VertexID) : SV_POSITION { float2 p[3] = "
                                                  "{float2(-1,-1), float2(-1,3), float2(3,-1)}; return float4(p[id],0,1); }";
            constexpr const char *kPixelSource = "RWTexture2D<float4> output : register(u1); float4 MainPS(float4 p : SV_POSITION) : SV_TARGET "
                                                 "{ uint2 id = uint2(p.xy); output[id] = float4(float(id.x+1)/4, float(id.y+1)/4, _BLUE_, 1); "
                                                 "return float4(0.25,0.5,0.75,1); }";
            auto vertex_shader = Compile(kVertexSource, "MainVS", "vs_5_0");
            const auto blue_text = (seed & 1u) != 0u ? "0.75" : "0.5";
            std::string pixel_source(kPixelSource);
            const auto blue_offset = pixel_source.find("_BLUE_");
            RequireActivation(blue_offset != std::string::npos, "Raster shader seed insertion point exists");
            pixel_source.replace(blue_offset, 6u, blue_text);
            auto pixel_shader = Compile(pixel_source.c_str(), "MainPS", "ps_5_0");
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline_desc{};
            pipeline_desc.pRootSignature = root_signature.Get();
            pipeline_desc.VS = {vertex_shader->GetBufferPointer(), vertex_shader->GetBufferSize()};
            pipeline_desc.PS = {pixel_shader->GetBufferPointer(), pixel_shader->GetBufferSize()};
            auto &blend = pipeline_desc.BlendState.RenderTarget[0];
            blend.SrcBlend = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_ZERO;
            blend.BlendOp = D3D12_BLEND_OP_ADD;
            blend.SrcBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.LogicOp = D3D12_LOGIC_OP_NOOP;
            blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            auto &rasterizer = pipeline_desc.RasterizerState;
            rasterizer.FillMode = D3D12_FILL_MODE_SOLID;
            rasterizer.CullMode = D3D12_CULL_MODE_NONE;
            rasterizer.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
            rasterizer.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
            rasterizer.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
            rasterizer.DepthClipEnable = TRUE;
            rasterizer.MultisampleEnable = FALSE;
            rasterizer.AntialiasedLineEnable = FALSE;
            rasterizer.ForcedSampleCount = 0u;
            rasterizer.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
            auto &depth = pipeline_desc.DepthStencilState;
            depth.DepthEnable = FALSE;
            depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            depth.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            depth.StencilEnable = FALSE;
            depth.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
            depth.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
            depth.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS};
            depth.BackFace = depth.FrontFace;
            pipeline_desc.SampleMask = UINT_MAX;
            pipeline_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pipeline_desc.NumRenderTargets = 1u;
            pipeline_desc.RTVFormats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
            pipeline_desc.SampleDesc.Count = 1u;
            Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
            RequireActivation(SUCCEEDED(device->CreateGraphicsPipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline))), "Raster activation pipeline creation");

            D3DResource uav_texture(placed._resource);
            D3DResource target_resource(target);
            native_context.SetExternalState(uav_texture, Render::EResourceState::kUnorderedAccess);
            native_context.SetExternalState(target_resource, Render::EResourceState::kRenderTarget);
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0u;
            UINT64 row_bytes = 0u, readback_size = 0u;
            device->GetCopyableFootprints(&texture_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &readback_size);
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, readback_size);
            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION raster UAV first use");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RetainPipelineObject(root_signature.Get());
            command->RetainPipelineObject(pipeline.Get());
            command->RequireState(uav_texture, Render::EResourceState::kUnorderedAccess);
            command->RequireState(target_resource, Render::EResourceState::kRenderTarget);
            command->NativeCmdList()->SetGraphicsRootSignature(root_signature.Get());
            command->NativeCmdList()->SetPipelineState(pipeline.Get());
            ID3D12DescriptorHeap *heaps[] = {uav_heap.Get()};
            command->NativeCmdList()->SetDescriptorHeaps(1u, heaps);
            command->NativeCmdList()->SetGraphicsRootDescriptorTable(0u, uav_heap->GetGPUDescriptorHandleForHeapStart());
            const auto rtv_handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
            command->NativeCmdList()->OMSetRenderTargets(1u, &rtv_handle, FALSE, nullptr);
            const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f};
            const D3D12_RECT scissor{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
            command->NativeCmdList()->RSSetViewports(1u, &viewport);
            command->NativeCmdList()->RSSetScissorRects(1u, &scissor);
            command->NativeCmdList()->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const float clear[4]{0.f, 0.f, 0.f, 1.f};
            command->NativeCmdList()->ClearRenderTargetView(rtv_handle, clear, 0u, nullptr);
            command->NativeCmdList()->DrawInstanced(3u, 1u, 0u, 0u);
            command->RequireState(uav_texture, Render::EResourceState::kCopySource);
            command->RetainResource(readback.Get());
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = placed._resource.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
            SubmitAndWait(graphics, native_context, recording);
            CheckActivationTrace(native_context, directory, "raster_uav_texture_first_use", allocation, placed._resource.Get(), D3D12_RESOURCE_STATE_COMMON,
                                 0u);
            const D3D12_RANGE read_range{0u, static_cast<SIZE_T>(readback_size)}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequireActivation(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))), "Raster UAV texture readback Map");
            std::ofstream samples(directory / "raster-texture-readback.csv");
            samples << "x,y,channel,expected,actual,expected_bits,actual_bits\n";
            bool matches = rows == kHeight && row_bytes == kWidth * sizeof(float) * 4u;
            for (u32 y = 0u; y < kHeight; ++y)
                for (u32 x = 0u; x < kWidth; ++x)
                {
                    std::array<float, 4> actual{};
                    std::memcpy(actual.data(), mapped + u64(y) * footprint.Footprint.RowPitch + x * sizeof(actual), sizeof(actual));
                    const float expected_blue = (seed & 1u) != 0u ? 0.75f : 0.5f;
                    const std::array<float, 4> expected{float(x + 1u) / 4.f, float(y + 1u) / 4.f, expected_blue, 1.f};
                    for (u32 channel = 0u; channel < 4u; ++channel)
                    {
                        samples << x << ',' << y << ',' << channel << ',' << std::setprecision(std::numeric_limits<float>::max_digits10) << expected[channel]
                                << ',' << actual[channel] << ',' << std::bit_cast<u32>(expected[channel]) << ',' << std::bit_cast<u32>(actual[channel]) << '\n';
                        matches &= actual[channel] == expected[channel];
                    }
                }
            readback->Unmap(0u, &no_write);
            RequireActivation(matches, "Raster shader writes every texel/channel of the placed ordinary UAV texture");
            ++checks;
            uav_texture.Reset();
            target_resource.Reset();
            placed._resource.Reset();
            target.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }

        inline void ValidateCommittedControl(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed, const std::filesystem::path &directory,
                                             u32 &checks)
        {
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0x29f5u, kWordCount);
            const auto desc = BuildBufferDesc(device, expected.size() * sizeof(u32));
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1u;
            Microsoft::WRL::ComPtr<ID3D12Resource> committed;
            RequireActivation(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                                        IID_PPV_ARGS(&committed))),
                              "Committed activation control buffer creation");
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected.size() * sizeof(u32));
            auto readback_resource = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected.size() * sizeof(u32));
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
            D3DResource resource(committed);
            GpuAllocationInfo allocation{};
            const auto tag_result = native_context.GpuMemoryAllocator().TagCommittedResource(resource.Get(), EGpuFallbackReason::kDisabled);
            RequireActivation(SUCCEEDED(tag_result) && native_context.GpuMemoryAllocator().TryGetAllocationInfo(resource.Get(), allocation),
                              "Committed test resource receives a diagnostic identity");
            allocation._kind = EGpuAllocationKind::kCommitted;
            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION committed control");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, expected.size() * sizeof(u32));
            command->RequireState(resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback_resource.Get(), 0u, resource.Get(), 0u, expected.size() * sizeof(u32));
            const auto native = resource.Get();
            SubmitAndWait(graphics, native_context, recording);
            CheckNoActivation(native_context, directory, "committed_control", allocation, native);
            std::vector<u32> actual(expected.size());
            ReadBytes(readback_resource.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            WriteWords(directory / "committed-readback.csv", "committed_control", expected, actual);
            ++checks;
        }

        inline void ValidateRangeReuseActivatesNewIdentity(D3DContext &native_context, Render::GraphicsContext &graphics, u32 seed,
                                                           const std::filesystem::path &directory, u32 &checks)
        {
            auto &allocator = native_context.GpuMemoryAllocator();
            auto *device = native_context.GetDevice();
            constexpr u32 kWordCount = 64u;
            const auto expected = MakeWords(seed ^ 0x4a31u, kWordCount);
            const u64 size = kWordCount * sizeof(u32);
            auto old = CreatePlacedBuffer(allocator, device, size);
            D3DResource old_resource(old._resource);
            const auto old_allocation = old._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, size);
            auto old_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, size);
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), size);
            native_context.EnableGpuActivationTrace(true);
            auto recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION exact old range seed");
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(old_resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(old_resource.Get(), 0u, upload.Get(), 0u, size);
            command->RequireState(old_resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(old_readback.Get(), 0u, old_resource.Get(), 0u, size);
            SubmitAndWait(graphics, native_context, recording);
            CheckActivationTrace(native_context, directory, "old_range_first_use", old_allocation, old_resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, 0u);
            std::vector<u32> actual(expected.size());
            ReadBytes(old_readback.Get(), reinterpret_cast<u8 *>(actual.data()), size);
            WriteWords(directory / "range-old-readback.csv", "old_range", expected, actual);
            old_resource.Reset();
            old._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());

            auto replacement = CreatePlacedBuffer(allocator, device, size);
            RequireActivation(replacement._allocation._allocation_id != old_allocation._allocation_id &&
                                      replacement._allocation._heap_id == old_allocation._heap_id && replacement._allocation._offset == old_allocation._offset,
                              "Reused physical range receives a new native allocation ID");
            D3DResource new_resource(replacement._resource);
            auto new_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, size);
            native_context.EnableGpuActivationTrace(true);
            recording = Render::RHICommandBufferPool::Get("GPU-HEAP-ACTIVATION replacement range");
            command = static_cast<D3DCommandBuffer *>(recording.get());
            command->RequireState(new_resource, Render::EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(new_resource.Get(), 0u, upload.Get(), 0u, size);
            command->RequireState(new_resource, Render::EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(new_readback.Get(), 0u, new_resource.Get(), 0u, size);
            SubmitAndWait(graphics, native_context, recording);
            CheckActivationTrace(native_context, directory, "replacement_new_identity", replacement._allocation, new_resource.Get(),
                                 D3D12_RESOURCE_STATE_COPY_DEST, 0u);
            std::fill(actual.begin(), actual.end(), 0u);
            ReadBytes(new_readback.Get(), reinterpret_cast<u8 *>(actual.data()), size);
            WriteWords(directory / "range-new-readback.csv", "new_range", expected, actual);
            ++checks;
            new_resource.Reset();
            replacement._resource.Reset();
            native_context.CollectRetiredResourceStates();
            allocator.Collect(Render::GraphicsContext::Get().GetFenceValueGPU(), Render::GraphicsContext::Get().GetFenceValueCPU());
        }
    }// namespace GpuHeapActivationValidation

#endif

    inline void RunGpuHeapActivationValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace GpuHeapActivationValidation;
        auto &graphics = Render::GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(graphics);
        Render::GraphicsContext::Get().WaitForGpu();
        ActivationTraceScope activation_trace_scope(native_context);
        std::ofstream(directory / "activation-trace.csv")
                << "case,allocation_id,native_resource,before_native_resource,submitted_fence,list_index,barrier_index,"
                   "barrier_type,state_before,state_after,is_activation\n";
        u32 checks = 0u;
        ValidateTrackedCopyActivation(native_context, graphics, seed, directory, checks);
        ValidateZeroTransitionActivation(native_context, graphics, seed, directory, checks);
        ValidateRetainOnlyActivation(native_context, graphics, seed, directory, checks);
        ValidateBatchReverseOrder(native_context, graphics, seed, directory, checks);
        ValidatePreExecuteRetryAndCancel(native_context, graphics, seed, directory, checks);
        ValidateComputeUav(native_context, graphics, seed, directory, checks);
        ValidateRasterUavTexture(native_context, graphics, seed, directory, checks);
        ValidateCommittedControl(native_context, graphics, seed, directory, checks);
        ValidateRangeReuseActivatesNewIdentity(native_context, graphics, seed, directory, checks);
        const auto stats = native_context.GpuMemoryAllocator().GetStats();
        std::ofstream(directory / "gpu-heap-activation-results.json")
                << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"activation_commits\":" << stats._activation_commit_count
                << ",\"activation_barriers\":" << stats._activation_barrier_count
                << ",\"covered_cases\":[\"first-copy\",\"zero-transition\",\"native-retain-only\","
                   "\"multi-list-reverse-submit\",\"cancel\",\"pre-execute-retry\",\"uav-compute\",\"raster-uav-texture\","
                   "\"committed-control\",\"same-range-new-identity\"]}\n";
#else
        throw std::runtime_error("GPU-HEAP-ACTIVATION requires Debug");
#endif
    }
}// namespace Ailu::Tests
