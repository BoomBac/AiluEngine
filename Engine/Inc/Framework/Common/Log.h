#pragma once
#ifndef __LOG_H__
#define __LOG_H__
#pragma warning(disable:4251)

#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include <atomic>
#include <format>
#include <mutex>
#include <source_location>
#include <type_traits>
#include <vector>

namespace Ailu
{
    template<typename... Args>
    inline static constexpr bool ContainsString()
    {
        constexpr bool a = (... || std::is_same_v<std::string, std::remove_cvref_t<Args>>);
        constexpr bool b = (... || std::is_same_v<char *, std::remove_cvref_t<Args>>);
        constexpr bool c = (... || std::is_same_v<const char *, std::decay_t<Args>>);//移除数组属性
        return a || b || c;
    }

    template<typename... Args>
    inline static constexpr bool ContainsWString()
    {
        constexpr bool a = (... || std::is_same_v<std::wstring, std::remove_cvref_t<Args>>);
        constexpr bool b = (... || std::is_same_v<wchar_t *, std::remove_cvref_t<Args>>);
        constexpr bool c = (... || std::is_same_v<const wchar_t *, std::decay_t<Args>>);//移除数组属性
        return a || b || c;
        //return false;
    }

    template<typename... Targs>
    static std::wstring format_str(std::wstring_view str, Targs... args)
    {
        return std::vformat(str, std::make_wformat_args(args...));
    }
    template<typename... Targs>
    static std::string format_str(std::string_view str, Targs... args)
    {
        return std::vformat(str, std::make_format_args(args...));
    }

    using TraceLevle = uint8_t;
    constexpr TraceLevle TRACE_ALL = 0;
    constexpr TraceLevle TRACE_1 = 1 << 0;
    constexpr TraceLevle TRACE_2 = 1 << 1;
    constexpr TraceLevle TRACE_3 = 1 << 2;
    enum ELogLevel
    {
        kTrace = -2,
        kDebug = -1,
        kInfo = 0,
        kWarning = 1,
        kError = 2,
        kFatal = 3
    };
    static constexpr ELogLevel kLogLevel = ELogLevel::kInfo;
    static constexpr TraceLevle kTraceLevel = TRACE_ALL;

    enum class ELogModule : u8
    {
        kGeneral,
        kAsset,
        kShader,
        kRHI,
        kEditor
    };

    class LogMessage;
    class IAppender;

