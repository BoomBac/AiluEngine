#include "Render/GpuResourceRegistry.h"
#pragma once
#include "RhiAccessValidation.h"
#include "RhiBaselineValidation.h"
#include "RhiSubmissionStress.h"
#include "RHI/DX12/D3DBuffer.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include <d3dcompiler.h>
#include <atomic>
#include <memory>

namespace Ailu::Tests
{
#if defined(_DEBUG)
    inline bool CheckUavDispatch(ID3D12Device *device)
    {
        using namespace Render;
        using namespace RHI::DX12;
        const char source[] = "RWByteAddressBuffer data:register(u0); [numthreads(64,1,1)] void Main(uint3 id:SV_DispatchThreadID)"
                              "{uint offset=id.x*4; data.Store(offset,data.Load(offset)*3+1);}";
        ComPtr<ID3DBlob> shader, errors, blob;
        RequirePool(SUCCEEDED(D3DCompile(source, sizeof(source) - 1u, nullptr, nullptr, nullptr, "Main", "cs_5_1", 0u, 0u, &shader, &errors)),
                    "ST04 shader compilation failed");
        D3D12_ROOT_PARAMETER parameter{};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        D3D12_ROOT_SIGNATURE_DESC signature{1u, &parameter, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        RequirePool(SUCCEEDED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)), "ST04 root serialization failed");
        ComPtr<ID3D12RootSignature> root;
        RequirePool(SUCCEEDED(device->CreateRootSignature(0u, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root))),
                    "ST04 root signature failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = root.Get();
        desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pipeline;
        RequirePool(SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline))), "ST04 pipeline failed");
        auto buffer = CreateBaselineResource(device, 204u);
        auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD), readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        FillUpload(upload.Get(), 17u);
        auto recording = RHICommandBufferPool::Get("ST04 dependent UAV dispatches");
        auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
        cmd->CaptureValidationBarriers(true);
        cmd->RequireState(buffer, EResourceState::kCopyDest);
        cmd->NativeCmdList()->CopyBufferRegion(buffer.Get(), 0u, upload.Get(), 0u, 256u);
        cmd->RequireState(buffer, EResourceState::kUnorderedAccess);
        cmd->NativeCmdList()->SetPipelineState(pipeline.Get());
        cmd->NativeCmdList()->SetComputeRootSignature(root.Get());
        cmd->NativeCmdList()->SetComputeRootUnorderedAccessView(0u, buffer->GetGPUVirtualAddress());
        cmd->NativeCmdList()->Dispatch(1u, 1u, 1u);
        cmd->UavBarrier(buffer);
        cmd->RequireState(buffer, EResourceState::kUnorderedAccess);
        cmd->NativeCmdList()->Dispatch(1u, 1u, 1u);
        cmd->RequireState(buffer, EResourceState::kCopySource);
        cmd->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, buffer.Get(), 0u, 256u);
        const auto &barriers = cmd->ValidationBarriers();
        bool valid = barriers.size() == 3u && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
            barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_COPY_DEST &&
            barriers[0].Transition.StateAfter == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
            barriers[1].Type == D3D12_RESOURCE_BARRIER_TYPE_UAV && barriers[1].UAV.pResource == buffer.Get() &&
            barriers[2].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && barriers[2].Transition.StateBefore == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
            barriers[2].Transition.StateAfter == D3D12_RESOURCE_STATE_COPY_SOURCE;
        auto &context = GraphicsContext::Get();
        context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
        const D3D12_RANGE range{0u, 256u}, no_write{0u, 0u};
        u32 *words = nullptr;
        RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&words))), "ST04 readback failed");
        for (u32 index = 0u; index < 64u; ++index) valid &= words[index] == (17u + index) * 9u + 4u;
        readback->Unmap(0u, &no_write);
        RHICommandBufferPool::Release(recording);
        return valid;
    }

    struct StateRequirement
    {
        Render::EResourceState _state;
        u32 _subresource = Render::kTotalSubRes;
    };

    class StateResourceRetirement final : public IUnknown
    {
    public:
        explicit StateResourceRetirement(std::shared_ptr<std::atomic<bool>> retired) : _retired(std::move(retired)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **result) final
        {
            if (result == nullptr) return E_POINTER;
            *result = id == __uuidof(IUnknown) ? static_cast<IUnknown *>(this) : nullptr;
            if (*result == nullptr) return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() final { return ++_references; }
        ULONG STDMETHODCALLTYPE Release() final
        {
            const auto references = --_references;
            if (references == 0u)
            {
                *_retired = true;
                delete this;
            }
            return references;
        }

    private:
        std::atomic<ULONG> _references{1u};
        std::shared_ptr<std::atomic<bool>> _retired;
    };

    inline bool CheckStateList(const char *test, u32 list, RHI::DX12::D3DQueueResourceStateTracker &queue,
                              const RHI::DX12::D3DResource &resource, std::array<D3D12_RESOURCE_STATES, 4> &physical,
                              const Vector<StateRequirement> &requirements, const Vector<RHI::DX12::ResourceTransition> &expected_boundary,
                              const Vector<RHI::DX12::ResourceTransition> &expected_local, std::ofstream &trace, bool submit = false)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto recording = RHICommandBufferPool::Get(test), boundary = RHICommandBufferPool::Get(test);
        auto *cmd = static_cast<D3DCommandBuffer *>(recording.get()), *prelude = static_cast<D3DCommandBuffer *>(boundary.get());
        cmd->CaptureValidationBarriers(true);
        prelude->CaptureValidationBarriers(true);
        for (const auto &requirement : requirements) cmd->RequireState(resource, requirement._state, requirement._subresource);
        auto overlay_base = queue;
        auto overlay = overlay_base.CreateOverlay();
        auto overlay_boundary = RHICommandBufferPool::Get("M3 ST differential boundary");
        auto *overlay_cmd = static_cast<D3DCommandBuffer *>(overlay_boundary.get());
        overlay_cmd->CaptureValidationBarriers(true);
        overlay.ResolveInitialBarriers(*overlay_cmd, cmd->StateTracker());
        overlay.CommitFinalStates(cmd->StateTracker());
        overlay.PrepareCommit();
        overlay.CommitPrepared();
        queue.ResolveInitialBarriers(*prelude, cmd->StateTracker());
        bool valid = EqualQueueBarriers(prelude->ValidationBarriers(), overlay_cmd->ValidationBarriers());
        u32 sequence = 0u;
        const auto replay = [&](const auto &barriers, const auto &expected)
        {
            valid &= barriers.size() == expected.size();
            for (u32 index = 0u; index < barriers.size(); ++index)
            {
                const auto &barrier = barriers[index];
                valid &= barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                const auto &transition = barrier.Transition;
                if (index < expected.size())
                    valid &= transition.pResource == resource.Get() && transition.Subresource == expected[index]._subresource &&
                        transition.StateBefore == D3DConvertUtils::FromALResState(expected[index]._before) &&
                        transition.StateAfter == D3DConvertUtils::FromALResState(expected[index]._after);
                const u32 begin = transition.Subresource == kTotalSubRes ? 0u : transition.Subresource;
                const u32 end = transition.Subresource == kTotalSubRes ? resource._subresource_count : begin + 1u;
                RequirePool(end <= resource._subresource_count, "State oracle: out-of-range native barrier");
                for (u32 subresource = begin; subresource < end; ++subresource)
                {
                    const bool matches = physical[subresource] == transition.StateBefore;
                    trace << test << ',' << list << ',' << sequence++ << ',' << resource._state_id._index << ',' << subresource
                          << ",transition," << transition.StateBefore << ',' << transition.StateAfter << ',' << physical[subresource] << ',' << matches << '\n';
                    valid &= matches;
                    physical[subresource] = transition.StateAfter;
                }
            }
        };
        replay(prelude->ValidationBarriers(), expected_boundary);
        replay(cmd->ValidationBarriers(), expected_local);
        queue.CommitFinalStates(cmd->StateTracker());
        valid &= EqualQueueStates(queue.States(), overlay_base.States());
        for (u32 index = 0u; index < resource._subresource_count; ++index)
            valid &= physical[index] == D3DConvertUtils::FromALResState(GetSubresourceState(queue.States().at(resource._state_id), index));
        if (submit)
        {
            RequirePool(valid, "Refusing to submit barriers that failed the independent state oracle");
            auto &context = GraphicsContext::Get();
            context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
        }
        else cmd->FinishValidationRecording();
        prelude->FinishValidationRecording();
        overlay_cmd->FinishValidationRecording();
        RHICommandBufferPool::Release(overlay_boundary);
        RHICommandBufferPool::Release(recording);
        RHICommandBufferPool::Release(boundary);
        return valid;
    }

    // These probes replay emitted native barriers, never infer physical state from the tracker being tested.
    inline void RunStateCorrectness(const std::filesystem::path &directory)
    {
        RunAccessValidation(directory);
        using namespace Render;
        using namespace RHI::DX12;
        auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
        std::ofstream trace(directory / "ordered-barriers.csv"), results(directory / "state-cases.csv");
        trace << "test,list,sequence,native_resource_id,subresource,kind,before,after,oracle_before,matches\n";
        results << "test,passed\n";
        std::ofstream buffer_details(directory / "buffer-state-details.csv");
        buffer_details << "case,stage,expected_heap,old_native_heaps,new_native_heaps,resource_count,tracker_states,transitions,"
                          "barriers,replaced,retirement_flags,valid\n";
        bool passed = true;
        const auto check = [&](const char *test, bool valid)
        {
            results << test << ',' << valid << '\n' << std::flush;
            passed &= valid;
        };
        const auto heap_summary = [](const Vector<ID3D12Resource *> &resources)
        {
            String summary;
            for (auto *resource : resources)
            {
                if (!summary.empty()) summary += ';';
                if (resource == nullptr)
                {
                    summary += "null";
                    continue;
                }
                D3D12_HEAP_PROPERTIES heap{};
                const HRESULT result = resource->GetHeapProperties(&heap, nullptr);
                summary += SUCCEEDED(result) ? std::to_string(static_cast<u32>(heap.Type)) : "query-failed";
            }
            return summary;
        };
        const auto retirement_summary = [](const Vector<std::shared_ptr<std::atomic<bool>>> &retired)
        {
            String summary;
            for (const auto &resource_retired : retired)
            {
                if (!summary.empty()) summary += ';';
                summary += resource_retired->load(std::memory_order_acquire) ? '1' : '0';
            }
            return summary;
        };
        const auto write_buffer_detail = [&](const char *test, const char *stage, D3D12_HEAP_TYPE expected_heap,
                                             const Vector<ID3D12Resource *> &old_resources,
                                             const Vector<ID3D12Resource *> &new_resources, size_t tracker_states,
                                             size_t transitions, size_t barriers, bool replaced,
                                             const Vector<std::shared_ptr<std::atomic<bool>>> &retired, bool valid)
        {
            const bool old_retired = std::any_of(retired.begin(), retired.end(), [](const auto &state) { return state->load(std::memory_order_acquire); });
            buffer_details << test << ',' << stage << ',' << static_cast<u32>(expected_heap) << ','
                           << (old_retired ? "retired" : heap_summary(old_resources)) << ','
                           << heap_summary(new_resources) << ',' << old_resources.size() << ',' << tracker_states << ',' << transitions << ','
                           << barriers << ',' << replaced << ',' << retirement_summary(retired) << ',' << valid << '\n' << std::flush;
        };
        const auto validate_heap = [](ID3D12Resource *resource, D3D12_HEAP_TYPE expected)
        {
            D3D12_HEAP_PROPERTIES heap{};
            return resource != nullptr && SUCCEEDED(resource->GetHeapProperties(&heap, nullptr)) && heap.Type == expected;
        };
        const auto validate_owned_buffer = [&](const char *name, Render::GpuResource *wrapper, const auto &get_resources,
                                               const auto &replace, EResourceState state, D3D12_HEAP_TYPE heap_type,
                                               D3D12_HEAP_TYPE replacement_heap_type)
        {
            constexpr GUID kRetirementKey{0x1bd5b25a, 0x7e21, 0x42b7, {0x89, 0x15, 0x71, 0x3a, 0x6e, 0x18, 0x90, 0xc2}};
            const auto old_resources = get_resources();
            if (old_resources.empty()) return false;
            for (auto *resource : old_resources)
                if (resource == nullptr) return false;
            Vector<std::shared_ptr<std::atomic<bool>>> retired;
            retired.reserve(old_resources.size());
            bool valid = true;
            for (auto *resource : old_resources)
            {
                auto witness_state = std::make_shared<std::atomic<bool>>(false);
                auto *witness = new StateResourceRetirement(witness_state);
                const HRESULT attached = resource->SetPrivateDataInterface(kRetirementKey, witness);
                witness->Release();
                if (FAILED(attached)) return false;
                valid &= SUCCEEDED(attached) && validate_heap(resource, heap_type);
                retired.push_back(std::move(witness_state));
            }
            write_buffer_detail(name, "old-native-before-record", heap_type, old_resources, {}, 0u, 0u, 0u, false, retired, valid);

            auto old_recording = RHICommandBufferPool::Get(name);
            auto *old_command = static_cast<D3DCommandBuffer *>(old_recording.get());
            old_command->CaptureValidationBarriers(true);
            wrapper->RequireState(old_recording.get(), state);
            const u32 expected_old_states = heap_type == D3D12_HEAP_TYPE_UPLOAD ? 0u : static_cast<u32>(old_resources.size());
            const u32 expected_old_transitions = heap_type == D3D12_HEAP_TYPE_UPLOAD ? 0u : 1u;
            if (heap_type != D3D12_HEAP_TYPE_UPLOAD)
                wrapper->RequireState(old_recording.get(), EResourceState::kCopySource);
            const bool old_tracking_valid = old_command->StateTracker().States().size() == expected_old_states &&
                old_command->StateTracker().Transitions().size() == expected_old_transitions &&
                old_command->ValidationBarriers().size() == expected_old_states;
            valid &= old_tracking_valid;
            write_buffer_detail(name, "old-recorded", heap_type, old_resources, {}, old_command->StateTracker().States().size(),
                old_command->StateTracker().Transitions().size(), old_command->ValidationBarriers().size(), false, retired, old_tracking_valid);

            replace();
            auto &context = GraphicsContext::Get();
            context.WaitForGpu();
            const auto new_resources = get_resources();
            valid &= new_resources.size() == old_resources.size();
            bool replaced = new_resources.size() == old_resources.size();
            for (size_t index = 0u; index < (std::min)(new_resources.size(), old_resources.size()); ++index)
            {
                const bool item_replaced = new_resources[index] != old_resources[index];
                replaced &= item_replaced;
                valid &= item_replaced && validate_heap(new_resources[index], replacement_heap_type);
            }
            write_buffer_detail(name, "replacement-created", replacement_heap_type, old_resources, new_resources,
                old_command->StateTracker().States().size(), old_command->StateTracker().Transitions().size(),
                old_command->ValidationBarriers().size(), replaced, retired, replaced);
            for (const auto &witness_state : retired)
                valid &= !witness_state->load(std::memory_order_acquire);

            auto new_recording = RHICommandBufferPool::Get(name);
            auto *new_command = static_cast<D3DCommandBuffer *>(new_recording.get());
            new_command->CaptureValidationBarriers(true);
            wrapper->RequireState(new_recording.get(), state);
            const u32 expected_new_states = replacement_heap_type == D3D12_HEAP_TYPE_UPLOAD ? 0u : static_cast<u32>(new_resources.size());
            const u32 expected_new_transitions = replacement_heap_type == D3D12_HEAP_TYPE_UPLOAD ? 0u : 1u;
            if (replacement_heap_type != D3D12_HEAP_TYPE_UPLOAD)
                wrapper->RequireState(new_recording.get(), EResourceState::kCopySource);
            const bool new_tracking_valid = new_command->StateTracker().States().size() == expected_new_states &&
                new_command->StateTracker().Transitions().size() == expected_new_transitions &&
                new_command->ValidationBarriers().size() == expected_new_states;
            valid &= new_tracking_valid;
            write_buffer_detail(name, "new-recorded", replacement_heap_type, old_resources, new_resources,
                new_command->StateTracker().States().size(), new_command->StateTracker().Transitions().size(),
                new_command->ValidationBarriers().size(), replaced, retired, new_tracking_valid);
            new_command->FinishValidationRecording();
            new_recording->CancelRecording();
            RHICommandBufferPool::Release(new_recording);

            old_command->FinishValidationRecording();
            old_recording->CancelRecording();
            for (const auto &witness_state : retired)
                valid &= witness_state->load(std::memory_order_acquire);
            // The old native pointers may have retired above; do not query them after the witness fires.
            write_buffer_detail(name, "old-recording-released", heap_type, {}, new_resources,
                old_command->StateTracker().States().size(), old_command->StateTracker().Transitions().size(),
                old_command->ValidationBarriers().size(), replaced, retired, valid);
            RHICommandBufferPool::Release(old_recording);
            (void) name;
            return valid;
        };
        const auto validate_static_retention = [&](const char *name, Render::GpuResource *wrapper,
                                                   const Vector<ID3D12Resource *> &resources, EResourceState state,
                                                   const auto &release_owner)
        {
            constexpr GUID kRetirementKey{0x1bd5b25a, 0x7e21, 0x42b7, {0x89, 0x15, 0x71, 0x3a, 0x6e, 0x18, 0x90, 0xc2}};
            if (resources.empty()) return false;
            for (auto *resource : resources)
                if (resource == nullptr) return false;
            Vector<std::shared_ptr<std::atomic<bool>>> retired;
            retired.reserve(resources.size());
            bool valid = true;
            for (auto *resource : resources)
            {
                auto witness_state = std::make_shared<std::atomic<bool>>(false);
                auto *witness = new StateResourceRetirement(witness_state);
                const HRESULT attached = resource->SetPrivateDataInterface(kRetirementKey, witness);
                witness->Release();
                if (FAILED(attached)) return false;
                valid &= SUCCEEDED(attached) && validate_heap(resource, D3D12_HEAP_TYPE_DEFAULT);
                retired.push_back(std::move(witness_state));
            }
            write_buffer_detail(name, "static-old-native-before-record", D3D12_HEAP_TYPE_DEFAULT, resources, {}, 0u, 0u, 0u, false,
                retired, valid);
            auto recording = RHICommandBufferPool::Get(name);
            auto *command = static_cast<D3DCommandBuffer *>(recording.get());
            command->CaptureValidationBarriers(true);
            wrapper->RequireState(recording.get(), state);
            wrapper->RequireState(recording.get(), EResourceState::kCopySource);
            const bool tracking_valid = command->StateTracker().States().size() == resources.size() &&
                command->StateTracker().Transitions().size() == 1u &&
                command->ValidationBarriers().size() == resources.size();
            valid &= tracking_valid;
            write_buffer_detail(name, "static-old-recorded", D3D12_HEAP_TYPE_DEFAULT, resources, {},
                command->StateTracker().States().size(), command->StateTracker().Transitions().size(),
                command->ValidationBarriers().size(), false, retired, tracking_valid);

            release_owner();
            auto &context = GraphicsContext::Get();
            // Logical Release queues a request; EndFrame assigns its real submission Fence before registry collection.
            context.EndFrame();
            context.WaitForGpu();
            // Completed upload lists can still own this resource; release only available lists, leaving this active lease pinned.
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            GpuResourceRegistry::Get().Sync(context.GetFenceValueGPU());
            for (const auto &witness_state : retired)
                valid &= !witness_state->load(std::memory_order_acquire);
            write_buffer_detail(name, "static-owner-released", D3D12_HEAP_TYPE_DEFAULT, resources, {},
                command->StateTracker().States().size(), command->StateTracker().Transitions().size(),
                command->ValidationBarriers().size(), false, retired, valid);
            command->FinishValidationRecording();
            recording->CancelRecording();
            for (const auto &witness_state : retired)
                valid &= witness_state->load(std::memory_order_acquire);
            // The static owner's registry slot and command reference are both released; avoid querying stale raw pointers.
            write_buffer_detail(name, "static-recording-released", D3D12_HEAP_TYPE_DEFAULT, {}, {},
                command->StateTracker().States().size(), command->StateTracker().Transitions().size(),
                command->ValidationBarriers().size(), false, retired, valid);
            RHICommandBufferPool::Release(recording);
            return valid;
        };
        auto resource = CreateBaselineResource(device, 200u, false, D3D12_RESOURCE_STATE_GENERIC_READ);
        for (const bool same_list : {false, true})
        {
            const char *test = same_list ? "ST02" : "ST01";
            D3DQueueResourceStateTracker queue;
            queue.SetExternalState(resource, EResourceState::kGenericRead);
            auto actual = D3D12_RESOURCE_STATE_GENERIC_READ;
            bool valid = true;
            for (u32 list = 0u; list < (same_list ? 1u : 2u); ++list)
            {
                auto local = RHICommandBufferPool::Get(test), boundary = RHICommandBufferPool::Get(test);
                auto *cmd = static_cast<D3DCommandBuffer *>(local.get()), *prelude = static_cast<D3DCommandBuffer *>(boundary.get());
                cmd->CaptureValidationBarriers(true);
                prelude->CaptureValidationBarriers(true);
                cmd->RequireState(resource, list == 0u ? EResourceState::kPixelShaderResource : EResourceState::kUnorderedAccess);
                if (same_list) cmd->RequireState(resource, EResourceState::kUnorderedAccess);
                queue.ResolveInitialBarriers(*prelude, cmd->StateTracker());
                valid &= prelude->ValidationBarriers().size() == 1u && cmd->ValidationBarriers().size() == (same_list ? 1u : 0u);
                u32 sequence = 0u;
                for (const auto *barriers : {&prelude->ValidationBarriers(), &cmd->ValidationBarriers()})
                    for (const auto &barrier : *barriers)
                    {
                        const auto &transition = barrier.Transition;
                        const bool matches = transition.StateBefore == actual;
                        trace << test << ',' << list << ',' << sequence++ << ',' << resource._state_id._index << ",0,transition,"
                              << transition.StateBefore << ',' << transition.StateAfter << ',' << actual << ',' << matches << '\n';
                        valid &= matches;
                        actual = transition.StateAfter;
                    }
                queue.CommitFinalStates(cmd->StateTracker());
                valid &= D3DConvertUtils::FromALResState(queue.States().at(resource._state_id)._state) == actual;
                // Logical GenericRead oracle: deliberately not submitted, so implicit buffer decay cannot mask a mismatch.
                cmd->FinishValidationRecording();
                prelude->FinishValidationRecording();
                RHICommandBufferPool::Release(local);
                RHICommandBufferPool::Release(boundary);
            }
            check(test, valid);
        }
        for (const bool global : {false, true})
        {
            auto recording = RHICommandBufferPool::Get("ST09 ordering");
            auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
            cmd->CaptureValidationBarriers(true);
            cmd->BeginResourceBarrierBatch();
            cmd->RecordQueueTransition(resource, EResourceState::kCopyDest, EResourceState::kUnorderedAccess, kTotalSubRes);
            if (global) recording->UavBarrier();
            else cmd->UavBarrier(resource);
            cmd->RecordQueueTransition(resource, EResourceState::kUnorderedAccess, EResourceState::kCopySource, kTotalSubRes);
            cmd->EndResourceBarrierBatch();
            const auto &barriers = cmd->ValidationBarriers();
            const bool valid = barriers.size() == 3u && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[0].Transition.StateAfter == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
                barriers[1].Type == D3D12_RESOURCE_BARRIER_TYPE_UAV && barriers[2].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[2].Transition.StateBefore == D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            check(global ? "ST09-global" : "ST09-resource", valid);
            cmd->FinishValidationRecording();
            RHICommandBufferPool::Release(recording);
        }
        {
            auto recording = RHICommandBufferPool::Get("ST09 aliasing ordering");
            auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
            cmd->CaptureValidationBarriers(true);
            cmd->BeginResourceBarrierBatch();
            cmd->RecordQueueTransition(resource, EResourceState::kCopyDest, EResourceState::kUnorderedAccess, kTotalSubRes);
            cmd->AliasingBarrier({}, {});
            cmd->RecordQueueTransition(resource, EResourceState::kUnorderedAccess, EResourceState::kCopySource, kTotalSubRes);
            cmd->EndResourceBarrierBatch();
            const auto &barriers = cmd->ValidationBarriers();
            check("ST09-aliasing", barriers.size() == 3u && barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                barriers[1].Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING && barriers[2].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION);
            cmd->FinishValidationRecording();
            RHICommandBufferPool::Release(recording);
        }
        using S = EResourceState;
        check("ST04", CheckUavDispatch(device));
        for (const bool same_list : {false, true})
        {
            const char *test = same_list ? "ST02-native" : "ST01-native";
            auto texture = CreateBaselineResource(device, same_list ? 206u : 205u, true, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            static_cast<D3DContext &>(GraphicsContext::Get()).SetExternalState(texture, S::kAllShaderResource);
            D3DQueueResourceStateTracker queue;
            queue.SetExternalState(texture, S::kAllShaderResource);
            std::array<D3D12_RESOURCE_STATES, 4> physical;
            physical.fill(D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            const Vector<StateRequirement> requirements = same_list ? Vector<StateRequirement>{{S::kPixelShaderResource}, {S::kUnorderedAccess}}
                                                                    : Vector<StateRequirement>{{S::kPixelShaderResource}};
            const Vector<ResourceTransition> local = same_list ? Vector<ResourceTransition>{{S::kPixelShaderResource, S::kUnorderedAccess, 0u},
                {S::kPixelShaderResource, S::kUnorderedAccess, 1u}, {S::kPixelShaderResource, S::kUnorderedAccess, 2u},
                {S::kPixelShaderResource, S::kUnorderedAccess, 3u}}
                                                               : Vector<ResourceTransition>{};
            bool valid = CheckStateList(test, 0u, queue, texture, physical, requirements,
                {{S::kAllShaderResource, S::kPixelShaderResource, kTotalSubRes}}, local, trace, true);
            if (!same_list)
                valid &= CheckStateList(test, 1u, queue, texture, physical, {{S::kUnorderedAccess}},
                    {{S::kPixelShaderResource, S::kUnorderedAccess, kTotalSubRes}}, {}, trace, true);
            check(test, valid);
        }
        {
            D3DQueueResourceStateTracker queue;
            queue.SetExternalState(resource, S::kGenericRead);
            std::array<D3D12_RESOURCE_STATES, 4> physical;
            physical.fill(D3D12_RESOURCE_STATE_GENERIC_READ);
            check("ST03-local-wide", CheckStateList("ST03-local-wide", 0u, queue, resource, physical,
                {{S::kGenericRead}, {S::kPixelShaderResource}, {S::kNonPixelShaderResource}, {S::kAllShaderResource}, {S::kUnorderedAccess}},
                {}, {{S::kGenericRead, S::kUnorderedAccess, kTotalSubRes}}, trace));
            check("ST03-read-chain", CheckStateList("ST03-read-chain", 1u, queue, resource, physical,
                {{S::kPixelShaderResource}, {S::kNonPixelShaderResource}, {S::kAllShaderResource}},
                {{S::kUnorderedAccess, S::kPixelShaderResource, kTotalSubRes}},
                {{S::kPixelShaderResource, S::kNonPixelShaderResource, kTotalSubRes},
                 {S::kNonPixelShaderResource, S::kAllShaderResource, kTotalSubRes}}, trace));
        }
        {
            // Genuine mip/array texture, explicitly transitioned on DIRECT: no buffer decay in this oracle.
            auto texture = CreateBaselineResource(device, 201u, true);
            D3DQueueResourceStateTracker queue;
            std::array<D3D12_RESOURCE_STATES, 4> physical{};
            check("ST05-partial", CheckStateList("ST05-partial", 0u, queue, texture, physical, {{S::kCopyDest, 0u}},
                {{S::kCommon, S::kCopyDest, 0u}}, {}, trace, true));
            check("ST05-other-mip", CheckStateList("ST05-other-mip", 1u, queue, texture, physical, {{S::kPixelShaderResource, 1u}},
                {{S::kCommon, S::kPixelShaderResource, 1u}}, {}, trace, true));
            check("ST05-full", CheckStateList("ST05-full", 2u, queue, texture, physical, {{S::kAllShaderResource}},
                {{S::kCopyDest, S::kAllShaderResource, 0u}, {S::kPixelShaderResource, S::kAllShaderResource, 1u},
                 {S::kCommon, S::kAllShaderResource, 2u}, {S::kCommon, S::kAllShaderResource, 3u}}, {}, trace, true));
            check("ST05-partial-then-full", CheckStateList("ST05-partial-then-full", 3u, queue, texture, physical,
                {{S::kCopyDest, 0u}, {S::kAllShaderResource}}, {{S::kAllShaderResource, S::kCopyDest, 0u}},
                {{S::kCopyDest, S::kAllShaderResource, 0u}}, trace, true));
            check("ST05-full-then-partial", CheckStateList("ST05-full-then-partial", 4u, queue, texture, physical,
                {{S::kUnorderedAccess}, {S::kPixelShaderResource, 2u}},
                {{S::kAllShaderResource, S::kUnorderedAccess, 0u}, {S::kAllShaderResource, S::kUnorderedAccess, 1u},
                 {S::kAllShaderResource, S::kUnorderedAccess, 2u}, {S::kAllShaderResource, S::kUnorderedAccess, 3u}},
                {{S::kUnorderedAccess, S::kPixelShaderResource, 2u}}, trace, true));
            check("ST05-partial-entry", CheckStateList("ST05-partial-entry", 5u, queue, texture, physical,
                {{S::kCopyDest, 2u}}, {{S::kPixelShaderResource, S::kCopyDest, 2u}}, {}, trace, true));
        }
        {
            auto &context = GraphicsContext::Get();
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kAppend;
            desc._size = 256u;
            desc._element_size = sizeof(u32);
            desc._element_num = 64u;
            desc._is_random_write = true;
            auto buffer = GPUBuffer::CreateSync(desc, "ST07 main and counter");
            context.EndFrame(); context.WaitForGpu();
            auto *native = static_cast<D3DGPUBuffer *>(buffer.get());
            auto recording = RHICommandBufferPool::Get("ST07 counter identity");
            auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
            cmd->CaptureValidationBarriers(true);
            buffer->RequireState(recording.get(), S::kUnorderedAccess);
            const auto &main = native->Resource(), &counter = native->CounterResource();
            bool valid = main && counter && main.Get() != counter.Get() && main._state_id != counter._state_id && cmd->StateTracker().States().size() == 2u;
            cmd->RequireState(main, S::kCopySource);
            valid &= cmd->StateTracker().States().at(counter._state_id)._current_state._state == S::kUnorderedAccess &&
                cmd->StateTracker().States().at(main._state_id)._current_state._state == S::kCopySource;
            const auto &barriers = cmd->ValidationBarriers();
            valid &= barriers.size() == 1u && barriers.front().Transition.pResource == main.Get() &&
                barriers.front().Transition.StateBefore == D3D12_RESOURCE_STATE_UNORDERED_ACCESS &&
                barriers.front().Transition.StateAfter == D3D12_RESOURCE_STATE_COPY_SOURCE;
            context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
            check("ST07", valid);
            RHICommandBufferPool::Release(recording);
        }
        {
            auto &context = GraphicsContext::Get();
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kConstant;
            desc._size = 256u;
            desc._is_random_write = desc._is_create_srv = desc._is_create_uav = false;
            auto buffer = GPUBuffer::CreateSync(desc, "ST fixed Upload heap");
            context.EndFrame(); context.WaitForGpu();
            auto recording = RHICommandBufferPool::Get("ST fixed heap requests");
            buffer->RequireState(recording.get(), S::kPixelShaderResource);
            buffer->RequireState(recording.get(), S::kVertexAndConstantBuffer);
            auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
            D3D12_HEAP_PROPERTIES heap{};
            RequirePool(SUCCEEDED(static_cast<D3DGPUBuffer *>(buffer.get())->Resource()->GetHeapProperties(&heap, nullptr)), "Upload heap query failed");
            check("ST-HEAPS", heap.Type == D3D12_HEAP_TYPE_UPLOAD && cmd->StateTracker().States().empty());
            context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
            RHICommandBufferPool::Release(recording);
        }
        {
            auto &context = GraphicsContext::Get();
            const auto cube = Mesh::s_cube.lock();
            RequirePool(cube && cube->GetVertexBuffer(), "Owned-buffer fixture requires the built-in mesh layout");
            const auto layout = cube->GetVertexBuffer()->GetLayout();
            RequirePool(layout.GetStreamCount() > 1u && layout.GetStride(0u) == 12u && layout.GetStride(1u) != 0u,
                        "Owned-buffer fixture requires separate position and attribute streams");
            std::array<f32, 9u> positions{0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
            Vector<u8> attributes(3u * layout.GetStride(1u), 0u);
            std::array<u32, 6u> index_data{0u, 1u, 2u, 2u, 1u, 0u};
            bool valid = true;
            const auto make_vertex_buffer = [&](bool dynamic, const char *name)
            {
                auto vertex = VertexBuffer::Create(layout, name);
                vertex->EnableBindlessSRV(false);
                vertex->SetStream(reinterpret_cast<u8 *>(positions.data()), sizeof(positions), 0u, dynamic);
                vertex->SetStream(attributes.data(), static_cast<u32>(attributes.size()), 1u, dynamic);
                context.CreateResourceSync(vertex.get());
                context.WaitForGpu();
                return vertex;
            };
            const auto vertex_resources = [](const Ref<VertexBuffer> &vertex)
            {
                auto *native = static_cast<D3DVertexBuffer *>(vertex.get());
                return Vector<ID3D12Resource *>{native->NativeResource(0u).As<ID3D12Resource>(),
                                                native->NativeResource(1u).As<ID3D12Resource>()};
            };
            const auto reupload_vertex = [&](const Ref<VertexBuffer> &vertex, bool dynamic)
            {
                vertex->SetStream(reinterpret_cast<u8 *>(positions.data()), sizeof(positions), 0u, dynamic);
                vertex->SetStream(attributes.data(), static_cast<u32>(attributes.size()), 1u, dynamic);
                context.CreateResourceSync(vertex.get());
            };
            auto dynamic_vertex = make_vertex_buffer(true, "ST owned dynamic vertex streams");
            valid &= validate_owned_buffer("ST owned dynamic vertex streams", dynamic_vertex.get(),
                [&] { return vertex_resources(dynamic_vertex); }, [&] { reupload_vertex(dynamic_vertex, true); },
                S::kVertexAndConstantBuffer, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_TYPE_UPLOAD);
            auto switching_vertex = make_vertex_buffer(false, "ST owned vertex heap switch");
            valid &= validate_owned_buffer("ST owned vertex default-to-upload", switching_vertex.get(),
                [&] { return vertex_resources(switching_vertex); }, [&] { reupload_vertex(switching_vertex, true); },
                S::kVertexAndConstantBuffer, D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_TYPE_UPLOAD);
            valid &= validate_owned_buffer("ST owned vertex upload-to-default", switching_vertex.get(),
                [&] { return vertex_resources(switching_vertex); }, [&] { reupload_vertex(switching_vertex, false); },
                S::kVertexAndConstantBuffer, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_TYPE_DEFAULT);

            const auto make_index_buffer = [&](bool dynamic, const char *name)
            {
                auto index = IndexBuffer::Create(index_data.data(), static_cast<u32>(index_data.size()), name, dynamic);
                index->EnableBindlessSRV(false);
                context.CreateResourceSync(index.get());
                context.WaitForGpu();
                return index;
            };
            const auto index_resources = [](const Ref<IndexBuffer> &index)
            {
                auto *native = static_cast<D3DIndexBuffer *>(index.get());
                return Vector<ID3D12Resource *>{native->Resource().Get()};
            };
            auto dynamic_index = make_index_buffer(true, "ST owned dynamic index");
            valid &= validate_owned_buffer("ST owned dynamic index", dynamic_index.get(),
                [&] { return index_resources(dynamic_index); },
                [&]
                {
                    dynamic_index->Resize(12u);
                    context.EndFrame();
                }, S::kIndexBuffer, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_TYPE_UPLOAD);
            auto static_index = make_index_buffer(false, "ST owned static index");
            const auto static_index_native = index_resources(static_index);
            valid &= validate_static_retention("ST owned static index", static_index.get(), static_index_native,
                S::kIndexBuffer, [&] { static_index.reset(); });

            RHI::BufferDesc external_desc{sizeof(positions), RHI::EBufferUsage::kVertex | RHI::EBufferUsage::kCopySource,
                                          RHI::EMemoryUsage::kCpuUpload};
            auto external_stream = GPUBuffer::CreateSync(external_desc, "ST external GPU vertex stream");
            auto external_vertex = VertexBuffer::Create(layout,
                                                        "ST external GPU vertex wrapper");
            external_vertex->EnableBindlessSRV(false);
            external_vertex->SetGpuStream(external_stream.get(), sizeof(positions), 0u);
            context.CreateResourceSync(external_vertex.get());
            context.WaitForGpu();
            auto external_recording = RHICommandBufferPool::Get("ST external GPU stream forwarding");
            auto *external_command = static_cast<D3DCommandBuffer *>(external_recording.get());
            external_vertex->RequireState(external_recording.get(), S::kVertexAndConstantBuffer);
            valid &= validate_heap(external_stream->NativeResource().As<ID3D12Resource>(), D3D12_HEAP_TYPE_UPLOAD) &&
                external_command->StateTracker().States().empty() && external_command->ValidationBarriers().empty();
            external_command->FinishValidationRecording();
            external_recording->CancelRecording();
            RHICommandBufferPool::Release(external_recording);
            check("ST-BUFFER-OWNED", valid);
        }
        {
            const auto invalid = static_cast<S>(1u << 24u);
            auto invalid_resource = CreateBaselineResource(device, 208u, false, D3D12_RESOURCE_STATE_GENERIC_READ);
            auto first_recording = RHICommandBufferPool::Get("ST invalid state first use");
            auto *first_command = static_cast<D3DCommandBuffer *>(first_recording.get());
            first_command->CaptureValidationBarriers(true);
            bool first_rejected = false;
            try { first_command->RequireState(invalid_resource, invalid); }
            catch (const std::invalid_argument &) { first_rejected = true; }
            const bool first_clean = first_command->StateTracker().States().empty() && first_command->StateTracker().Transitions().empty() &&
                first_command->ValidationBarriers().empty();
            first_command->FinishValidationRecording();
            first_recording->CancelRecording();
            RHICommandBufferPool::Release(first_recording);
            check("ST-STATE-INVALID-FIRST", first_rejected && first_clean);

            auto satisfied_recording = RHICommandBufferPool::Get("ST invalid state already satisfied");
            auto *satisfied_command = static_cast<D3DCommandBuffer *>(satisfied_recording.get());
            satisfied_command->CaptureValidationBarriers(true);
            satisfied_command->RequireState(invalid_resource, S::kGenericRead);
            const auto &before_states = satisfied_command->StateTracker().States();
            const auto before_state_count = before_states.size();
            const auto before_transition_count = satisfied_command->StateTracker().Transitions().size();
            const auto before_barrier_count = satisfied_command->ValidationBarriers().size();
            const auto before_current_state = before_states.at(invalid_resource._state_id)._current_state._state;
            bool satisfied_rejected = false;
            try { satisfied_command->RequireState(invalid_resource, invalid); }
            catch (const std::invalid_argument &) { satisfied_rejected = true; }
            const auto &after_states = satisfied_command->StateTracker().States();
            const bool satisfied_clean = after_states.size() == before_state_count &&
                after_states.at(invalid_resource._state_id)._current_state._state == before_current_state &&
                satisfied_command->StateTracker().Transitions().size() == before_transition_count &&
                satisfied_command->ValidationBarriers().size() == before_barrier_count;
            satisfied_command->FinishValidationRecording();
            satisfied_recording->CancelRecording();
            RHICommandBufferPool::Release(satisfied_recording);
            check("ST-STATE-INVALID-SATISFIED", satisfied_rejected && satisfied_clean);
        }
        {
            D3DResourceStateTracker local;
            D3DQueueResourceStateTracker queue;
            local.RequireState({}, S::kCopyDest, kTotalSubRes);
            local.RequireState(resource, S::kCopyDest, resource._subresource_count);
            queue.SetExternalState({}, S::kCopyDest);
            queue.SetExternalState(resource, S::kCopyDest, resource._subresource_count);
            bool valid = local.States().empty() && local.Transitions().empty() && queue.States().empty();
            local.RequireState(resource, S::kPixelShaderResource, 0u);
            local.RequireState(resource, S::kPixelShaderResource, 0u);
            valid &= local.States().size() == 1u && local.Transitions().empty();
            check("ST10", valid);
        }
        {
            auto &context = GraphicsContext::Get();
            auto *window = Application::Get().GetWindowPtr();
            ResourceStateId previous{};
            bool valid = S::kCommon != S::kPresent && D3DConvertUtils::FromALResState(S::kPresent) == D3D12_RESOURCE_STATE_COMMON;
            for (u32 iteration = 0u; iteration < 2u; ++iteration)
            {
                auto recording = RHICommandBufferPool::Get("ST06 Present and resize");
                auto *cmd = static_cast<D3DCommandBuffer *>(recording.get());
                cmd->CaptureValidationBarriers(true);
                auto *backbuffer = RenderTexture::WindowBackBuffer(window);
                backbuffer->RequireState(recording.get(), S::kRenderTarget);
                backbuffer->RequireState(recording.get(), S::kPresent);
                const auto &states = cmd->StateTracker().States();
                const auto &barriers = cmd->ValidationBarriers();
                valid &= states.size() == 1u && barriers.size() == 1u &&
                    barriers.front().Transition.StateBefore == D3D12_RESOURCE_STATE_RENDER_TARGET &&
                    barriers.front().Transition.StateAfter == D3D12_RESOURCE_STATE_PRESENT;
                const auto current = states.begin()->first;
                if (iteration != 0u) valid &= current != previous;
                previous = current;
                context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
                RHICommandBufferPool::Release(recording);
                recording.reset();
                if (iteration == 0u)
                {
                    const auto path = directory / "resize";
                    std::filesystem::create_directories(path);
                    RunAsyncResize(2u, path);
                }
            }
            check("ST06", valid);
        }
        {
            // Upload/Readback stay in their fixed heap states. Real copy payloads also cover legal buffer decay.
            const auto path = directory / "submission";
            std::filesystem::create_directories(path);
            RunSubmissionBaseline(17u, 2u, path);
            check("ST08", true);
        }
        RequirePool(passed, "State correctness oracle failed; see state-cases.csv and ordered-barriers.csv");
        {
            // Keep the DXR gate strict, after independent supported probes so missing hardware does not hide their evidence.
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
            RequirePool(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
                options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED, "ST-AS requires a DXR-capable device");
            auto acceleration = CreateBaselineResource(device, 207u, false, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
            auto &context = GraphicsContext::Get();
            static_cast<D3DContext &>(context).SetExternalState(acceleration, S::kRaytracingAccelerationStructure);
            D3DQueueResourceStateTracker queue;
            queue.SetExternalState(acceleration, S::kRaytracingAccelerationStructure);
            std::array<D3D12_RESOURCE_STATES, 4> physical;
            physical.fill(D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
            check("ST-AS", CheckStateList("ST-AS", 0u, queue, acceleration, physical,
                {{S::kRaytracingAccelerationStructure}, {S::kRaytracingAccelerationStructure}}, {}, {}, trace, true));
            RequirePool(passed, "Acceleration structure state oracle failed");
        }
    }
#endif
}
