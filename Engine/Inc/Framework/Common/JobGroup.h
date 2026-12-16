#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/Types.h"
#include <atomic>
#include <condition_variable>
#include <mutex>

namespace Ailu
{
    class JobSystem;
    class AILU_API JobGroup
    {
    public:
        JobGroup() = default;
        ~JobGroup();

        JobGroup(const JobGroup&) = delete;
        JobGroup& operator=(const JobGroup&) = delete;

        JobGroup(JobGroup&&) = delete;
        JobGroup& operator=(JobGroup&&) = delete;

        bool IsDone() const;

    private:
        friend class JobSystem;

        void Add(u32 count = 1u);
        void Done();

    private:
        std::atomic<u32> _remaining{0u};
        mutable std::mutex _wait_mutex;
        std::condition_variable _wait_cv;
    };

}
