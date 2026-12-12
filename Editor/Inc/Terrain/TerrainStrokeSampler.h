#pragma once

#include "Terrain/TerrainAuthoring.h"

namespace Ailu::Editor
{
    class TerrainStrokeSampler final
    {
    public:
        static constexpr f32 kFixedStepSeconds = 1.0f / 60.0f;
        static constexpr f32 kMaxFrameDeltaSeconds = 0.1f;
        static constexpr u32 kMaxSamples = 65536u;

        void Begin(Math::Vector2f position);
        bool BreakPath(Vector<TerrainStrokeSample> &samples, String *error = nullptr);
        bool AddFrame(Math::Vector2f position, f32 delta_time, f32 max_distance, u8 flags,
                      Vector<TerrainStrokeSample> &samples, String *error = nullptr);
        bool Finish(Math::Vector2f position, f32 max_distance, u8 flags,
                    Vector<TerrainStrokeSample> &samples, String *error = nullptr);

    private:
        bool EmitPath(Math::Vector2f start, Math::Vector2f end, f32 duration, f32 max_distance, u8 flags,
                      Vector<TerrainStrokeSample> &samples, String *error);
        Math::Vector2f _last_position = Math::Vector2f::kZero;
        Math::Vector2f _slice_start_position = Math::Vector2f::kZero;
        f32 _remainder = 0.0f;
        f32 _max_distance = 0.0f;
        u8 _last_flags = 0u;
        bool _has_position = false;
        bool _has_samples = false;
    };
}
