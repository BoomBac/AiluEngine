#pragma once
#include "RhiFramePoolValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include <array>
#include <cstring>
#include <malloc.h>
namespace Ailu::Tests
{
    class BufferNativeRetirement final : public IUnknown
    {
    public:
        explicit BufferNativeRetirement(std::shared_ptr<std::atomic<bool>> retired) : _retired(std::move(retired)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **result) final
        {
            if (!result) return E_POINTER;
            *result = id == __uuidof(IUnknown) ? static_cast<IUnknown *>(this) : nullptr;
            if (!*result) return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() final { return ++_references; }
        ULONG STDMETHODCALLTYPE Release() final
        {
            const auto references = --_references;
            if (!references) { *_retired = true; delete this; }
            return references;
        }
    private:
        std::atomic<ULONG> _references{1};
        std::shared_ptr<std::atomic<bool>> _retired;
    };
    inline void RunBufferDynamicValidation(const std::filesystem::path &output)
    {
        namespace dx = RHI::DX12;
        auto &context = Render::GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        std::ofstream observations(output / "buffer-dynamic.csv");
        observations << "case,checks,result\n";
        u32 checks = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto verify = [&](ID3D12Resource *resource, const void *expected, u32 size, D3D12_HEAP_TYPE expected_heap, const char *name)
        {
            D3D12_HEAP_PROPERTIES heap{};
            check(SUCCEEDED(resource->GetHeapProperties(&heap, nullptr)) && heap.Type == expected_heap, "wrapper-selects-required-native-heap");
            std::array<u8, 128> actual{};
            if (heap.Type == D3D12_HEAP_TYPE_DEFAULT) native_context.ReadBack(dx::D3DResource(resource), actual.data(), size);
            else
            {
                void *mapped = nullptr;
                const D3D12_RANGE range{0, size}, no_write{};
                check(SUCCEEDED(resource->Map(0, &range, &mapped)), "dynamic-upload-map");
                std::memcpy(actual.data(), mapped, size);
                resource->Unmap(0, &no_write);
            }
            check(std::memcmp(actual.data(), expected, size) == 0, name);
        };
        const std::array<u32, 6> expected{17, 29, 43, 71, 89, 113};
        auto indices = Render::IndexBuffer::Create(const_cast<u32 *>(expected.data()), expected.size(), "M8 dynamic indices", true);
        indices->EnableBindlessSRV(false);
        const auto cube = Render::Mesh::s_cube.lock();
        check(cube && cube->GetVertexBuffer(), "fixture-reuses-existing-vertex-layout");
        const auto layout = cube->GetVertexBuffer()->GetLayout();
        check(layout.GetStride(0) == 12, "fixture-position-stream-has-12-byte-stride");
        auto vertices = Render::VertexBuffer::Create(layout, "M8 dynamic vertices");
        vertices->EnableBindlessSRV(false);
        vertices->SetStream(reinterpret_cast<u8 *>(const_cast<u32 *>(expected.data())), sizeof(expected), 0, true);
        context.CreateResourceSync(indices.get());
        context.CreateResourceSync(vertices.get());
        context.WaitForGpu();
        verify(indices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_UPLOAD, "dynamic-index-initial-data");
        verify(vertices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_UPLOAD, "dynamic-vertex-initial-data");
        context.CreateResourceSync(vertices.get());
        context.CreateResourceSync(indices.get());
        context.WaitForGpu();
        verify(vertices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_UPLOAD, "dynamic-vertex-reapply-data");
        verify(indices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_UPLOAD, "dynamic-index-reapply-data");
        for (auto *wrapper : {static_cast<Render::GpuResource *>(indices.get()), static_cast<Render::GpuResource *>(vertices.get())})
        {
            const auto retired = std::make_shared<std::atomic<bool>>(false);
            auto *old_native = wrapper->NativeResource().As<ID3D12Resource>();
            constexpr GUID kRetirementKey{0x7f3dec67, 0x47d5, 0x4417, {0x8c, 0x15, 0x12, 0x61, 0x37, 0xb5, 0x4a, 0xd2}};
            auto *witness = new BufferNativeRetirement(retired);
            const auto attached = old_native->SetPrivateDataInterface(kRetirementKey, witness);
            witness->Release();
            check(SUCCEEDED(attached), "native-retirement-witness-attached");
            auto readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
            auto command = Render::RHICommandBufferPool::Get("M8 dynamic old-native retention");
            auto *native_command = static_cast<dx::D3DCommandBuffer *>(command.get());
            wrapper->RequireState(command.get(), Render::EResourceState::kCopySource);
            native_command->RetainResource(readback.Get());
            native_command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0, old_native, 0, sizeof(expected));
            {
                QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
                const auto submitted = context.ExecuteRHICommandBuffers({command.get()});
                context.CreateResourceSync(wrapper);
                check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "dynamic-rebuild-keeps-actual-queue-inflight");
                check(!retired->load() && wrapper->NativeResource().As<ID3D12Resource>() != old_native, "old-native-retained-after-wrapper-rebuild");
                gate.Release();
                context.WaitForGpu();
                check(!gate.Expired(), "dynamic-queue-gate-watchdog-not-used");
            }
            verify(readback.Get(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_READBACK, "inflight-old-native-copy-content");
            command->ReleaseTrackedResources();
            check(retired->load(), "old-native-retires-after-exact-fence-reference-release");
            Render::RHICommandBufferPool::Release(command);
            verify(wrapper->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_UPLOAD,
                   "rebuilt-wrapper-preserves-old-prefix");
        }
        indices->Resize(12);
        check(indices->GetSize() >= 48, "index-grow-staging-covers-published-12-index-capacity");
        indices->Resize(20);
        check(indices->GetSize() >= 80, "consecutive-index-grow-staging-covers-published-20-index-capacity");
        std::array<u32, 20> grown_expected{};
        std::memcpy(grown_expected.data(), expected.data(), sizeof(expected));
        grown_expected[19] = 0x13579bdfu;
        indices->SetData(reinterpret_cast<u8 *>(grown_expected.data()), sizeof(grown_expected));
        context.EndFrame();
        context.WaitForGpu();
        verify(indices->NativeResource().As<ID3D12Resource>(), grown_expected.data(), sizeof(grown_expected), D3D12_HEAP_TYPE_UPLOAD,
               "consecutive-index-grow-preserves-prefix-zero-tail-and-cpu-end-write");
        std::array<u32, 20> grown_actual{};
        native_context.ReadBack(dx::D3DResource(indices->NativeResource().As<ID3D12Resource>()),
                               reinterpret_cast<u8 *>(grown_actual.data()), sizeof(grown_actual));
        check(grown_actual == grown_expected, "consecutive-index-grow-exact-80-byte-gpu-copy-readback");
        indices->Resize(2);
        context.EndFrame();
        context.WaitForGpu();
        verify(indices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(u32) * 2, D3D12_HEAP_TYPE_UPLOAD,
               "index-shrink-preserves-minimum-old-bytes");
        auto static_indices = Render::IndexBuffer::Create(const_cast<u32 *>(expected.data()), expected.size(), "M8 static indices", false);
        static_indices->EnableBindlessSRV(false);
        auto static_vertices = Render::VertexBuffer::Create(layout, "M8 static vertices");
        static_vertices->EnableBindlessSRV(false);
        static_vertices->SetStream(reinterpret_cast<u8 *>(const_cast<u32 *>(expected.data())), sizeof(expected), 0, false);
        context.CreateResourceSync(static_indices.get());
        context.CreateResourceSync(static_vertices.get());
        context.WaitForGpu();
        verify(static_indices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_DEFAULT,
               "static-index-default-upload-readback");
        verify(static_vertices->NativeResource().As<ID3D12Resource>(), expected.data(), sizeof(expected), D3D12_HEAP_TYPE_DEFAULT,
               "static-vertex-default-upload-readback");
        std::ofstream(output / "buffer-dynamic.json") << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"gated_rebuilds\":2}\n";
    }
}
