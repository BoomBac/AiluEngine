#pragma once

#include "Render/Buffer.h"
#include "Render/LegacyFormat.h"
#include <stdexcept>

namespace Ailu::Render
{
    // Legacy DTO owns default views. Resource identity is the separate RHI descriptor; M9 migrates these view fields.
    inline BufferDesc NormalizeLegacyBufferDesc(BufferDesc desc)
    {
        constexpr u32 kKnownTargets = 0x7ff;
        if ((static_cast<u32>(desc._target) & ~kKnownTargets) != 0 || (desc._flags & ~0xfu) != 0)
            throw std::invalid_argument("Unknown legacy buffer target/flags");
        const u64 element_bytes = static_cast<u64>(desc._element_size) * desc._element_num;
        if (desc._size == 0)
        {
            if (element_bytes > UINT32_MAX) throw std::invalid_argument("Legacy buffer byte count exceeds u32; use RHI::BufferDesc");
            desc._size = static_cast<u32>(element_bytes);
        }
        if (desc._size == 0) throw std::invalid_argument("Buffer size must be nonzero");
        if (desc._target & EGPUBufferTarget::kRaytraceAS)
        {
            if (desc._target != EGPUBufferTarget::kRaytraceAS || desc._is_create_uav)
                throw std::invalid_argument("Acceleration structures require a dedicated target and no ordinary UAV view");
            desc._is_random_write = false;
        }
        if (desc._target & EGPUBufferTarget::kConstant)
        {
            if (desc._target != EGPUBufferTarget::kConstant) throw std::invalid_argument("Legacy constant buffer target cannot be combined");
            // The old constant path always selected UPLOAD and ignored its default writable flags.
            desc._flags = 0;
            desc._format = EALGFormat::kALGFormatUNKOWN;
        }
        else
        {
            if ((desc._target & EGPUBufferTarget::kRaw) && (desc._target & EGPUBufferTarget::kStructured))
                throw std::invalid_argument("Raw and structured are incompatible default view interpretations");
            // Existing ExecuteIndirect uses a separate count resource. Make that compatibility policy explicit, without mutating the physical desc.
            if (desc._target & (EGPUBufferTarget::kAppend | EGPUBufferTarget::kIndirectArguments)) desc._target |= EGPUBufferTarget::kCounter;
            if (desc._target & EGPUBufferTarget::kCounter)
            {
                if (desc._target & EGPUBufferTarget::kRaw) throw std::invalid_argument("Raw buffers cannot have a structured UAV counter");
                desc._is_random_write = true;
                desc._is_create_uav = true;
            }
            const bool structured = (desc._target & (EGPUBufferTarget::kStructured | EGPUBufferTarget::kCounter)) != 0;
            if (structured && (desc._element_size == 0 || desc._element_size > 2048 || desc._element_size % 4 != 0 ||
                               desc._element_num == 0 || element_bytes > desc._size))
                throw std::invalid_argument("Invalid structured buffer stride/count/range");
            if ((desc._target & EGPUBufferTarget::kRaw) && desc._size % 4 != 0)
                throw std::invalid_argument("Raw buffer size requires four-byte alignment");
            // Old read-only callers leave the constructor's create-UAV bit set; the old backend ignored it in this case.
            if (!desc._is_random_write) desc._is_create_uav = false;
            if (!structured && !(desc._target & (EGPUBufferTarget::kRaw | EGPUBufferTarget::kRaytraceAS)) &&
                (desc._is_create_srv || desc._is_create_uav))
            {
                RHI::EPixelFormat format;
                if (RHI::ToPixelFormat(desc._format, format) != RHI::EFormatStatus::kSuccess)
                    throw std::invalid_argument("Typed buffer views require a supported typed format");
                const auto &info = RHI::GetFormatInfo(format);
                if (info._is_compressed || RHI::HasAnyFlags(info._aspects, RHI::EFormatAspect::kDepth | RHI::EFormatAspect::kStencil) ||
                    info._is_srgb || desc._element_num == 0 ||
                    static_cast<u64>(desc._element_num) * info._bytes_per_block > desc._size)
                    throw std::invalid_argument("Invalid typed buffer view format/count/range");
            }
        }
        return desc;
    }

    inline RHI::BufferDesc RequireRhiBufferDesc(const BufferDesc &legacy)
    {
        const auto desc = NormalizeLegacyBufferDesc(legacy);
        RHI::BufferDesc physical;
        physical._size = desc._size;
        if (desc._target == EGPUBufferTarget::kRaytraceAS)
        {
            physical._usage = RHI::EBufferUsage::kAccelerationStructure;
            return physical;
        }
        physical._usage = RHI::EBufferUsage::kCopySource;
        if (desc._target == EGPUBufferTarget::kConstant)
        {
            physical._memory = RHI::EMemoryUsage::kCpuUpload;
            physical._usage |= RHI::EBufferUsage::kUniform;
        }
        else
        {
            physical._usage |= RHI::EBufferUsage::kCopyDestination;
            if (desc._target & EGPUBufferTarget::kVertex) physical._usage |= RHI::EBufferUsage::kVertex;
            if (desc._target & EGPUBufferTarget::kIndex) physical._usage |= RHI::EBufferUsage::kIndex;
            if (desc._target & EGPUBufferTarget::kIndirectArguments) physical._usage |= RHI::EBufferUsage::kIndirect;
            if (desc._target & EGPUBufferTarget::kRaytraceAS) physical._usage |= RHI::EBufferUsage::kAccelerationStructure;
            else if (desc._is_create_srv) physical._usage |= RHI::EBufferUsage::kShaderResource;
            if (desc._is_random_write) physical._usage |= RHI::EBufferUsage::kStorage;
        }
        if (const char *error = RHI::ValidateBufferDesc(physical)) throw std::invalid_argument(error);
        return RHI::NormalizeBufferDesc(physical);
    }
}
