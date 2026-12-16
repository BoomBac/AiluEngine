#pragma once

#include "Framework/Common/LogMessage.h"
#include <fstream>
#include <mutex>

namespace Ailu
{
    class AILU_API IAppender
    {
    public:
        virtual ~IAppender() = default;
        virtual void Print(const LogMessage &log_msg) = 0;
        virtual void Flush() {}
    };

    AILU_API String ANSIColorful(const LogMessage &log_msg);
    class AILU_API ConsoleAppender : public IAppender
    {
    public:
        void Print(const LogMessage &log_msg) override;
    };
    class AILU_API FileAppender : public IAppender
    {
    public:
        inline static const String &s_out_path = "FileAppender_log.txt";
        FileAppender();
        ~FileAppender() override;
        void Print(const LogMessage &log_msg) override;
        void Flush() override;
    private:
        static std::mutex s_output_mutex;
        std::ofstream _output;
    };
    class OutputAppender : public IAppender
    {
    public:
        OutputAppender() = default;
        void Print(const LogMessage &log_msg) override;
    };


}
