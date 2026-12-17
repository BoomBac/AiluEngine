//
// Created by 22292 on 2024/10/11.
//
#include "Framework/Common/Log.h"
#include <thread>
#include <chrono>
#include "Framework/Common/ThreadName.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Profiler.h"

#include "Render/GraphicsContext.h"

#ifdef _WIN32
#include <combaseapi.h>
#endif

namespace Ailu
{
    JobGroup::~JobGroup()
    {
        const bool is_done = IsDone();
        AL_ASSERT(is_done);
    }

    void JobGroup::Add(u32 count)
    {
        AL_ASSERT(count > 0u);
        _remaining.fetch_add(count, std::memory_order_relaxed);
    }

    void JobGroup::Done()
    {
        // Keep the final notification alive until completion observers acquire this same mutex.
        std::lock_guard lock(_wait_mutex);
        const u32 previous = _remaining.fetch_sub(1u, std::memory_order_acq_rel);
        AL_ASSERT(previous > 0u);

        if (previous == 1u)
            _wait_cv.notify_all();
    }

    bool JobGroup::IsDone() const
    {
        std::lock_guard lock(_wait_mutex);
        return _remaining.load(std::memory_order_acquire) == 0u;
    }

    void Job::OnComplete(std::exception_ptr exception)
    {
        // A ready handle also ends ownership of the task's captures (notably GPU command groups).
        _function = {};
        if (exception)
            _promise->set_exception(exception);
        else
            _promise->set_value();
        auto post_promise_hook = std::move(_post_promise_hook);
        for (auto *continuation: _continuations)
        {
            if (continuation->CompleteDependency())
            {
                _system->Dispatch(continuation);
            }
        }
        if (post_promise_hook)
            post_promise_hook();
    }
    JobSystem::JobPool::JobPool(u32 capacity)
    {
        _jobs.resize(capacity);
        for(u16 i = 0; i < capacity; ++i)
        {
            _jobs[i] = AL_NEW_TAG(EMemoryTag::kJobSystem, Job, i);
            _job_to_index[_jobs[i]] = i;
            _free_indices.push(i);
        }
    }
    JobSystem::JobPool::~JobPool()
    {
        for(auto& item : _jobs)
        {
            AL_DELETE(item);
        }
    }
    namespace
    {
        std::mutex s_job_lifecycle_mutex;
        std::atomic<JobSystem *> s_active_jobs{nullptr};
        Scope<JobSystem> s_standalone_jobs;

        // Called under the lifecycle mutex. Publish only after every queue and worker is ready.
        Scope<JobSystem> CreateGlobalJobSystem(u32 thread_count)
        {
            auto jobs = MakeScope<JobSystem>(thread_count);
            s_active_jobs.store(jobs.get(), std::memory_order_release);
            return jobs;
        }
    }

    void JobSystem::Init(u32 thread_count)
    {
        std::lock_guard lock(s_job_lifecycle_mutex);
        if (!s_active_jobs.load(std::memory_order_acquire))
            s_standalone_jobs = CreateGlobalJobSystem(thread_count);
    }

    Scope<JobSystem> JobSystem::AcquireForRuntime(u32 thread_count)
    {
        std::lock_guard lock(s_job_lifecycle_mutex);
        if (s_standalone_jobs)
            return std::move(s_standalone_jobs);
        if (s_active_jobs.load(std::memory_order_acquire))
            return nullptr;
        return CreateGlobalJobSystem(thread_count);
    }

    void JobSystem::Shutdown()
    {
        Scope<JobSystem> jobs;
        {
            std::lock_guard lock(s_job_lifecycle_mutex);
            jobs = std::move(s_standalone_jobs);
        }
        // Drain outside the lifecycle lock. Queued jobs may still consult the active service.
    }

    JobSystem& JobSystem::Get()
    {
        if (auto *jobs = s_active_jobs.load(std::memory_order_acquire))
            return *jobs;
        throw std::logic_error("JobSystem::Get requires an initialized EngineRuntime or JobSystem::Init");
    }

    JobSystem *JobSystem::TryGet() noexcept
    {
        return s_active_jobs.load(std::memory_order_acquire);
    }

