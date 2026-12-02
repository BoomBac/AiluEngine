#pragma once
#ifndef __AUDIO_CLIP_H__
#define __AUDIO_CLIP_H__

#include "Audio/AudioTypes.h"
#include "Objects/Object.h"
#include "Framework/Common/CpuPayload.h"
#include "generated/AudioClip.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API AudioClip : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()

    public:
        CpuPayloadUsage GetCpuPayloadUsage() const override
        {
            auto usage = CpuPayloadUsage::Known("Owned format/load metadata and external runtime path; PCM/decoder/playback buffers belong to Audio backend");
            const u64 info_bytes = sizeof(_load_mode) + sizeof(_channel_mode) + sizeof(_force_mono) + sizeof(_duration) +
                                   sizeof(_sample_rate) + sizeof(_channel_count);
            usage.AddBytes(info_bytes, info_bytes);
            usage.AddString(_runtime_path);
            return usage;
        }
        APROPERTY()
        EAudioLoadMode _load_mode = EAudioLoadMode::kMemory;
        APROPERTY()
        EAudioChannelMode _channel_mode = EAudioChannelMode::kAuto;
        APROPERTY()
        bool _force_mono = false;
        APROPERTY()
        f32 _duration = 0.0f;
        APROPERTY()
        u32 _sample_rate = 0u;
        APROPERTY()
        u32 _channel_count = 0u;
        APROPERTY()
        String _runtime_path;
    };
}// namespace Ailu

#endif// __AUDIO_CLIP_H__
