//
// Created by 22292 on 2024/10/11.
//

#ifndef AILU_JOBSYSTEM_H
#define AILU_JOBSYSTEM_H

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Array.h"
#include <future>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
namespace Ailu
{
    using JobFunction = std::function<void()>;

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

    class AILU_API Job
    {
    public:
        Job() : _index(s_global_index++), _remaining_dependencies(0) {};
        explicit Job(u32 index) : _index(index), _remaining_dependencies(0) {};

        Job(String name, std::function<void()> task)
            : _index(s_global_index++), _function(std::move(task)), _remaining_dependencies(0), _name(std::move(name)) {};

        void Construct(const String &name, JobFunction func)
        {
            _remaining_dependencies.store(0, std::memory_order_relaxed);
            _continuations.clear();
            _name = name;
            _function = std::move(func);
            _promise = MakeRef<std::promise<void>>();
            _group = nullptr;
            _post_promise_hook = nullptr;
        }
        const String &Name() const { return _name; }

        void Execute() { _function(); }

        bool CompleteDependency() { return _remaining_dependencies.fetch_sub(1, std::memory_order_acq_rel) == 1; }

        /// @brief 添加一个后继任务
        /// @param dependent 该任务的依赖任务
        void AddContinuation(Job *dependent)
        {
            dependent->AddDependency();
            _continuations.emplace_back(dependent);
        }

        void SetPostPromiseHook(std::function<void()> hook) { _post_promise_hook = std::move(hook); }

        void OnComplete(std::exception_ptr exception = nullptr);

        void SetJobSystem(JobSystem *system) { _system = system; }

        void Release()
        {
            _remaining_dependencies.store(0);
            _continuations.clear();
            _name.clear();
            _function = nullptr;
            _promise.reset();
            _group = nullptr;
            _post_promise_hook = nullptr;
        }
        const u32 Index() const { return _index; }
        Ref<std::future<void>> GetFuture()
        {
            EnsurePromise();
            return MakeRef<std::future<void>>(_promise->get_future());
        }
        bool IsValid() const { return _function != nullptr; }

    private:
        friend class JobSystem;

        void AddDependency() { _remaining_dependencies.fetch_add(1, std::memory_order_relaxed); }
        void EnsurePromise()
        {
            if (_promise == nullptr)
                _promise = MakeRef<std::promise<void>>();
        }

    private:
        inline static std::atomic<u32> s_global_index = 0u;
        JobFunction _function;
        std::atomic<int> _remaining_dependencies;
        std::vector<Job *> _continuations;
        u32 _index;
        JobSystem *_system = nullptr;
        String _name;
        Ref<std::promise<void>> _promise;
        JobGroup *_group = nullptr;
        std::function<void()> _post_promise_hook;
    };

    struct AILU_API JobHandle
    {
        u32 _job_index;
        u64 _fence_value;
        JobHandle() : _job_index(0u), _fence_value(0u) {};
        JobHandle(u32 idx, u64 fence) : _job_index(idx), _fence_value(fence) {};
        bool operator<(const JobHandle &other) const { return _job_index < other._job_index; }
    };

    class AILU_API WaitHandle : public NonCopyable
    {
    public:
        explicit WaitHandle(Ref<std::future<void>> future)
            : _future(std::move(future))
        {
        }
        WaitHandle(WaitHandle &&other) noexcept
        {
            _future = std::move(other._future);
        }
        WaitHandle &operator=(WaitHandle &&other) noexcept
        {
            _future = std::move(other._future);
            return *this;
        }
        //void Wait() const
        //{
        //    _future->wait();
        //}
        bool IsValid() const { return _future != nullptr && _future->valid(); }
        bool IsReady() const
        {
            return _future != nullptr && _future->valid() && _future->wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        }
        // Consume the completion result after Wait; failed jobs must not be treated as successful recordings.
        void Get() const { _future->get(); }

    private:
        Ref<std::future<void>> _future;
    };

    class AILU_API JobSystem
    {
        class AILU_API JobPool
        {
        public:
            explicit JobPool(u32 capacity);
            ~JobPool();
            Job *Fetch();
            void Release(Job *job);
            bool Contains(Job *job) const;

        private:
            Vector<Job *> _jobs;
            Queue<u32> _free_indices;
            Map<Job *, u32> _job_to_index;
            mutable std::mutex _mutex;
        };
        class AILU_API LockFreeJobQueue
        {
        public:
            explicit LockFreeJobQueue(size_t capacity = 1024)
                : _buffer(capacity), _head(0), _tail(0), _size(0), _capacity(capacity) {}

            bool Enqueue(Job *job)
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (_size == _capacity)
                    return false;

                _buffer[_tail] = job;
                _tail = (_tail + 1) % _capacity;
                ++_size;
                return true;
            }
            bool Empty() const
            {
                std::lock_guard<std::mutex> lock(_mutex);
                return _size == 0;
            }

            bool Dequeue(Job *&job)
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (_size == 0)
                    return false;

                job = _buffer[_head];
                _head = (_head + 1) % _capacity;
                --_size;
                return true;
            }

            std::optional<Job *> Steal()
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (_size == 0)
                    return std::nullopt;

