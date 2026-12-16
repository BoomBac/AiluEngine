#include <chrono>
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/ALMath.hpp"
//#include "Framework/Common/Log.h"
#include "pch.h"
#include <atomic>

namespace Ailu
{
    f32 TimeMgr::s_time_scale = 1.0f;
    namespace
    {
        TimeMgr *s_time_mgr = nullptr;
        std::atomic<bool> s_clock_initialized{false};
    }

    static std::mutex s_mark_mutex;
    thread_local static std::stack<TimeMgr::ALTimeStamp> s_mark_stamps{};

    void TimeMgr::Init()
    {
        AL_ASSERT_MSG(s_time_mgr == nullptr, "TimeMgr already init!");
        s_time_mgr = AL_NEW_TAG(EMemoryTag::kCore, TimeMgr);
    }

    void TimeMgr::Shutdown()
    {
        s_clock_initialized.store(false, std::memory_order_release);
        AL_DELETE(s_time_mgr);
    }

    bool TimeMgr::IsInitialized()
    {
        return s_clock_initialized.load(std::memory_order_acquire);
    }

    TimeMgr &TimeMgr::Get()
    {
        AL_ASSERT_MSG(s_time_mgr != nullptr, "TimeMgr has not been initialized!");
        return *s_time_mgr;
    }

    int TimeMgr::Initialize()
    {
        int ret = 0;
        _init_stamp = std::chrono::high_resolution_clock::now();
        s_pre_tick_stamp = _init_stamp;
        _total_time = 0.f;
        _total_pause_time = 0.f;
        _b_stop = false;
        if (this == s_time_mgr)
            s_clock_initialized.store(true, std::memory_order_release);
        return ret;
    }
    void TimeMgr::Finalize() { _b_stop = true; }

    void TimeMgr::Tick(f32 delta_time)
    {
        _cur_tick_stamp = std::chrono::high_resolution_clock::now();
        TickTimeSinceLoad = ALSecond(_cur_tick_stamp - _init_stamp).count();
        s_delta_time = ALSecond(_cur_tick_stamp - s_pre_tick_stamp).count();
        s_smooth_delta_time = Lerp(s_delta_time, s_smooth_delta_time, 0.95f);
        s_pre_tick_stamp = _cur_tick_stamp;
    }
    void TimeMgr::Pause()
    {
        if (!_b_stop)
        {
            _pause_stamp = std::chrono::high_resolution_clock::now();
            _last_pause_time = 0.0f;
            _b_stop = true;
        }
    }
    void TimeMgr::Resume()
    {
        if (_b_stop)
        {
            _total_pause_time +=
                    ALMilliSecond(std::chrono::high_resolution_clock::now() - _pause_stamp)
                            .count();
            _last_pause_time =
                    ALMilliSecond(std::chrono::high_resolution_clock::now() - _pause_stamp)
                            .count();
            _b_stop = false;
        }
    }
    void TimeMgr::Reset()
    {
        s_pre_tick_stamp = std::chrono::high_resolution_clock::now();
        // while (!s_mark_stamps.empty())
        // {
        //     s_mark_stamps.pop();
        // }
    }

    void TimeMgr::Mark()
    {
        //std::lock_guard<std::mutex> lock(s_mark_mutex);
        s_mark_stamps.push(std::move(std::chrono::high_resolution_clock::now()));
    }
    f32 TimeMgr::GetElapsedSinceLastMark()
    {
        //std::lock_guard<std::mutex> lock(s_mark_mutex);
        if (!s_mark_stamps.empty())
        {
            f32 count = ALMilliSecond(std::chrono::high_resolution_clock::now() - s_mark_stamps.top()).count();
            // count -= _last_pause_time;
            // _last_pause_time = 0;
            s_mark_stamps.pop();
            return count;
        }
        else
        {
            return 0.0f;
        }
    }

    void TimeMgr::MarkLocal()
    {
        _local_mark_stack.push(std::move(std::chrono::high_resolution_clock::now()));
    }
    f32 TimeMgr::GetElapsedSinceLastLocalMark()
    {
        if (!_local_mark_stack.empty())
        {
            f32 count = ALMilliSecond(std::chrono::high_resolution_clock::now() - _local_mark_stack.top()).count();
            count -= _last_pause_time;
            _last_pause_time = 0;
            _local_mark_stack.pop();
            return count;
        }
        else
        {
            return 0.0f;
        }
    }

    float TimeMgr::GetScaledWorldTime(float scale, bool smooth_scale)
    {
        return smooth_scale ? TickTimeSinceLoad * scale * scale : TickTimeSinceLoad * scale;
    }

    String TimeMgr::CurrentTime(String format)
    {
        time_t time_seconds = time(0);
        struct tm now_time;
        localtime_s(&now_time, &time_seconds);
        std::stringstream ss;
        ss << std::put_time(&now_time, format.c_str());
        return ss.str();
    }
}// namespace Ailu
