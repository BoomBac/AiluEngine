#pragma once
#ifndef __PROFILER_H__
#define __PROFILER_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Preprocessor.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Common/Container.hpp"
#include "Render/RenderConstants.h"
#include "TimeMgr.h"
#include <deque>
#include <optional>
#include <queue>

#if defined(TRACY_ENABLE)
// Use Tracy C++ API so we can keep a zone object as a class member.
#include "tracy/Tracy.hpp"
#endif

namespace Ailu
{
    struct ProfileData
    {
        static const u32 kFilterSize = 64u;
        String Name;

        bool _is_start = false;
        bool _is_finished = true;
        bool _is_active = false;

        bool _is_cpu_profile = false;
        f32 _time = 0.0f;
        f32 _max_time = 0.0f;
        f32 _avg_time = 0.0f;
        f32 _start_time = 0.0f;//since launch
        u64 _last_used_frame = 0u;

        f32 _time_samples[kFilterSize] = {};
        u32 _index = 0u;
        struct Record
        {
            f32 _start;
            f32 _duration;
            u64 _frame;
        };
        void PushRecord(u64 frame)
        {
            _record.emplace(_start_time, _time, frame);
        };
        std::optional<Record> PopRecord()
        {
            if (_record.empty())
                return std::nullopt;
            auto ret = std::make_optional(_record.front());
            _record.pop();
            return ret;
        }
        std::queue<Record> _record;
    };

    struct ProfileFrameData
    {
        struct ProfileEditorData
        {
            String _name;
            f32 _start_time;//自当前帧
            f32 _duration;
            u16 _call_depth;
            ProfileEditorData(const String &name, f32 start_time, f32 duration, u16 call_depth) : _name(name), _start_time(start_time), _duration(duration), _call_depth(call_depth) {}
        };
        u64 _frame_index;
        f32 _start_time;//自程序启动
        f32 _end_time;  //自程序启动
        Map<std::thread::id, List<ProfileEditorData>> _data_threads;
    };
    namespace Render{class RHICommandBuffer;}
    class AILU_API Profiler
    {
        friend class GpuProfileBlock;
        friend class CPUProfileBlock;

    public:
        inline static constexpr u32 kMaxProfileNum = Render::RenderConstants::kMaxGpuTimerNum;
        inline static constexpr u32 kMaxCacheDataNum = 300;

        static Profiler &Get();
        static void Initialize();
        static void Shutdown();
        static constexpr bool IsEngineProfilerEnabled() { return AILU_ENABLE_ENGINE_PROFILER != 0; }
        static inline bool IsCpuProfileBlockActive() noexcept
        {
#if AILU_ENABLE_ENGINE_PROFILER
            return true;
#elif defined(TRACY_ENABLE)
#if defined(TRACY_ON_DEMAND)
            return tracy::GetProfiler().IsConnected();
#else
            return true;
#endif
#else
            return false;
#endif
        }
        static bool IsGpuProfileBlockActive() noexcept;

        u32 StartGpuProfile(Render::RHICommandBuffer *cmdList, const String &name);
        void EndGpuProfile(Render::RHICommandBuffer *cmdList, u32 idx);

        u32 StartCPUProfile(const String &name);
        void EndCPUProfile(u32 idx);

        ProfileData *GetCPUProfileData(u32 idx) { return &_cpu_profiles[idx]; };
        ProfileData *GetGpuProfileData(u32 idx) { return &_gpu_profiles[idx]; };