    Job *JobSystem::JobPool::Fetch()
    {
        std::lock_guard lock(_mutex);
        if (_free_indices.empty())
        {
            if (_jobs.size() < kMaxJobPoolSize)
            {
                u32 index = static_cast<u32>(_jobs.size());
                _jobs.push_back(AL_NEW_TAG(EMemoryTag::kJobSystem, Job, index));
                _job_to_index[_jobs.back()] = index;
                LOG_INFO("JobSystem::JobPool::Fetch: job pool resized to {}", _jobs.size());
                return _jobs.back();
            }
            else
            {
                LOG_INFO("JobSystem::JobPool::Fetch: job pool exceed {}",kMaxJobPoolSize);
                return nullptr;
            }
        }
        Job* job = _jobs[_free_indices.front()];
        _free_indices.pop();
        return job;
    }
    void JobSystem::JobPool::Release(Job *job)
    {
        std::lock_guard lock(_mutex);
        AL_ASSERT(_job_to_index.contains(job));
        _free_indices.push(_job_to_index[job]);
        job->Release();
    }
    bool JobSystem::JobPool::Contains(Job *job) const
    {
        std::lock_guard lock(_mutex);
        return _job_to_index.contains(job);
    }

    JobSystem::JobSystem(u32 thread_count): _stop(false)
    {
        if (thread_count == 0u)
            thread_count = 1u;
        _queues.reserve(thread_count);
        _threads.reserve(thread_count);
        for (u32 i = 0; i < thread_count; ++i)
            _queues.emplace_back(std::make_unique<LockFreeJobQueue>(1024));
        for (u32 i = 0u; i < kMaxJobPoolSize; i++)
            _job_fence[i] = 0u;
        _pool = AL_NEW_TAG(EMemoryTag::kJobSystem, JobPool, 64);
        try
        {
            for (u32 i = 0; i < thread_count; ++i)
                _threads.emplace_back([this, i]() { WorkerThread(i); });
        }
        catch (...)
        {
            StopWorkers();
            AL_DELETE(_pool);
            throw;
        }
    }

    JobSystem::~JobSystem()
    {
        Wait();
        StopWorkers();
        auto *active = this;
        s_active_jobs.compare_exchange_strong(active, nullptr, std::memory_order_acq_rel);
        AL_DELETE(_pool);
    }

    void JobSystem::StopWorkers()
    {
        {
            std::lock_guard lock(_mutex);
            _stop = true;
        }
        _cv.notify_all();
        for (auto &thread: _threads)
        {
            if (thread.joinable())
                thread.join();
        }
    }

    WaitHandle JobSystem::Dispatch(Job *job)
    {
        PROFILE_BLOCK_CPU("JobSystem::Dispatch");
        job->SetJobSystem(this);
        size_t index = _thread_index++ % _queues.size();
        AL_ASSERT(job->IsValid());
        auto fu = job->GetFuture();
        {
            std::lock_guard<std::mutex> lock(_all_job_mutex);
            _temp_jobs.insert(job->Index());
        }
        if (!_queues[index]->Enqueue(job))
        {
            bool enqueued = false;
            for (auto &queue: _queues)
            {
                if (queue->Enqueue(job))
                {
                    enqueued = true;
                    break;
                }
            }
            AL_ASSERT(enqueued);
            if (!enqueued)
            {
                CompleteJob(job, std::make_exception_ptr(std::runtime_error("JobSystem queue is full")));
                return WaitHandle(fu);
            }
        }
        {
            // A worker tests all queues under this mutex before sleeping. Pair the wake with that test.
            std::lock_guard lock(_mutex);
            _cv.notify_one();
        }
        //LOG_INFO("Notify job {}-{}", job->Index(), job->Name());
        return WaitHandle(fu);
    }
    WaitHandle JobSystem::Dispatch(const String& name,JobFunction func)
    {
        Job* job = _pool->Fetch();
        AL_ASSERT(job);
        if (job == nullptr)
        {
            auto promise = MakeRef<std::promise<void>>();
            auto future = MakeRef<std::future<void>>(promise->get_future());
            promise->set_exception(std::make_exception_ptr(std::runtime_error("JobSystem job pool is full")));
            return WaitHandle(future);
        }
        job->Construct(name,func);
        return Dispatch(job);
    }
    Job *JobSystem::CreateJob(const String& name,JobFunction func)
    {
        Job* job = _pool->Fetch();
        AL_ASSERT(job);
        if (job == nullptr)
            return nullptr;
        job->Construct(name,func);
        job->SetJobSystem(this);
        return job;
    }

