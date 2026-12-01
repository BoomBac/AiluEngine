#pragma once

#include "Framework/Common/JobSystem.h"
#include "Framework/Core/Containers/AllocatorContainers.h"

namespace Ailu::Render
{
    // A caller-owned batch. Declare after its input/output storage so unwind joins before storage destruction/rewind.
    class ScenePreparationJobs final : public NonCopyable
    {
    public:
        ScenePreparationJobs(JobSystem &jobs, std::pmr::memory_resource *resource, std::size_t capacity) : _jobs(jobs), _handles(resource)
        {
            static_assert(std::is_nothrow_move_constructible_v<WaitHandle>);
            _handles.reserve(capacity);
        }
        ~ScenePreparationJobs() { Join(); }

        template<typename Fn>
        void Dispatch(Fn &&task)
        {
            // Check before submission: storing the returned noexcept-movable handle must not allocate or fail.
            if (_joined || _handles.size() == _handles.capacity()) throw std::logic_error("Scene preparation batch capacity exceeded or already joined");
            _handles.emplace_back(_jobs.Dispatch(std::forward<Fn>(task)));
        }
        void Complete()
        {
            Join();// Retire every callable before observing the first failure or allowing the caller to merge results.
            for (const auto &handle: _handles) handle.Get();
        }

    private:
        void Join()
        {
            if (_joined) return;
            for (const auto &handle: _handles) _jobs.Wait(handle);
            _joined = true;
        }
        JobSystem &_jobs;
        ScratchVector<WaitHandle> _handles;
        bool _joined = false;
    };
}// namespace Ailu::Render
