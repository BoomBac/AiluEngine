#pragma once

#include "Framework/Platform/Api.h"
#include <atomic>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <memory>
#include <wrl/client.h>

namespace Ailu::RHI::DX12
{
    using D3DDebugMessagePreservation = std::shared_ptr<std::atomic_bool>;

    // Exclusive tooling scope; create/finish at a serialized frame boundary. The lease survives context teardown.
    // Messages already stored at construction are outside the scope. Call Finish after waiting for GPU/producer completion.
    class AILU_API D3DDebugMessageCapture final
    {
    public:
        D3DDebugMessageCapture(ID3D12Device *device, D3DDebugMessagePreservation preservation,
                               D3D12MessageFunc callback, void *owner, bool force_polling = false);
        ~D3DDebugMessageCapture() noexcept;
        D3DDebugMessageCapture(const D3DDebugMessageCapture &) = delete;
        D3DDebugMessageCapture &operator=(const D3DDebugMessageCapture &) = delete;
        void Poll();
        void Finish();
        bool UsesCallback() const { return _callback_registered; }
        const char *Transport() const { return _used_callback ? "info_queue_callback" : "info_queue_poll"; }

    private:
        void Release() noexcept;
        Microsoft::WRL::ComPtr<ID3D12InfoQueue> _queue;
        Microsoft::WRL::ComPtr<ID3D12InfoQueue1> _callback_queue;
        D3DDebugMessagePreservation _preservation;
        D3D12MessageFunc _callback = nullptr;
        void *_owner = nullptr;
        UINT64 _next_message = 0u, _discarded = 0u, _old_limit = 0u;
        DWORD _cookie = 0u;
        bool _limit_changed = false, _callback_registered = false, _used_callback = false, _active = false;
    };
}
