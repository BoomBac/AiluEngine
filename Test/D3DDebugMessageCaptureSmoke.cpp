#include "RHI/DX12/D3DDebugMessageCapture.h"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "advapi32.lib")

using Microsoft::WRL::ComPtr;
using namespace Ailu::RHI::DX12;

namespace
{
    void CheckHr(HRESULT result, const char *operation)
    {
        if (FAILED(result)) throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct Results
    {
        std::ofstream _stream;
        unsigned _checks = 0, _failures = 0;
        bool _callback_exercised = false;

        void Check(bool condition, const char *name)
        {
            ++_checks;
            if (!condition) ++_failures;
            _stream << (condition ? "PASS " : "FAIL ") << name << '\n' << std::flush;
        }
    };

    struct RecordedMessage
    {
        D3D12_MESSAGE_SEVERITY _severity;
        std::string _description;
    };

    struct Recorder
    {
        std::mutex _mutex;
        std::vector<RecordedMessage> _messages;

        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID, LPCSTR description, void *owner)
        {
            auto &recorder = *static_cast<Recorder *>(owner);
            std::lock_guard lock(recorder._mutex);
            recorder._messages.push_back({severity, description != nullptr ? description : ""});
        }

        unsigned Count(const std::string &description, D3D12_MESSAGE_SEVERITY severity)
        {
            std::lock_guard lock(_mutex);
            return static_cast<unsigned>(std::count_if(_messages.begin(), _messages.end(), [&](const auto &message)
            {
                return message._description.find(description) != std::string::npos && message._severity == severity;
            }));
        }
    };

    void AddMessage(ID3D12InfoQueue *queue, D3D12_MESSAGE_SEVERITY severity, const std::string &description)
    {
        CheckHr(queue->AddApplicationMessage(severity, description.c_str()), "AddApplicationMessage");
    }

    void LoadRenderDocForUnavailableQueueTest()
    {
        wchar_t library_path[32768]{};
        DWORD path_bytes = sizeof(library_path);
        const auto result = RegGetValueW(HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Classes\\CLSID\\{5D6BF029-A6BA-417A-8523-120492B1DCE3}\\InprocServer32", nullptr,
            RRF_RT_REG_SZ, nullptr, library_path, &path_bytes);
        if (result != ERROR_SUCCESS) throw std::runtime_error("Registered RenderDoc library is unavailable");
        // RenderDoc installs process-wide hooks; retain the module through process teardown, as the Editor does.
        if (LoadLibraryW(library_path) == nullptr) throw std::runtime_error("Registered RenderDoc library could not be loaded");
        std::wcout << L"RENDERDOC_DLL " << library_path << L'\n';
    }

