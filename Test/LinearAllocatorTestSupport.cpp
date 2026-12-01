#include "Framework/Common/Assert.h"
#include "Framework/Common/Log.h"

#include <cstdarg>
#include <cstdio>
#include <atomic>

namespace
{
    std::atomic<Ailu::u32> s_leak_reports = 0u;
    std::atomic<Ailu::u32> s_no_leak_reports = 0u;
}

namespace Ailu
{
    void ConsoleAppender::Print(const LogMessage &message)
    {
        std::fprintf(stderr, "%s\n", message._message.c_str());
    }

    u32 LinearAllocatorTestLeakReportCount() { return s_leak_reports.load(std::memory_order_relaxed); }
    u32 LinearAllocatorTestNoLeakReportCount() { return s_no_leak_reports.load(std::memory_order_relaxed); }
}

namespace Ailu::pow2::Assert
{
    namespace
    {
        Handler s_handler = nullptr;
    }

    Handler GetHandler() { return s_handler; }
    void SetHandler(Handler handler) { s_handler = handler; }

    FailBehavior ReportFailure(const char *condition, const char *file, int line, const char *format, ...)
    {
        char message[1024]{};
        if (format != nullptr)
        {
            va_list args;
            va_start(args, format);
            std::vsnprintf(message, sizeof(message), format, args);
            va_end(args);
        }
        return s_handler != nullptr ? s_handler(condition, message, file, line) : Halt;
    }
}

namespace Ailu
{
    LogMessage::LogMessage(ELogLevel level, const std::string &message, const std::string &file, int line,
                           const std::string &function, ELogModule module)
        : _level(level), _message(message), _file(file), _line(line), _function(function), _module(module),
          _thread_id(std::this_thread::get_id()), _time_str(), _thread_name()
    {
    }

    LogMessage::LogMessage(ELogLevel level, const std::wstring &message, const std::string &file, int line,
                           const std::string &function, ELogModule module)
        : _level(level), _message(), _file(file), _line(line), _function(function), _module(module),
          _thread_id(std::this_thread::get_id()), _time_str(), _thread_name()
    {
        (void) message;
    }

    LogMgr::LogMgr() : _output_level(kFatal), _output_mark(TRACE_ALL), _name("LinearAllocatorTest") {}

    LogMgr &LogMgr::Get()
    {
        static LogMgr s_manager;
        return s_manager;
    }

    bool LogMgr::IsEnabled(ELogLevel) const { return true; }
    bool LogMgr::IsEnabled(ELogLevel, ELogModule) const { return true; }
    void LogMgr::LogMsgImpl(const LogMessage &message)
    {
        if (message._message.find("Detected ") != String::npos)
            s_leak_reports.fetch_add(1u, std::memory_order_relaxed);
        if (message._message == "No memory leaks detected.")
            s_no_leak_reports.fetch_add(1u, std::memory_order_relaxed);
    }
}
