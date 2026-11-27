#pragma once

#include "Render/Texture.h"

namespace Ailu::Render::LightTransport
{
    // Preserve the production seven-point candidate filter, including its legacy CPU texture sampling/failure semantics.
    inline bool HasEmissiveTriangleContribution(const Texture2D &texture, const Vector3f &emission,
                                                const Vector2f &uv0, const Vector2f &uv1, const Vector2f &uv2)
    {
        constexpr float kThreshold = 1.0e-4f;
        const Vector2f samples[] = {uv0, uv1, uv2, (uv0 + uv1) * 0.5f, (uv1 + uv2) * 0.5f,
                                    (uv2 + uv0) * 0.5f, (uv0 + uv1 + uv2) * (1.0f / 3.0f)};
        for (const auto &uv : samples)
        {
            Color value = Colors::kBlack;
            if (!texture.TryGetPixelBilinear(uv.x, uv.y, value))
                return true;
            const Vector3f emitted(emission.x * value.x, emission.y * value.y, emission.z * value.z);
            if (std::max(emitted.x, std::max(emitted.y, emitted.z)) > kThreshold)
                return true;
        }
        return false;
    }
}
