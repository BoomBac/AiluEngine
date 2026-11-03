#include "RHI/DX12/D3DDebugMessageCapture.h"
#include <limits>
#include <stdexcept>
#include <vector>

namespace Ailu::RHI::DX12
{
    namespace
    {
        void Require(bool condition, const char *message)
        {
            if (!condition) throw std::runtime_error(message);
        }
        void RequireUnfilteredRetrieval(ID3D12InfoQueue *queue)
        {
            SIZE_T size = 0u;
            Require(SUCCEEDED(queue->GetRetrievalFilter(nullptr, &size)), "Debug message retrieval filter query failed");
            Require(size >= sizeof(D3D12_INFO_QUEUE_FILTER), "Debug message queue returned no usable retrieval filter; evidence unavailable");
            std::vector<unsigned char> bytes(size);
            auto *filter = reinterpret_cast<D3D12_INFO_QUEUE_FILTER *>(bytes.data());
            Require(SUCCEEDED(queue->GetRetrievalFilter(filter, &size)), "Debug message retrieval filter query failed");
            Require(size >= sizeof(D3D12_INFO_QUEUE_FILTER) && size <= bytes.size(), "Debug message retrieval filter response is incomplete");
            const auto &allow = filter->AllowList;
            const auto &deny = filter->DenyList;
            Require(allow.NumCategories == 0u && allow.NumSeverities == 0u && allow.NumIDs == 0u &&
                    deny.NumCategories == 0u && deny.NumSeverities == 0u && deny.NumIDs == 0u,
                    "Debug message retrieval filter hides stored messages");
        }
    }

    D3DDebugMessageCapture::D3DDebugMessageCapture(ID3D12Device *device, D3DDebugMessagePreservation preservation,
                                                 D3D12MessageFunc callback, void *owner, bool force_polling)
        : _preservation(std::move(preservation)), _callback(callback), _owner(owner)
    {
        Require(device != nullptr && _preservation != nullptr && callback != nullptr, "Invalid debug message capture arguments");
        bool expected = false;
        Require(_preservation->compare_exchange_strong(expected, true), "Another debug message capture is active");
        _active = true;
        try
        {
            Require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&_queue))), "D3D12 debug message queue unavailable");
            RequireUnfilteredRetrieval(_queue.Get());
            _old_limit = _queue->GetMessageCountLimit();
            Require(SUCCEEDED(_queue->SetMessageCountLimit((std::numeric_limits<UINT64>::max)())), "Debug message queue limit change failed");
            _limit_changed = true;
            _next_message = _queue->GetNumStoredMessages();
            _discarded = _queue->GetNumMessagesDiscardedByMessageCountLimit();
            if (!force_polling && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&_callback_queue))))
            {
                _callback_registered = SUCCEEDED(_callback_queue->RegisterMessageCallback(
                        callback, D3D12_MESSAGE_CALLBACK_FLAG_NONE, owner, &_cookie));
            }
            _used_callback = _callback_registered;
        }
        catch (...)
        {
            Release();
            throw;
        }
    }

    D3DDebugMessageCapture::~D3DDebugMessageCapture() noexcept
    {
        // Callers explicitly Finish before publishing results; destructor only guarantees cleanup during exception unwinding.
        Release();
    }

    void D3DDebugMessageCapture::Poll()
    {
        if (!_active) return;
        const auto stored = _queue->GetNumStoredMessages();
        Require(stored >= _next_message, "Debug message queue was cleared during capture");
        Require(_queue->GetNumMessagesDiscardedByMessageCountLimit() == _discarded, "Debug message queue overflow during capture");
        RequireUnfilteredRetrieval(_queue.Get());
        if (_callback_registered) return;
        std::vector<unsigned char> bytes;
        for (; _next_message < stored; ++_next_message)
        {
            SIZE_T size = 0u;
            Require(SUCCEEDED(_queue->GetMessage(_next_message, nullptr, &size)) && size >= sizeof(D3D12_MESSAGE),
                    "Debug message size query failed");
            bytes.resize(size);
            auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
            Require(SUCCEEDED(_queue->GetMessage(_next_message, message, &size)), "Debug message retrieval failed");
            _callback(message->Category, message->Severity, message->ID, message->pDescription, _owner);
        }
    }

    void D3DDebugMessageCapture::Finish()
    {
        try { Poll(); }
        catch (...) { Release(); throw; }
        Release();
    }

    void D3DDebugMessageCapture::Release() noexcept
    {
        if (!_active) return;
        if (_callback_registered) _callback_queue->UnregisterMessageCallback(_cookie);
        _callback_registered = false;
        if (_limit_changed) _queue->SetMessageCountLimit(_old_limit);
        _preservation->store(false);
        _active = false;
    }
}
