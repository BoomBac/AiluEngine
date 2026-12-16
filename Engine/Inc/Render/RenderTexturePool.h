#pragma once

#include "Render/Texture.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Map.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

namespace Ailu::Render
{
    class AILU_API RenderTexturePool : public NonCopyable
    {
        struct RTInfo
        {
            bool _is_available = false;
            bool _is_temp = true;
            ObjectId _id = kInvalidObjectId;
            ObjectId _lease_id = kInvalidObjectId;
            Ref<RenderTexture> _rt;
            TexturePoolKey _key;
            FrameTicket _owner{};
            u64 _fence_value = 0u;
            bool _cpu_complete = false;
            bool _submitted = false;
            u32 _pending_submit_count = 0u;
            bool _failed = false;
            bool _sealed = false;
            std::chrono::steady_clock::time_point _last_access;
        };

    public:
        RenderTexturePool() = default;
        ~RenderTexturePool();
        using RTPool = std::unordered_multimap<RTHash, RTInfo, RTHash::HashFunc>;
        ObjectId Add(RTHash hash, const TexturePoolKey &key, Ref<RenderTexture> rt, const FrameTicket &owner = {});
        std::optional<ObjectId> GetByIDHash(RTHash hash, const TexturePoolKey &key, const FrameTicket &owner = {});
        void ReleaseRT(RTHandle handle);
        void MarkRTSubmissionStarted(RTHandle handle);
        void ReleaseSubmittedRT(RTHandle handle, u64 submitted_fence);
        void CancelUnsubmittedRT(RTHandle handle) noexcept;
        Vector<RTHandle> SealStandaloneRTs();
        void RetireStandaloneRTs(const Vector<RTHandle> &leases, u64 submitted_fence);
        void FailStandaloneRTs(const Vector<RTHandle> &leases) noexcept;
        void RetireFrameRTs(const FrameTicket &owner, u64 submitted_fence);
        void FailFrameRTs(const FrameTicket &owner) noexcept;
        void TryCleanUp();
        void Register(RenderTexture *rt);
        void UnRegister(ObjectId rt_id);
        RenderTexture *Get(RTHandle handle);
        u32 Size() const
        {
            std::lock_guard lock(_mutex);
            return static_cast<u32>(_pool.size());
        }
        void CapturePoolStats(MemoryPoolStats &out) const;
        RTPool::iterator begin() { return _pool.begin(); }
        RTPool::iterator end() { return _pool.end(); }
        auto PersistentRTBegin() { return _persistent_rts.begin(); }
        auto PersistentRTEnd() { return _persistent_rts.end(); }

    private:
        static bool IsComplete(const RTInfo &info, u64 completed_fence);
        RTInfo &RequireLease(RTHandle handle);
        RTPool _pool;
        Map<ObjectId, RTInfo *> _lut_pool;
        Map<ObjectId, RenderTexture *> _persistent_rts;
        mutable std::mutex _mutex;
        std::thread::id _frontend_owner = std::this_thread::get_id();
        std::atomic<bool> _cleanup_requested{false};
    };

    extern AILU_API RenderTexturePool *g_pRenderTexturePool;
}
