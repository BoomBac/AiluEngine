#pragma once

#include "Render/DrawSubmission.h"
#include <unordered_map>

namespace Ailu::Render
{
    class DrawSubmissionRegistry
    {
    public:
        static DrawSubmissionRegistry &Get();
        u32 InternPipeline(const DrawPipelineStateKey &key);
        u32 InternMaterial(const MaterialStateKey &key);
        u32 InternGeometry(const DrawGeometryKey &key);
        u32 InternBucket(const DrawStateBucketKey &key);

    private:
        std::unordered_map<DrawPipelineStateKey, u32> _pipelines;
        std::unordered_map<MaterialStateKey, u32> _materials;
        std::unordered_map<DrawGeometryKey, u32> _geometries;
        std::unordered_map<DrawStateBucketKey, u32> _buckets;
    };
}
