#pragma once

#include "Assets/AssetArtifact.h"
#include "BuildPipeline/BuildAssetGraph.h"

namespace Ailu::Build
{
    enum class ECookFormat : u8
    {
        kDocumentCompat,
        kTexturePayload,
        kMeshPayload,
        kAnimationPayload,
    };

    enum class ECookReason : u8
    {
        kCacheHit,
        kSourceChanged,
        kSettingsChanged,
        kDependencyChanged,
        kVersionChanged,
        kPayloadMissing,
        kIntegrityFailed,
        kNoTypedArtifact,
        kForced,
    };

    struct AILU_API CookAssetRecord
    {
        Guid _guid = Guid::EmptyGuid();
        String _type;
        String _cook_key;
        ECookFormat _requested_format = ECookFormat::kDocumentCompat;
        ECookFormat _format = ECookFormat::kDocumentCompat;
        ECookReason _reason = ECookReason::kPayloadMissing;
        WString _source_document_path;
        WString _payload_path;
        u64 _payload_size = 0u;
        String _payload_hash;
        AssetArtifactKey _artifact_key;
        bool _has_artifact_key = false;
        bool _cache_hit = false;
        bool _is_cooked = false;
    };

    struct AILU_API CookStats
    {
        u32 _asset_count = 0u;
        u32 _cache_hit_count = 0u;
        u32 _rebuilt_count = 0u;
        u32 _cooked_count = 0u;
        u32 _compatibility_count = 0u;
    };

    struct AILU_API CookRequest
    {
        WString _project_asset_root;
        WString _engine_asset_root;
        WString _project_library_root;
        WString _intermediate_root;
        String _platform;
        String _configuration;
        bool _force_rebuild = false;
    };

    struct AILU_API CookResult
    {
        bool _success = false;
        CookStats _stats;
        Vector<CookAssetRecord> _records;
        Vector<BuildDiagnostic> _diagnostics;
        WString _cache_root;
        WString _report_path;
    };

    class AILU_API CookPipeline final
    {
    public:
        static CookResult Execute(const BuildGraphResult &graph, const CookRequest &request);
    };

    AILU_API const char *CookFormatName(ECookFormat format);
    AILU_API const char *CookReasonName(ECookReason reason);
}
