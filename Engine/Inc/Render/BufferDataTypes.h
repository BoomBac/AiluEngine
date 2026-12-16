#pragma once

#include "Render/GpuResource.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"

namespace Ailu::Render
{
    struct FrameUploadAllocation
    {
        GpuResource *_owner = nullptr;
        void *_cpu_ptr = nullptr;
        u64 _gpu_handle = 0u;
        NativeHandle _native_page{};
        u32 _offset = 0u;
        u32 _size = 0u;
        u32 _frame_slot = 0u;
    };

    // Recording-owned uploads never borrow a frontend frame slot. The caller retains owner through native recording.
    AILU_API FrameUploadAllocation AllocPersistentUpload(u32 size, u32 alignment, Ref<GpuResource> &owner, const String &name);

    struct BufferDataVersion
    {
        FrameUploadAllocation _upload;
        u64 _generation = 0u;
        u32 _size = 0u;
        bool _persistent_upload = false;

        [[nodiscard]] AILU_API Ref<GpuResource> PinUploadOwner() const;

        [[nodiscard]] bool IsValid() const
        {
            return _upload._owner != nullptr && _upload._native_page._res != nullptr && _size != 0u;
        }
    };

}
