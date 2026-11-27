#pragma once

#include "Render/LightTransport/CpuTextureSnapshot.h"
#include "Render/LightTransport/CpuEnvironmentSnapshot.h"
#include "Framework/Core/String.h"
#include "Framework/Platform/Api.h"

namespace Ailu::Render
{
    class Texture2D;
    class CubeMap;
    class RenderTexture;
    struct EnvironmentRuntimeData;
    struct SamplerDesc;
}

namespace Ailu::Render::LightTransport
{
    // CPU-backed asset extraction, owner thread only. Owns decoded linear texels; no implicit GPU readback or asset cache.
    // On failure the previous output remains intact, and missing/unfilled/unsupported source data is an explicit error.
    AILU_API bool BuildCpuTextureSnapshot(const Texture2D &texture, CpuTextureSnapshot &snapshot, String &error);
    AILU_API bool BuildCpuTextureSampler(const SamplerDesc &source, CpuTextureSampler &sampler, String &error);
    AILU_API bool BuildCpuEnvironmentSnapshot(const CubeMap &texture, CpuEnvironmentSnapshot &snapshot, String &error,
                                               uint distribution_resolution = 64u, float rotation = 0.0f, float intensity = 1.0f);
    // Explicit synchronous GPU extraction, owner thread only, after the producer graph has been submitted.
    // Reads six mip-zero faces of the actual generated cube. No persistent GPU/asset reference is retained by the snapshot.
    AILU_API bool BuildCpuEnvironmentSnapshot(RenderTexture &texture, CpuEnvironmentSnapshot &snapshot, String &error,
                                               uint distribution_resolution = 64u, float rotation = 0.0f, float intensity = 1.0f);
    // Uses the published sky cubemap and applies the runtime rotation/intensity once during CPU evaluation, not in stored texels.
    AILU_API bool BuildCpuEnvironmentSnapshot(const EnvironmentRuntimeData &environment, CpuEnvironmentSnapshot &snapshot, String &error,
                                               uint distribution_resolution = 64u);
}