        const List<ProfileFrameData> &GetFrameData()
        {
            _is_clear_cache = true;
            return _cache_data;
        }
        void BeginFrame();
        void EndFrame();
        void AddCPUProfilerHierarchy(bool begin_profiler, u32 index);
        /// <summary>
        /// 仅能从渲染线程调用
        /// </summary>
        /// <param name="begin_profiler"></param>
        /// <param name="index"></param>
        void AddGPUProfilerHierarchy(bool begin_profiler, u32 index);
        struct BlockMark
        {
            bool _is_start;
            u32 _profiler_index;
            std::thread::id _tid;
            String _name;
            u64 _frame;
        };
        bool IsRecording() const { return _is_start_record; }
        void StartRecord() { _is_start_record = true; };
        void StopRecord() { _is_start_record = false; };
        HashMap<String, f32> GetPassGPUTime() const
        {
            if constexpr (!IsEngineProfilerEnabled())
                return {};
            std::lock_guard<std::mutex> lock(_gpu_mutex);
            return _gpu_time;
        }
        /// <summary>
        /// Drains GPU markers after synchronizing with command recording workers.
        /// </summary>
        void CollectGPUTimeData();
    private:
        Array<ProfileData, kMaxProfileNum> _gpu_profiles;
        // CPU scopes have no GPU query limit. Keep profile addresses stable when growing during a long frame.
        std::deque<ProfileData> _cpu_profiles{kMaxProfileNum};
        u32 numProfiles = 0;
        u32 numCPUProfiles = 0;
        TimeMgr _cpu_timer;
        IGPUTimer *_p_gpu_timer = nullptr;
        std::mutex _lock;
        mutable std::mutex _gpu_mutex;
        List<ProfileFrameData> _cache_data;
        bool _is_clear_cache = true;
        bool _is_record_mode = false;
        bool _is_start_record = false;
        HashMap<std::thread::id, List<BlockMark>> _cpu_profiler_queue;

        Queue<BlockMark> _gpu_profiler_queue;
        HashMap<String, f32> _gpu_time;//用于主线程面板显示
        u64 _cur_frame = 0u;
    };

    namespace Render
    {
        class CommandBuffer;
    }

    //command must been execute out of prifile scope
    class AILU_API GpuProfileBlock
    {
    public:
        GpuProfileBlock(Render::CommandBuffer *cmdList, const String &name);
        ~GpuProfileBlock();

    private:
        Render::CommandBuffer *_cmdList = nullptr;
        String _name;
    #if defined(TRACY_ENABLE)
        std::optional<tracy::ScopedZone> _tracy_zone;
    #endif
    };

    class AILU_API CPUProfileBlock : public NonCopyable
    {
    public:
#if defined(TRACY_ENABLE)
        explicit CPUProfileBlock(const String &name);
        explicit CPUProfileBlock(const String &name, const tracy::SourceLocationData *tracy_source_location);
#else
        explicit CPUProfileBlock(const String &name);
#endif
        ~CPUProfileBlock();
    private:
        u32 idx = u32(-1);
        inline static std::mutex _mutex;

    #if defined(TRACY_ENABLE)
        std::thread::id _owner_thread_id;
        std::optional<tracy::ScopedZone> _tracy_zone;
    #endif
    };

#if AILU_ENABLE_ENGINE_PROFILER || defined(TRACY_ENABLE)
    #define PROFILE_BLOCK_GPU(cmd, block_name) \
        std::optional<::Ailu::GpuProfileBlock> AL_CONCAT(gpb_, __LINE__); \
        if (::Ailu::Profiler::IsGpuProfileBlockActive()) \
            AL_CONCAT(gpb_, __LINE__).emplace(cmd, block_name);
    #if defined(TRACY_ENABLE) && AILU_TRACY_PROFILE_CALLSITE_SOURCE_LOCATION
        #define PROFILE_BLOCK_CPU(block_name) \
            static constexpr tracy::SourceLocationData AL_CONCAT(s_tracy_cpu_profile_location_, TracyLine){ \
                nullptr, TracyFunction, TracyFile, (uint32_t)TracyLine, 0}; \
            std::optional<::Ailu::CPUProfileBlock> AL_CONCAT(cpb_, __LINE__); \
            if (::Ailu::Profiler::IsCpuProfileBlockActive()) \
                AL_CONCAT(cpb_, __LINE__).emplace( \
                    block_name, &AL_CONCAT(s_tracy_cpu_profile_location_, TracyLine));
    #else
        #define PROFILE_BLOCK_CPU(block_name) \
            std::optional<::Ailu::CPUProfileBlock> AL_CONCAT(cpb_, __LINE__); \
            if (::Ailu::Profiler::IsCpuProfileBlockActive()) \
                AL_CONCAT(cpb_, __LINE__).emplace(block_name);
    #endif
#else
    #define PROFILE_BLOCK_GPU(cmd, block_name)
    #define PROFILE_BLOCK_CPU(block_name)
#endif

}// namespace Ailu


#endif// !PROFILER_H__