    bool JobSystem::WorkOnce(WaitStats *stats)
    {
        //PROFILE_BLOCK_CPU("JobSystem::WorkOnce");
        Job *job = nullptr;
        size_t index = _thread_index % _queues.size();

        if (_queues[index]->Dequeue(job) || TrySteal(job, index))//任意队列偷取
        {
            const auto help_begin = stats != nullptr ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            AL_ASSERT(job->IsValid());
            //LOG_INFO("JobSystem::WorkerThread: job {}-{} executed by {}", job->Index(), job->Name(), _thread_names[std::this_thread::get_id()])
            std::exception_ptr exception = nullptr;
            try
            {
                job->Execute();
            }
            catch (...)
            {
                exception = std::current_exception();
            }
            CompleteJob(job, exception);
            if (stats != nullptr)
            {
                stats->_help_time_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - help_begin).count();
                ++stats->_help_job_count;
            }
            return true;
        }
        return false;
    }

    thread_local static size_t s_worker_thread_id;

    void JobSystem::WorkerThread(size_t index)
    {
        SetThreadName(std::format("JobWorker_{0}", index));
        s_worker_thread_id = index;
#ifdef _WIN32
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool should_uninitialize = com_result == S_OK || com_result == S_FALSE;
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE)
        {
            LOG_WARNING("JobSystem::WorkerThread: COM initialization failed (HRESULT=0x{:08x})",
                        static_cast<u32>(com_result));
        }
#endif
        while (!_stop)
        {
            Job *job = nullptr;
            if (_queues[index]->Dequeue(job) || TrySteal(job, index))
            {
                //LOG_INFO("JobSystem::WorkerThread: job {}-{} executed by {}", job->Index(), job->Name(), _thread_names[std::this_thread::get_id()])
                AL_ASSERT(job->IsValid());
                std::exception_ptr exception = nullptr;
                try
                {
                    job->Execute();
                }
                catch (...)
                {
                    exception = std::current_exception();
                }
                CompleteJob(job, exception);
            }
            else
            {
                std::unique_lock<std::mutex> lock(_mutex);
                _cv.wait(lock, [this]() { return _stop.load(std::memory_order_relaxed) || HasPendingJob(); });
                //std::this_thread::yield();
                //if (WorkOnce()) 
                //    continue;
            }
        }
#ifdef _WIN32
        if (should_uninitialize)
            CoUninitialize();
#endif
    }
    bool JobSystem::HasPendingJob() const
    {
        for (const auto &queue: _queues)
        {
            if (!queue->Empty())
                return true;
        }
        return false;
    }
    void JobSystem::CompleteJob(Job *job, std::exception_ptr exception)
    {
        PROFILE_BLOCK_CPU("JobSystem::CompleteJob");
        if (job->_group != nullptr)
            job->_group->Done();
        job->OnComplete(exception);
        if (job->Index() < kMaxJobPoolSize)
            ++_job_fence[job->Index()];
        //LOG_INFO("JobSystem::WorkerThread: job {}-{} completed,fence value {}", job->Index(),job->Name(),_job_fence[job->Index()].load());
        _fence_cv.notify_all();
        {
            std::lock_guard<std::mutex> lock(_all_job_mutex);
            _temp_jobs.erase(job->Index());
            if (_temp_jobs.empty())
                _all_job_cv.notify_all();
        }
        if (_pool->Contains(job))
            _pool->Release(job);
        else
            job->Release();
    }
    bool JobSystem::TrySteal(Job *&job, size_t current_index)
    {
        for (size_t i = 0; i < _queues.size(); ++i)
        {
            if (i == current_index) continue;
            auto stolen_job = _queues[i]->Steal();
            if (stolen_job.has_value())
            {
                job = stolen_job.value();
                //LOG_INFO("JobSystem::TrySteal: job {}-{} stolen by {}", job->Index(), job->Name(), _thread_names[std::this_thread::get_id()]);
                return true;
            }
        }
        return false;
    }

    void JobSystem::Wait(const WaitHandle& handle)
    {
        if (!handle.IsValid()) return;
        while (!handle.IsReady())
        {
            if (!WorkOnce())// RunOnePendingJob
                std::this_thread::yield();
        }
    }

    void JobSystem::Wait(const WaitHandle &handle, WaitStats &stats)
    {
        if (!handle.IsValid()) return;
        while (!handle.IsReady())
        {
            if (!WorkOnce(&stats))
            {
                ++stats._yield_count;
                std::this_thread::yield();
            }
        }
    }

    void JobSystem::Wait()
    {
        while (true)
        {
            if (WorkOnce())
                continue;
            std::unique_lock<std::mutex> lock(_all_job_mutex);
            if (_all_job_cv.wait_for(lock, std::chrono::milliseconds(1), [&]() -> bool { return _temp_jobs.empty(); }))
                return;
        }
    }

    void JobSystem::Wait(JobGroup& group)
    {
        PROFILE_BLOCK_CPU("JobSystem::Wait(JobGroup)");
        while (!group.IsDone())
        {
            if (WorkOnce())
                continue;

            std::unique_lock lock(group._wait_mutex);
            auto is_done = [&group]() { return group._remaining.load(std::memory_order_acquire) == 0u; };
            if (is_done())
                break;

            group._wait_cv.wait_for(lock, std::chrono::microseconds(100), is_done);
        }
    }
}// namespace Ailu
