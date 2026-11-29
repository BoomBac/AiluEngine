#include "pch.h"
#include "Framework/Common/StackTrace.h"
#include "Framework/Core/StringEncoding.h"

#if defined(AL_PLATFORM_WINDOWS)
    #include <windows.h>
    #include <dbghelp.h>
    #pragma comment(lib, "Dbghelp.lib")
#endif
#include <sstream>
#include <iomanip>
#include <mutex>
#include <algorithm>

namespace Ailu
{
    String StackTrace::Capture(u16 max_frames)
    {
    #if defined(AL_PLATFORM_WINDOWS)
        // DbgHelp is process-global and not thread safe. Do not depend on the engine allocator in an assertion path.
        static std::mutex s_symbol_mutex;
        std::lock_guard symbol_lock(s_symbol_mutex);
        struct SymbolSession
        {
            // DbgHelp keys sessions by handle value. A pseudo-handle can already belong to another host component's session.
            HANDLE _process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, GetCurrentProcessId());
            bool _initialized = _process != nullptr && SymInitialize(_process, nullptr, TRUE) != FALSE;
            ~SymbolSession()
            {
                if (_initialized) SymCleanup(_process);
                if (_process != nullptr) CloseHandle(_process);
            }
        };
        static SymbolSession s_session;
    
        void* stack[62];
        HANDLE process = s_session._process;
        WORD frames = CaptureStackBackTrace(0, std::min<u16>(max_frames, 62u), stack, nullptr);
    
        std::ostringstream oss;
    
        alignas(SYMBOL_INFO) u8 symbol_memory[sizeof(SYMBOL_INFO) + 256u]{};
        SYMBOL_INFO *symbol = reinterpret_cast<SYMBOL_INFO *>(symbol_memory);
    
        symbol->MaxNameLen = 255;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    
        IMAGEHLP_LINE64 line;
        DWORD displacement = 0;
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    
        for (unsigned int i = 0; i < frames; ++i)
        {
            DWORD64 address = (DWORD64)(stack[i]);
            if (s_session._initialized && SymFromAddr(process, address, 0, symbol))
            {
                oss << "#" << std::setw(2) << std::setfill('0') << i << " "
                    << symbol->Name << " - 0x" << std::hex << address << std::dec;
    
                if (SymGetLineFromAddr64(process, address, &displacement, &line))
                {
                    oss << " (" << line.FileName << ":" << line.LineNumber << ")";
                }
    
                oss << "\n";
            }
            else
            {
                HMODULE module = nullptr;
                wchar_t module_path[MAX_PATH]{};
                String module_name;
                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       reinterpret_cast<LPCWSTR>(stack[i]), &module))
                {
                    const DWORD length = GetModuleFileNameW(module, module_path, MAX_PATH);
                    WideToUtf8(WString(module_path, length), module_name);
                }
                oss << "#" << std::setw(2) << std::setfill('0') << i << " ";
                if (!module_name.empty())
                    oss << module_name << "+0x" << std::hex << (address - reinterpret_cast<DWORD64>(module));
                else
                    oss << "<unknown>";
                oss << " - 0x" << std::hex << address << std::dec << "\n";
            }
        }
    
        return oss.str();
    #else
        return "<stack trace not supported on this platform>\n";
    #endif
    }
}
