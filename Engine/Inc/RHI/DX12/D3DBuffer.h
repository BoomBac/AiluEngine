#pragma once
#ifndef __D3DBUFFER_H__
#define __D3DBUFFER_H__
#include "Render/Buffer.h"

#include "D3DResource.h"
#include "DescriptorManager.h"
#include "RHI/DX12/GPUResourceManager.h"
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>


namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    class D3DGPUBuffer : public Render::GPUBuffer
    {
    public:
        D3DGPUBuffer(const Render::BufferCreateDesc &desc);
        AILU_API D3DGPUBuffer(const RHI::BufferDesc &desc);
        D3DResource ApplyUploadVersion(const Render::BufferDataVersion &version) const;
		~D3DGPUBuffer();
		void Name(const String &name) final;
		ID3D12Resource *GetD3DResource() const { return _p_d3d_res.Get(); }
        AILU_API D3D12_GPU_VIRTUAL_ADDRESS GetGPUVirtualAddress(const class D3DCommandBuffer *command = nullptr) const;
        AILU_API RHI::ViewHandle GetOrCreateBufferView(const RHI::BufferViewDesc &desc, Render::GPUBuffer *counter = nullptr) final;
        [[nodiscard]] AILU_API bool IsBufferViewValid(RHI::ViewHandle handle) const final;
        AILU_API bool TryGetBufferViewDesc(RHI::ViewHandle handle, RHI::BufferViewDesc &desc) const final;
        AILU_API void BindBufferView(Render::RHICommandBuffer *command, RHI::ViewHandle handle, const Render::BindParams &params) final;
        AILU_API void BindRootConstantBufferView(Render::RHICommandBuffer *command, RHI::ViewHandle handle, const Render::BindParams &params);
        AILU_API const GPUVisibleDescriptorAllocation &GetBufferViewDescriptor(RHI::ViewHandle handle) const;
        [[nodiscard]] AILU_API size_t GetBufferViewCount() const;
#if defined(_DEBUG)
        // Test-only: caller must keep resource recreation and GPU recording quiescent.
        AILU_API void DebugForceBufferViewHashCollisions(bool enabled);
#endif
		void ReadBack(u8 *dst, u32 size) final;
		void ReadBackAsync(u8 *dst, u32 size, std::function<void()> on_complete);
		void GetCounter(std::function<void(u32)> callback) final;
		void SetCounter(u32 counter) final;
		ID3D12Resource* GetCounterBuffer() { return _counter_buffer.Get(); }
		const D3DResource &Resource() const { return _p_d3d_res; }
		const D3DResource &CounterResource() const { return _counter_buffer; }
		void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
		void UavBarrier(Render::RHICommandBuffer *rhi_cmd) final;
        // Base allocation for discovery/debug. Recorded CPU-upload versions are resolved through their command list.
		Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _p_d3d_res.Get()}; }
	protected:
                bool IsPhysicalResourceCreated() const final { return static_cast<bool>(_p_d3d_res); }
	public:
		D3DResource _p_d3d_res;
		D3DResource _counter_buffer;
	private:
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
    private:
        struct BufferViewEntry
        {
            RHI::BufferViewDesc _desc;
            RHI::ViewHandle _handle;
            D3DResource _resource;
            D3DResource _counter;
            GPUVisibleDescriptorAllocation _allocation;
        };
        RHI::ViewHandle GetOrCreateBufferViewInternal(const RHI::BufferViewDesc &desc, const D3DResource &counter,
                                                     const RHI::BufferDesc *counter_desc);
        RHI::BufferViewDesc DefaultBufferViewDesc(bool storage) const;
        void ClearBufferViews();
        const BufferViewEntry *FindBufferView(RHI::ViewHandle handle) const;
        void BindBufferViewImpl(Render::RHICommandBuffer *command, RHI::ViewHandle handle, const Render::BindParams &params, bool root_constant_buffer);
        mutable std::mutex _view_mutex;
        std::vector<std::unique_ptr<BufferViewEntry>> _views;
        std::unordered_map<size_t, std::vector<size_t>> _view_buckets;
#if defined(_DEBUG)
        bool _force_view_hash_collisions = false;
#endif
        D3D12_GPU_VIRTUAL_ADDRESS _gpu_ptr;
        void *_mapped_data = nullptr;
    };

	class D3DVertexBuffer : public Render::VertexBuffer
	{
	public:
		D3DVertexBuffer(Render::VertexBufferLayout layout);
		~D3DVertexBuffer();
		void Name(const String& name) final;
		void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
		Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _vertex_buffers.empty() ? nullptr : _vertex_buffers[0].Get()}; }
        void BindSnapshot(Render::RHICommandBuffer *command, const Render::BindParams &params,
                          const Render::VertexBufferBindingSnapshot &snapshot) final;
        void RequireStateSnapshot(Render::RHICommandBuffer *command, Render::EResourceState state,
                                  const Render::VertexBufferBindingSnapshot &snapshot, u32 sub_res = Render::kTotalSubRes) final;
		Render::NativeHandle NativeResource(u16 stream_idx) { return {Render::RendererAPI::ERenderAPI::kDirectX12, _vertex_buffers.empty() ? nullptr : _vertex_buffers[stream_idx].Get()}; }
	private:
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
	private:
		Vector<D3DResource> _vertex_buffers;
        Ref<const Render::GeometryNativeBindings> CaptureNativeBindings() const final;
		Vector<D3D12_HEAP_TYPE> _vertex_buffer_heap_types;
		Vector<D3D12_VERTEX_BUFFER_VIEW> _buffer_views;
	};

	class D3DIndexBuffer : public Render::IndexBuffer
	{
	public:
		D3DIndexBuffer(u32* indices, u32 count,bool is_dynamic);
		~D3DIndexBuffer() final;
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
		void Name(const String& name) final;
        void Resize(u32 new_size) final;
        void BindSnapshot(Render::RHICommandBuffer *command, const Render::BindParams &params,
                          const Render::IndexBufferBindingSnapshot &snapshot) final;
        void RequireStateSnapshot(Render::RHICommandBuffer *command, Render::EResourceState state,
                                  const Render::IndexBufferBindingSnapshot &snapshot) final;
		void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
		Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _index_buf.Get()}; }
		const D3DResource &Resource() const { return _index_buf; }
	private:
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
	private:
		D3DResource _index_buf;
        Ref<const Render::GeometryNativeBindings> CaptureNativeBindings() const final;
		D3D12_HEAP_TYPE _index_heap_type{};
		D3D12_INDEX_BUFFER_VIEW _index_buf_view;
	};

	class D3DConstantBuffer : public Render::ConstantBuffer
	{
	public:
		AILU_API D3DConstantBuffer(u32 size);
		AILU_API ~D3DConstantBuffer() override;
        void Reset() final;
		Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _alloc.NativeResource()}; }
	private:
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
	private:
        bool IsStorageAvailableForReuse() const final { return _alloc.IsExclusivelyOwned(); }
        GpuResourceManager::Allocation _alloc;
	};
}
#endif // !D3DBUFFER_H__

