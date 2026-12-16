#pragma once

#include "Framework/Common/Log.h"
#include <chrono>
#include <thread>

namespace Ailu
{
    class AILU_API LogMessage
    {
    public:
        static String LogLevelToString(ELogLevel level);
        LogMessage(ELogLevel level, const std::string &message, const std::string &file, int line,
                   const std::string &function, ELogModule module = ELogModule::kGeneral);
        LogMessage(ELogLevel level, const std::wstring &message, const std::string &file, int line,
                   const std::string &function, ELogModule module = ELogModule::kGeneral);
        /// @brief 只包含线程名称，日志级别和内容
        /// @return 
        String ToString() const;
        /// @brief 包含时间，线程名称，日志级别，文件名，行号，函数名和内容
        String ToDetailString() const;
    public:
        ELogLevel _level;
        String _message;
        std::string _file;
        int _line;
        std::string _function;
        ELogModule _module;
        std::thread::id _thread_id;
        std::string _time_str;
        std::string _thread_name;
        const std::chrono::system_clock::time_point &Timestamp() const { return _timestamp; }
    private:
        std::chrono::system_clock::time_point _timestamp;
    };

}
