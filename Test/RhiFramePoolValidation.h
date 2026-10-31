#pragma once
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace Ailu::Tests
{
    inline void RequirePool(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    // The watchdog only releases a stuck queue. Correctness is decided by the actual context fence, never by elapsed frames/time.
    class QueueGate final
    {
    public:
        QueueGate(ID3D12Device *device, ID3D12CommandQueue *queue)
        {
            RequirePool(SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence))), "Gate fence creation failed");
            _watchdog = std::thread(
                    [this]
                    {
                        std::unique_lock lock(_mutex);
                        if (!_condition.wait_for(lock, std::chrono::seconds(10), [this] { return _released; }))
                        {
                            _expired = true;
                            _fence->Signal(1u);
                        }
                    });
            if (FAILED(queue->Wait(_fence.Get(), 1u)))
            {
                Release();
                _watchdog.join();
                throw std::runtime_error("Queue gate wait failed");
            }
        }
        ~QueueGate()
        {
            Release();
            _watchdog.join();
        }
        void Release()
        {
            std::lock_guard lock(_mutex);
            _fence->Signal(1u);
            _released = true;
            _condition.notify_one();
        }
        bool Expired() const { return _expired.load(); }

    private:
        Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
        std::mutex _mutex;
        std::condition_variable _condition;
        std::thread _watchdog;
        bool _released = false;
        std::atomic<bool> _expired{false};
    };

    inline Microsoft::WRL::ComPtr<ID3D12Resource> CreateCpuBuffer(ID3D12Device *device, D3D12_HEAP_TYPE heap_type)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = heap_type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = 256u;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1u;
        desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        const auto state = heap_type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer))),
                    "Fixture CPU buffer creation failed");
        return buffer;
    }

    inline void RunFramePool(u32 seed, u32 iterations, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        auto &pool = FrameResourceManager::Get();
        BufferDesc buffer_desc;
        buffer_desc._size = 256u;
        buffer_desc._element_num = 64u;
        buffer_desc._element_size = 4u;
        buffer_desc._target = EGPUBufferTarget::kStructured;
        TextureDesc texture_desc(8u, 8u, ERenderTargetFormat::kRGBAFloat);
        auto upload = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD);
        auto readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        u32 *pixels = nullptr;
        const D3D12_RANGE no_read{0u, 0u};
        RequirePool(SUCCEEDED(upload->Map(0u, &no_read, reinterpret_cast<void **>(&pixels))), "Upload map failed");
        for (u32 index = 0u; index < 64u; ++index) pixels[index] = seed + index;
        upload->Unmap(0u, nullptr);
        std::ofstream observations(directory / "pool-observations.csv");
        observations << "iteration,submitted,blocked_completed,retired_completed,old_buffer,new_buffer,reused_buffer,old_texture,new_texture,reused_texture\n";
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            // Unique specs keep an older completed candidate from obscuring this iteration's eventual reuse assertion.
            buffer_desc._element_num = 64u + iteration;
            buffer_desc._size = buffer_desc._element_num * 4u;
            texture_desc._width = 8u + iteration;
            pool.NewFrame();
            const auto buffer = pool.AllocBuffer(buffer_desc);
            const auto texture = pool.AllocTexture(texture_desc);
            // Drain uploads before blocking the context queue, so resource creation cannot wait behind the gate.
            context.EndFrame();
            context.WaitForGpu();
            {
                QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
                auto cmd = CommandBufferPool::Get("FramePoolInFlight");
                cmd->SetRenderTarget(static_cast<RenderTexture *>(texture._res));
                cmd->ClearRenderTarget(Color(.25f, .5f, .75f, 1.f));
                cmd->RequireState(buffer._res, EResourceState::kCopyDest);
                auto *native_buffer = buffer._res->NativeResource().As<ID3D12Resource>();
                cmd->RecordNativeCallback(
                        [upload, native_buffer](RHICommandBuffer *rhi)
                        { static_cast<RHI::DX12::D3DCommandBuffer *>(rhi)->NativeCmdList()->CopyBufferRegion(native_buffer, 0u, upload.Get(), 0u, 256u); });
                cmd->RequireState(buffer._res, EResourceState::kCopySource);
                cmd->RecordNativeCallback(
                        [readback, native_buffer](RHICommandBuffer *rhi)
                        { static_cast<RHI::DX12::D3DCommandBuffer *>(rhi)->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, native_buffer, 0u, 256u); });
                context.ExecuteCommandBufferSync(cmd);
                CommandBufferPool::Release(cmd);
                const u64 submitted = context.GetFenceValueCPU();
                pool.FreeBuffer(buffer);
                pool.FreeTexture(texture);
                pool.NewFrame();
                const auto next_buffer = pool.AllocBuffer(buffer_desc);
                const auto next_texture = pool.AllocTexture(texture_desc);
                const u64 blocked_completed = context.GetFenceValueGPU();
                RequirePool(!gate.Expired() && blocked_completed < submitted, "Fixture did not retain an in-flight submission");
                RequirePool(next_buffer._res != buffer._res && next_texture._res != texture._res, "Pool reused a resource before GPU completion");
                gate.Release();
                context.WaitForFence(submitted);
                RequirePool(!gate.Expired(), "Queue gate watchdog expired");
                for (u32 slot = 1u; slot < FrameResourceManager::kFrameResourceSlotCount; ++slot) pool.NewFrame();
                const auto reused_buffer = pool.AllocBuffer(buffer_desc);
                const auto reused_texture = pool.AllocTexture(texture_desc);
                RequirePool(reused_buffer._res == buffer._res && reused_texture._res == texture._res, "Completed resources did not return to the pool");
                const D3D12_RANGE read_range{0u, 256u};
                RequirePool(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&pixels))), "Readback map failed");
                bool correct = true;
                for (u32 index = 0u; index < 64u; ++index) correct &= pixels[index] == seed + index;
                readback->Unmap(0u, &no_read);
                RequirePool(correct, "In-flight buffer copy result mismatch");
                observations << iteration << ',' << submitted << ',' << blocked_completed << ',' << context.GetFenceValueGPU() << ',' << buffer._res->ID()
                             << ',' << next_buffer._res->ID() << ',' << reused_buffer._res->ID() << ',' << texture._res->ID() << ',' << next_texture._res->ID()
                             << ',' << reused_texture._res->ID() << '\n'
                             << std::flush;
                pool.FreeBuffer(next_buffer);
                pool.FreeBuffer(reused_buffer);
                pool.FreeTexture(next_texture);
                pool.FreeTexture(reused_texture);
            }
            context.EndFrame();
            pool.FrameCleanup();
        }
#else
        throw std::runtime_error("FRAME-POOL requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