    void RunUnavailableQueueTest(ID3D12Device *device, ID3D12InfoQueue *queue, Results &results)
    {
        SIZE_T filter_size = 0u;
        const HRESULT query_result = queue->GetRetrievalFilter(nullptr, &filter_size);
        results._stream << "RENDERDOC_RETRIEVAL_FILTER hr=" << static_cast<unsigned long>(query_result) << " bytes=" << filter_size << '\n';
        results.Check(SUCCEEDED(query_result) && filter_size == 0u, "real RenderDoc dummy queue returns success without a retrieval filter");
        const auto original_limit = queue->GetMessageCountLimit();
        auto preservation = std::make_shared<std::atomic_bool>(false);
        Recorder recorder;
        bool rejected = false;
        try { D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, true); }
        catch (const std::runtime_error &error)
        {
            results._stream << "EXPECTED_UNAVAILABLE " << error.what() << '\n';
            rejected = std::string(error.what()).find("evidence unavailable") != std::string::npos;
        }
        results.Check(rejected, "unusable real queue throws an explicit evidence-unavailable error instead of reporting zero errors");
        results.Check(!preservation->load(), "unavailable queue construction releases preservation");
        results.Check(queue->GetMessageCountLimit() == original_limit, "unavailable queue rejection preserves its original message limit");
    }

    void ConfigureStorageForInjection(ID3D12InfoQueue *queue, Results &results)
    {
        SIZE_T filter_size = 0;
        CheckHr(queue->GetStorageFilter(nullptr, &filter_size), "GetStorageFilter(size)");
        std::vector<unsigned char> bytes(filter_size);
        auto *filter = reinterpret_cast<D3D12_INFO_QUEUE_FILTER *>(bytes.data());
        CheckHr(queue->GetStorageFilter(filter, &filter_size), "GetStorageFilter(content)");
        results._stream << "ORIGINAL_STORAGE_FILTER allow_categories=" << filter->AllowList.NumCategories
            << " allow_severities=" << filter->AllowList.NumSeverities << " allow_ids=" << filter->AllowList.NumIDs
            << " deny_categories=" << filter->DenyList.NumCategories << " deny_severities=" << filter->DenyList.NumSeverities
            << " deny_ids=" << filter->DenyList.NumIDs << '\n';
        for (UINT index = 0; index < filter->DenyList.NumSeverities; ++index)
            results._stream << "ORIGINAL_STORAGE_DENIED_SEVERITY " << static_cast<unsigned>(filter->DenyList.pSeverityList[index]) << '\n';
        const auto count_before = queue->GetNumStoredMessages();
        const auto denied_before = queue->GetNumMessagesDeniedByStorageFilter();
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-original-storage-probe");
        results._stream << "ORIGINAL_INFO_INJECTION stored_delta=" << queue->GetNumStoredMessages() - count_before
            << " denied_delta=" << queue->GetNumMessagesDeniedByStorageFilter() - denied_before << '\n';
        // This standalone fixture owns its device. Admit every injected severity explicitly; the production helper preserves caller storage policy.
        queue->ClearStorageFilter();
        const auto unfiltered_count = queue->GetNumStoredMessages();
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-unfiltered-storage-probe");
        results.Check(queue->GetNumStoredMessages() == unfiltered_count + 1, "fixture storage filter admits injected INFO messages");
        queue->ClearStoredMessages();
    }

    void RunTransport(ID3D12Device *device, ID3D12InfoQueue *queue, bool force_polling, Results &results)
    {
        queue->ClearStoredMessages();
        const auto original_limit = queue->GetMessageCountLimit();
        auto preservation = std::make_shared<std::atomic_bool>(false);
        Recorder recorder;
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-before-start");
        D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, force_polling);
        const bool callback = capture.UsesCallback();
        results._callback_exercised |= callback;
        results._stream << "TRANSPORT " << capture.Transport() << " force_polling=" << force_polling << '\n';
        results.Check(!force_polling || !callback, "forced polling never silently selects callback");
        results.Check(preservation->load(), "capture protects the engine message store for its entire scope");
        results.Check(queue->GetMessageCountLimit() == UINT64_MAX, "capture removes finite storage truncation");
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-information");
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_WARNING, "capture-smoke-warning");
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_ERROR, "capture-smoke-error");
        capture.Poll();
        capture.Poll();
        results.Check(recorder.Count("capture-smoke-before-start", D3D12_MESSAGE_SEVERITY_INFO) == 0,
                      "preexisting messages are excluded consistently with callback semantics");
        results.Check(recorder.Count("capture-smoke-information", D3D12_MESSAGE_SEVERITY_INFO) == 1,
                      "information arrives exactly once across repeated polls");
        results.Check(recorder.Count("capture-smoke-warning", D3D12_MESSAGE_SEVERITY_WARNING) == 1,
                      "warning arrives exactly once across repeated polls");
        results.Check(recorder.Count("capture-smoke-error", D3D12_MESSAGE_SEVERITY_ERROR) == 1,
                      "error arrives exactly once across repeated polls");
        std::atomic_bool producer_failed = false;
        std::atomic_uint producers_remaining = 4;
        std::vector<std::thread> producers;
        for (unsigned producer_index = 0; producer_index < 4; ++producer_index)
            producers.emplace_back([&, producer_index]
            {
                for (unsigned message_index = 0; message_index < 80; ++message_index)
                {
                    const auto description = "capture-smoke-burst-" + std::to_string(producer_index) + "-" + std::to_string(message_index) + ":end";
                    if (FAILED(queue->AddApplicationMessage(D3D12_MESSAGE_SEVERITY_WARNING, description.c_str()))) producer_failed.store(true);
                }
                --producers_remaining;
            });
        std::exception_ptr poll_failure;
        try
        {
            while (producers_remaining.load() != 0)
            {
                capture.Poll();
                std::this_thread::yield();
            }
        }
        catch (...) { poll_failure = std::current_exception(); }
        for (auto &producer : producers) producer.join();
        if (poll_failure) std::rethrow_exception(poll_failure);
        capture.Poll();
        capture.Poll();
        bool exact_burst = !producer_failed.load();
        for (unsigned producer_index = 0; producer_index < 4; ++producer_index)
            for (unsigned message_index = 0; message_index < 80; ++message_index)
                exact_burst &= recorder.Count("capture-smoke-burst-" + std::to_string(producer_index) + "-" + std::to_string(message_index) + ":end",
                                              D3D12_MESSAGE_SEVERITY_WARNING) == 1;
        results.Check(exact_burst, "320 concurrent messages remain complete and exact beyond engine 64-message display cap");
        bool duplicate_rejected = false;
        try { D3DDebugMessageCapture duplicate(device, preservation, Recorder::Message, &recorder, true); }
        catch (const std::exception &) { duplicate_rejected = true; }
        results.Check(duplicate_rejected && preservation->load(), "exclusive capture rejection preserves the existing lease");
        capture.Finish();
        capture.Finish();
        results.Check(!preservation->load(), "Finish is idempotent and releases preservation");
        results.Check(queue->GetMessageCountLimit() == original_limit, "Finish restores the original queue count limit");
        const auto information_count = recorder.Count("capture-smoke-information", D3D12_MESSAGE_SEVERITY_INFO);
        AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-information");
        capture.Poll();
        results.Check(recorder.Count("capture-smoke-information", D3D12_MESSAGE_SEVERITY_INFO) == information_count,
                      "finished capture receives no subsequent messages");
    }

    void RunCaptureTests(ID3D12Device *device, ID3D12InfoQueue *queue, Results &results)
    {
        RunTransport(device, queue, false, results);
        RunTransport(device, queue, true, results);
        if (!results._callback_exercised) results._stream << "SKIP callback-only checks: actual device does not expose InfoQueue1\n";
        queue->ClearStoredMessages();
        auto preservation = std::make_shared<std::atomic_bool>(false);
        Recorder recorder;
        const auto original_limit = queue->GetMessageCountLimit();
        bool null_rejected = false;
        try { D3DDebugMessageCapture invalid(nullptr, preservation, Recorder::Message, &recorder, true); }
        catch (const std::exception &) { null_rejected = true; }
        results.Check(null_rejected && !preservation->load(), "failed construction releases preservation");
        try
        {
            D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, true);
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_WARNING, "capture-smoke-exception-unwind");
            throw std::runtime_error("intentional test exception");
        }
        catch (const std::exception &) {}
        results.Check(!preservation->load() && queue->GetMessageCountLimit() == original_limit,
                      "exception unwinding restores preservation and storage policy");
        queue->ClearStoredMessages();
        {
            auto capture = std::make_unique<D3DDebugMessageCapture>(device, preservation, Recorder::Message, &recorder, true);
            std::weak_ptr<std::atomic_bool> weak_preservation = preservation;
            preservation.reset();
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-late-destruction");
            results.Check(!weak_preservation.expired(), "capture retains preservation after context token owner is destroyed");
            capture->Finish();
            capture.reset();
            results.Check(weak_preservation.expired(), "late capture destruction releases the detached token safely");
            results.Check(recorder.Count("capture-smoke-late-destruction", D3D12_MESSAGE_SEVERITY_INFO) == 1,
                          "capture drains its retained real queue after token owner destruction");
        }
        preservation = std::make_shared<std::atomic_bool>(false);
        queue->ClearStoredMessages();
        {
            D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, true);
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_WARNING, "capture-smoke-illegal-clear");
            capture.Poll();
            queue->ClearStoredMessages();
            bool rejected = false;
            try { capture.Poll(); } catch (const std::exception &) { rejected = true; }
            results.Check(rejected, "external store clear is rejected as incomplete evidence");
        }
        results.Check(!preservation->load(), "failed polling destructor releases preservation");
        queue->ClearStoredMessages();
        {
            D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, true);
            D3D12_MESSAGE_SEVERITY denied_severity = D3D12_MESSAGE_SEVERITY_INFO;
            D3D12_INFO_QUEUE_FILTER filter{};
            filter.DenyList.NumSeverities = 1;
            filter.DenyList.pSeverityList = &denied_severity;
            CheckHr(queue->PushRetrievalFilter(&filter), "PushRetrievalFilter");
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_INFO, "capture-smoke-filtered");
            bool rejected = false;
            try { capture.Poll(); } catch (const std::exception &) { rejected = true; }
            queue->PopRetrievalFilter();
            results.Check(rejected, "retrieval-filter data loss cannot report complete evidence");
        }
        queue->ClearStoredMessages();
        {
            D3DDebugMessageCapture capture(device, preservation, Recorder::Message, &recorder, true);
            CheckHr(queue->SetMessageCountLimit(1), "SetMessageCountLimit(1)");
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_WARNING, "capture-smoke-overflow-one");
            AddMessage(queue, D3D12_MESSAGE_SEVERITY_WARNING, "capture-smoke-overflow-two");
            bool rejected = false;
            try { capture.Poll(); } catch (const std::exception &) { rejected = true; }
            results.Check(rejected, "storage overflow cannot report complete evidence");
        }
        results.Check(!preservation->load() && queue->GetMessageCountLimit() == original_limit,
                      "failed capture destruction restores storage policy and releases preservation");
        queue->ClearStoredMessages();
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path output;
    bool gbv = false;
    bool renderdoc_unavailable = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument(argv[index]);
        if (argument == "--output" && index + 1 < argc) output = argv[++index];
        else if (argument == "--gbv") gbv = true;
        else if (argument == "--renderdoc-unavailable") renderdoc_unavailable = true;
        else return 2;
    }
    if (output.empty() || (renderdoc_unavailable && gbv)) return 2;
    output = std::filesystem::absolute(output);
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._stream.open(output / "tests.log");
    bool runtime_failed = false;
    try
    {
        if (renderdoc_unavailable) LoadRenderDocForUnavailableQueueTest();
        ComPtr<ID3D12Debug> debug;
        CheckHr(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "D3D12GetDebugInterface");
        debug->EnableDebugLayer();
        if (gbv)
        {
            ComPtr<ID3D12Debug1> debug1;
            CheckHr(debug.As(&debug1), "QueryInterface(ID3D12Debug1)");
            debug1->SetEnableGPUBasedValidation(TRUE);
        }
        ComPtr<IDXGIFactory6> factory;
        CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        ComPtr<ID3D12Device> device;
        for (UINT index = 0; !device; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const HRESULT enumerated = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (enumerated == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware DX12 adapter");
            CheckHr(enumerated, "EnumAdapterByGpuPreference");
            DXGI_ADAPTER_DESC1 description{};
            CheckHr(adapter->GetDesc1(&description), "GetDesc1");
            if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
                std::wcout << description.Description << '\n';
        }
        ComPtr<ID3D12InfoQueue> queue;
        CheckHr(device.As(&queue), "QueryInterface(ID3D12InfoQueue)");
        CheckHr(queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE), "SetBreakOnSeverity(ERROR)");
        CheckHr(queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE), "SetBreakOnSeverity(CORRUPTION)");
        if (renderdoc_unavailable) RunUnavailableQueueTest(device.Get(), queue.Get(), results);
        else
        {
            ConfigureStorageForInjection(queue.Get(), results);
            RunCaptureTests(device.Get(), queue.Get(), results);
        }
        CheckHr(device->GetDeviceRemovedReason(), "GetDeviceRemovedReason");
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._stream << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    const bool failed = runtime_failed || results._failures != 0;
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks
        << ",\"failures\":" << results._failures << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false")
        << ",\"gbv\":" << (gbv ? "true" : "false") << ",\"callback_exercised\":" << (results._callback_exercised ? "true" : "false")
        << ",\"expected_renderdoc_message_evidence_unavailable\":" << (renderdoc_unavailable ? "true" : "false") << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
        << " callback_exercised=" << results._callback_exercised << '\n';
    return failed ? 1 : 0;
}
