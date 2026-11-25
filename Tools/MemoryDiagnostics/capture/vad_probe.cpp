#define NOMINMAX
#include <windows.h>
#include <dbgeng.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using Span = std::pair<std::uint64_t, std::uint64_t>;

enum class ProbeMode
{
    WriteCombine,
    PrivateRw,
    AllPrivate
};

struct RegionState
{
    std::uint64_t end = 0;
    std::uint64_t reserved_bytes = 0;
    std::uint64_t committed_bytes = 0;
    std::uint64_t target_bytes = 0;
    std::vector<Span> target_spans;
    std::vector<Span> reserve_spans;
};

static std::map<std::uint64_t, RegionState> s_previous;
static ULONG s_pid = 0;
static HANDLE s_process = nullptr;
static std::uint64_t s_calls = 0;
static ProbeMode s_mode = ProbeMode::WriteCombine;
static std::uint64_t s_region_size_filter = 0;

static const char* ModeName(ProbeMode mode)
{
    switch (mode)
    {
    case ProbeMode::WriteCombine: return "writecombine";
    case ProbeMode::PrivateRw: return "private_rw";
    case ProbeMode::AllPrivate: return "all_private";
    }
    return "writecombine";
}

static bool MatchesTarget(const MEMORY_BASIC_INFORMATION& info, ProbeMode mode)
{
    if (info.State != MEM_COMMIT || info.Type != MEM_PRIVATE)
        return false;
    switch (mode)
    {
    case ProbeMode::WriteCombine:
        return (info.Protect & PAGE_WRITECOMBINE) != 0;
    case ProbeMode::PrivateRw:
        return info.Protect == PAGE_READWRITE;
    case ProbeMode::AllPrivate:
        return true;
    }
    return false;
}

static void AppendSpan(std::vector<Span>& spans, std::uint64_t start, std::uint64_t end)
{
    if (!spans.empty() && spans.back().second == start)
        spans.back().second = end;
    else
        spans.emplace_back(start, end);
}

static bool Scan(std::map<std::uint64_t, RegionState>& regions)
{
    MEMORY_BASIC_INFORMATION info{};
    std::uint64_t cursor = 0;
    while (VirtualQueryEx(s_process, reinterpret_cast<void*>(cursor), &info, sizeof(info)) == sizeof(info))
    {
        const auto start = reinterpret_cast<std::uint64_t>(info.BaseAddress);
        const auto base = reinterpret_cast<std::uint64_t>(info.AllocationBase);
        const auto end = start + info.RegionSize;
        if (end <= cursor)
            return false;
        if (base && (info.Type == MEM_PRIVATE || info.State == MEM_RESERVE))
        {
            auto& region = regions[base];
            region.end = std::max(region.end, end);
            region.reserved_bytes += info.RegionSize;
            AppendSpan(region.reserve_spans, start, end);
            if (info.State == MEM_COMMIT && info.Type == MEM_PRIVATE)
            {
                region.committed_bytes += info.RegionSize;
                if (MatchesTarget(info, s_mode))
                {
                    region.target_bytes += info.RegionSize;
                    AppendSpan(region.target_spans, start, end);
                }
            }
        }
        cursor = end;
    }
    if (s_region_size_filter > 0)
    {
        for (auto it = regions.begin(); it != regions.end();)
        {
            if (it->second.end - it->first != s_region_size_filter)
                it = regions.erase(it);
            else
                ++it;
        }
    }
    return cursor > 0x100000000ULL;
}

static void WriteDifference(IDebugControl* control, const char* label, std::uint64_t base,
    const std::vector<Span>& after, const std::vector<Span>& before)
{
    for (const auto& [start, end] : after)
    {
        auto cursor = start;
        const auto write_span = [&](std::uint64_t limit)
        {
            char output[220]{};
            std::snprintf(output, sizeof(output), "%s %llu %016llx %016llx %016llx\n", label,
                static_cast<unsigned long long>(s_calls), static_cast<unsigned long long>(base),
                static_cast<unsigned long long>(cursor), static_cast<unsigned long long>(limit));
            control->Output(DEBUG_OUTPUT_NORMAL, "%s", output);
        };
        for (const auto& [earlier_start, earlier_end] : before)
        {
            if (earlier_start >= end || cursor >= end)
                break;
            if (earlier_end <= cursor)
                continue;
            if (earlier_start > cursor)
                write_span(earlier_start);
            cursor = std::max(cursor, earlier_end);
        }
        if (cursor < end)
            write_span(end);
    }
}

extern "C" __declspec(dllexport) HRESULT CALLBACK DebugExtensionInitialize(PULONG version, PULONG flags)
{
    *version = DEBUG_EXTENSION_VERSION(1, 0);
    *flags = 0;
    return S_OK;
}

extern "C" __declspec(dllexport) void CALLBACK DebugExtensionUninitialize()
{
    if (s_process)
        CloseHandle(s_process);
    s_process = nullptr;
}

extern "C" __declspec(dllexport) HRESULT CALLBACK set_mode(PDEBUG_CLIENT client, PCSTR arguments)
{
    IDebugControl* control = nullptr;
    if (FAILED(client->QueryInterface(__uuidof(IDebugControl), reinterpret_cast<void**>(&control))))
        return E_NOINTERFACE;
    std::string args = arguments ? arguments : "";
    if (args.find("all_private") != std::string::npos || args.find("virtual-memory") != std::string::npos)
        s_mode = ProbeMode::AllPrivate;
    else if (args.find("private_rw") != std::string::npos || args.find("private-rw") != std::string::npos)
        s_mode = ProbeMode::PrivateRw;
    else
        s_mode = ProbeMode::WriteCombine;
    s_region_size_filter = (s_mode == ProbeMode::PrivateRw && args.find("32m") != std::string::npos) ? (32ULL * 1024 * 1024) : 0;
    s_previous.clear();
    control->Output(DEBUG_OUTPUT_NORMAL, "VP_MODE %s filter=%llu\n", ModeName(s_mode), static_cast<unsigned long long>(s_region_size_filter));
    control->Release();
    return S_OK;
}