                Job *job = _buffer[_head];
                _head = (_head + 1) % _capacity;
                --_size;
                return job;
            }

        private:
            std::vector<Job *> _buffer;
            size_t _head;
            size_t _tail;
            size_t _size;
            size_t _capacity;
            mutable std::mutex _mutex;
        };
        inline static const u32 kMaxJobPoolSize = 4096u;

    public:
        // Standalone hosts explicitly start and stop the process service. Get only borrows it.
        static void Init(u32 thread_count = std::thread::hardware_concurrency());
        static void Shutdown();
        static JobSystem &Get();
        // A directly constructed worker pool is local to its owner.
        explicit JobSystem(u32 thread_count = std::thread::hardware_concurrency());
        ~JobSystem();
        [[nodiscard]] Job *CreateJob(const String &name, JobFunction func);
        template<typename Callable, typename... Args>
        [[nodiscard]] Job *CreateJob(const String &name, Callable &&task, Args &&...args)
        {
            Job *job = _pool->Fetch();
            AL_ASSERT(job);
            if (job == nullptr)
                return nullptr;
            auto fn = std::bind(std::forward<Callable>(task), std::forward<Args>(args)...);
            job->Construct(name, fn);
            job->SetJobSystem(this);
            return job;
        }

        /// @brief 构建Job依赖
        /// @param dep 主Job
        /// @param dep_by 依赖于前者的Job，或者说前者的后继Job
        void AddDependency(Job *dep, Job *dep_by)
        {
            dep->AddContinuation(dep_by);
        }
        WaitHandle Dispatch(Job *job);
        WaitHandle Dispatch(const String &name, JobFunction func);
        template<typename Callable>
        WaitHandle Dispatch(JobGroup &group, Callable &&task)
        {
            Job *job = CreateJob("noname", std::forward<Callable>(task));
            AL_ASSERT(job);
            if (job == nullptr)
            {
                auto promise = MakeRef<std::promise<void>>();
                auto future = MakeRef<std::future<void>>(promise->get_future());
                promise->set_exception(std::make_exception_ptr(std::runtime_error("JobSystem job pool is full")));
                return WaitHandle(future);
            }

            group.Add();
            job->_group = &group;
            return Dispatch(job);
        }
        template<typename Callable, typename... Args>
        WaitHandle Dispatch(Callable &&task, Args &&...args)
        {
            Job *job = _pool->Fetch();
            AL_ASSERT(job);
            if (job == nullptr)
            {
                auto promise = MakeRef<std::promise<void>>();
                auto future = MakeRef<std::future<void>>(promise->get_future());
                promise->set_exception(std::make_exception_ptr(std::runtime_error("JobSystem job pool is full")));
                return WaitHandle(future);
            }
            auto fn = std::bind(std::forward<Callable>(task), std::forward<Args>(args)...);
            job->Construct("noname", fn);
            return Dispatch(job);
        }
        void Wait();
        void Wait(const WaitHandle &handle);
        struct WaitStats
        {
            f64 _help_time_ms = 0.0;
            u64 _help_job_count = 0u;
            u64 _yield_count = 0u;
        };
        // Optional caller-owned diagnostics; the help/yield and completion policies are identical to ordinary Wait.
        void Wait(const WaitHandle &handle, WaitStats &stats);
        bool TryHelpOnce(WaitStats *stats = nullptr) { return WorkOnce(stats); }
        void Wait(JobGroup &group);

        u32 GetWorkerCount() const { return static_cast<u32>(_queues.size()); }

        template<typename Callable>
        void ParallelFor(JobGroup &group, u32 count, u32 grain_size, Callable &&func)
        {
            if (count == 0u)
                return;

            grain_size = grain_size == 0u ? 1u : grain_size;
            for (u32 begin = 0u; begin < count;)
            {
                const u32 remaining = count - begin;
                const u32 end = remaining > grain_size ? begin + grain_size : count;
                Dispatch(group, [begin, end, func]() mutable { func(begin, end); });
                begin = end;
            }
        }

        template<typename Callable>
        void ParallelFor(u32 count, u32 grain_size, Callable &&func)
        {
            JobGroup group;
            ParallelFor(group, count, grain_size, std::forward<Callable>(func));
            Wait(group);
        }

    private:
        friend class EngineRuntime;
        static Scope<JobSystem> AcquireForRuntime(u32 thread_count);
        void StopWorkers();
        bool WorkOnce(WaitStats *stats = nullptr);
        void WorkerThread(size_t index);
        bool TrySteal(Job *&job, size_t current_index);
        bool HasPendingJob() const;
        void CompleteJob(Job *job, std::exception_ptr exception);

    private:
        std::vector<std::unique_ptr<LockFreeJobQueue>> _queues;
        std::vector<std::thread> _threads;
        std::atomic<bool> _stop;
        std::atomic<size_t> _thread_index{0};
        std::mutex _mutex;
        std::condition_variable _cv;
        JobPool *_pool;
        Array<std::atomic<u64>, kMaxJobPoolSize> _job_fence;
        std::mutex _fence_mutex;
        std::condition_variable _fence_cv;
        //等待当前所有job
        std::mutex _all_job_mutex;
        std::condition_variable _all_job_cv;
        std::set<u32> _temp_jobs;
    };
};// namespace Ailu
#endif//AILU_JOBSYSTEM_H