    class AILU_API LogMgr
    {
    public:
        static void Init();
        static void Shutdown();
        static LogMgr& Get();
        // Synchronous tail persistence for a native host's exception boundary. Safe before initialization/after shutdown.
        static void Flush();
        LogMgr();
        LogMgr(std::string name, ELogLevel output_level = kLogLevel, TraceLevle output_mark = kTraceLevel);
        int Initialize();
        void Finalize();
        void AddAppender(IAppender *appender);
        void SetOutputLevel(ELogLevel level);
        void SetTraceLevel(TraceLevle trace);
        bool IsEnabled(ELogLevel level) const;
        bool IsEnabled(ELogLevel level, ELogModule module) const;
        void SetModuleDiagnostics(ELogModule module, bool enabled);
        const std::string &GetOutputPath() const;
        ELogLevel GetOutputLevel() const;
        TraceLevle GetTraceLevel() const;
        const std::vector<IAppender *> &GetAppenders() const { return _appenders; };
        template<typename... Args, std::enable_if_t<!ContainsWString<Args...>(), bool> = true>
        void LogMsg(ELogLevel level, const std::source_location &loc, const std::string &func_name,
                    const std::string &msg, Args &&...args)
        {
            if (!IsEnabled(level))
                return;
            try
            {
                LogFormattedMessageImpl(ELogModule::kGeneral, level, loc, func_name, FormatMessage(msg, args...));
            }
            catch (const std::format_error &error)
            {
                LogFormatErrorImpl(ELogModule::kGeneral, level, loc, func_name, msg, error);
            }
        }
        template<typename... Args, std::enable_if_t<!ContainsString<Args...>(), bool> = true>
        void LogMsg(ELogLevel level, const std::source_location &loc, const std::string &func_name,
                    const std::wstring &msg, Args &&...args)
        {
            if (!IsEnabled(level))
                return;
            try
            {
                LogFormattedMessageImpl(ELogModule::kGeneral, level, loc, func_name, FormatMessage(msg, args...));
            }
            catch (const std::format_error &error)
            {
                LogFormatErrorImpl(ELogModule::kGeneral, level, loc, func_name, msg, error);
            }
        }
        template<typename... Args, std::enable_if_t<!ContainsWString<Args...>(), bool> = true>
        void LogMsgModule(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                    const std::string &msg, Args &&...args)
        {
            if (!IsEnabled(level, module))
                return;
            try
            {
                LogFormattedMessageImpl(module, level, loc, func_name, FormatMessage(msg, args...));
            }
            catch (const std::format_error &error)
            {
                LogFormatErrorImpl(module, level, loc, func_name, msg, error);
            }
        }
        template<typename... Args, std::enable_if_t<!ContainsString<Args...>(), bool> = true>
        void LogMsgModule(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                    const std::wstring &msg, Args &&...args)
        {
            if (!IsEnabled(level, module))
                return;
            try
            {
                LogFormattedMessageImpl(module, level, loc, func_name, FormatMessage(msg, args...));
            }
            catch (const std::format_error &error)
            {
                LogFormatErrorImpl(module, level, loc, func_name, msg, error);
            }
        }
    private:
        template<typename... Args>
        static std::string FormatMessage(std::string_view msg, Args... args)
        {
            return FormatMessageImpl(msg, std::make_format_args(args...));
        }
        static std::string FormatMessageImpl(std::string_view msg, std::format_args args);
        void LogFormattedMessageImpl(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                                     const std::string &message);
        void LogFormatErrorImpl(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                                const std::string &msg, const std::format_error &error);
        template<typename... Args>
        static std::wstring FormatMessage(std::wstring_view msg, Args... args)
        {
            return FormatMessageImpl(msg, std::make_wformat_args(args...));
        }
        static std::wstring FormatMessageImpl(std::wstring_view msg, std::wformat_args args);
        void LogFormattedMessageImpl(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                                     const std::wstring &message);
        void LogFormatErrorImpl(ELogModule module, ELogLevel level, const std::source_location &loc, const std::string &func_name,
                                const std::wstring &msg, const std::format_error &error);
    private:
        void LogMsgImpl(const LogMessage& log_msg);
    private:
        std::vector<IAppender *> _appenders;
        std::atomic<ELogLevel> _output_level;
        std::atomic<TraceLevle> _output_mark;
        std::atomic<u32> _module_diagnostics_mask{0u};
        std::string _output_path;
        std::string _name;
        mutable std::mutex _appender_mutex;
        mutable std::mutex _output_mutex;
    };
#define AE_LOG(maker, Level, msg, ...) do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(Level)) { log_mgr.LogMsg(Level, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_TRACE(msg, ...)   do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kTrace)) { log_mgr.LogMsg(ELogLevel::kTrace, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_DEBUG(msg, ...)   do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kDebug)) { log_mgr.LogMsg(ELogLevel::kDebug, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_INFO(msg, ...)    do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kInfo)) { log_mgr.LogMsg(ELogLevel::kInfo, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_WARNING(msg, ...) do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kWarning)) { log_mgr.LogMsg(ELogLevel::kWarning, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_ERROR(msg, ...)   do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kError)) { log_mgr.LogMsg(ELogLevel::kError, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_FATAL(msg, ...)   do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kFatal)) { log_mgr.LogMsg(ELogLevel::kFatal, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_MODULE_TRACE(Module, msg, ...) do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kTrace, Module)) { log_mgr.LogMsgModule(Module, ELogLevel::kTrace, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
#define LOG_MODULE_DEBUG(Module, msg, ...) do { auto &log_mgr = LogMgr::Get(); if (log_mgr.IsEnabled(ELogLevel::kDebug, Module)) { log_mgr.LogMsgModule(Module, ELogLevel::kDebug, std::source_location::current(), __FUNCTION__, msg, ##__VA_ARGS__); } } while (false);
// Keep the public logging macros stable for existing call sites.
}// namespace Ailu

#endif// !LOG_H__