extern "C" __declspec(dllexport) HRESULT CALLBACK scan_vad(PDEBUG_CLIENT client, PCSTR arguments)
{
    IDebugSystemObjects* systems = nullptr;
    IDebugControl* control = nullptr;
    if (FAILED(client->QueryInterface(__uuidof(IDebugSystemObjects), reinterpret_cast<void**>(&systems))))
        return E_NOINTERFACE;
    if (FAILED(client->QueryInterface(__uuidof(IDebugControl), reinterpret_cast<void**>(&control))))
    {
        systems->Release();
        return E_NOINTERFACE;
    }
    ULONG pid = 0;
    ULONG tid = 0;
    systems->GetCurrentProcessSystemId(&pid);
    systems->GetCurrentThreadSystemId(&tid);
    systems->Release();
    if (!s_process || pid != s_pid)
    {
        if (s_process)
            CloseHandle(s_process);
        s_pid = pid;
        s_process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
        s_previous.clear();
        s_calls = 0;
        control->Output(DEBUG_OUTPUT_NORMAL, "VP_PROBE_OPEN pid=%u handle=%p mode=%s\n", pid, s_process, ModeName(s_mode));
    }
    if (!s_process)
    {
        control->Release();
        return E_FAIL;
    }
    std::map<std::uint64_t, RegionState> current;
    ++s_calls;
    if (!Scan(current))
    {
        control->Output(DEBUG_OUTPUT_ERROR, "VP_PROBE_SCAN_FAILED pid=%u error=%u\n", pid, GetLastError());
        control->Release();
        return E_FAIL;
    }
    const auto now = static_cast<unsigned long long>(GetTickCount64());
    const char* api_tag = (arguments && arguments[0]) ? arguments : "scan";
    control->Output(DEBUG_OUTPUT_NORMAL, "VP_EVENT %llu %llu %x %s\n", now, static_cast<unsigned long long>(s_calls), tid, api_tag);
    unsigned changes = 0;
    bool large_change = false;
    for (const auto& [base, region] : current)
    {
        const auto prev_it = s_previous.find(base);
        const auto old = prev_it == s_previous.end() ? RegionState{} : prev_it->second;
        if (old.target_spans != region.target_spans || (s_mode == ProbeMode::AllPrivate && old.reserve_spans != region.reserve_spans))
        {
            char output[384]{};
            std::snprintf(output, sizeof(output),
                "VP_VAD %llu %llu %x %016llx %016llx %llu %llu %llu %llu %s\n",
                now, static_cast<unsigned long long>(s_calls), tid,
                static_cast<unsigned long long>(base), static_cast<unsigned long long>(region.end),
                static_cast<unsigned long long>(old.target_bytes), static_cast<unsigned long long>(region.target_bytes),
                static_cast<unsigned long long>(region.committed_bytes), static_cast<unsigned long long>(region.reserved_bytes),
                api_tag);
            control->Output(DEBUG_OUTPUT_NORMAL, "%s", output);
            large_change |= region.target_bytes > old.target_bytes && (region.target_bytes - old.target_bytes) >= 0x100000;
            WriteDifference(control, "VP_ADD", base, region.target_spans, old.target_spans);
            WriteDifference(control, "VP_DEL", base, old.target_spans, region.target_spans);
            if (s_mode == ProbeMode::AllPrivate)
            {
                WriteDifference(control, "VP_RES_ADD", base, region.reserve_spans, old.reserve_spans);
                WriteDifference(control, "VP_RES_DEL", base, old.reserve_spans, region.reserve_spans);
            }
            ++changes;
        }
    }
    for (const auto& [base, prior] : s_previous)
    {
        if ((prior.target_bytes || (s_mode == ProbeMode::AllPrivate && prior.reserved_bytes)) && !current.contains(base))
        {
            char output[384]{};
            std::snprintf(output, sizeof(output),
                "VP_VAD %llu %llu %x %016llx %016llx %llu 0 0 0 %s\n",
                now, static_cast<unsigned long long>(s_calls), tid,
                static_cast<unsigned long long>(base), static_cast<unsigned long long>(prior.end),
                static_cast<unsigned long long>(prior.target_bytes), api_tag);
            control->Output(DEBUG_OUTPUT_NORMAL, "%s", output);
            WriteDifference(control, "VP_DEL", base, prior.target_spans, {});
            if (s_mode == ProbeMode::AllPrivate)
                WriteDifference(control, "VP_RES_DEL", base, prior.reserve_spans, {});
            ++changes;
        }
    }
    s_previous.swap(current);
    if (changes)
    {
        control->Output(DEBUG_OUTPUT_NORMAL, "VP_VAD_STACK %llu %s\n", static_cast<unsigned long long>(s_calls), api_tag);
        control->Execute(DEBUG_OUTCTL_THIS_CLIENT, large_change ? "k 0n84" : "k 0n48", DEBUG_EXECUTE_NOT_LOGGED);
        control->Output(DEBUG_OUTPUT_NORMAL, "VP_VAD_END %llu\n", static_cast<unsigned long long>(s_calls));
    }
    control->Release();
    return S_OK;
}
