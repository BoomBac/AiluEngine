#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/ThreadPool.h"
#include <fstream>

namespace Ailu::Test
{
    inline AssetRecord ReadFixtureRecord(const Path &path, String uri, const Type *type)
    {
        AssetDocumentHeader header;
        LoadAssetDocumentHeader(path.wstring(), header);
        AssetRecord record;
        record._guid = Guid(header._guid);
        record._uri = std::move(uri);
        record._type = type;
        record._name = header._asset_name;
        record._dependencies = header._dependencies;
        return record;
    }

    // Direct handler tests exercise serialization/validation, independently of the coordinator tests.
    // Prepare still runs on the real background pool; owner integration receives only exact resident snapshots supplied by the fixture.
    inline AssetLoadResult LoadFixtureCandidate(IAssetHandler &handler, AssetLoadContext context)
    {
        AssetPrepareContext prepare;
        prepare._record = context._record;
        prepare._system_path = context._system_path;
        prepare._derived_data_cache = context._derived_data_cache;
        prepare._runtime_payload_path = context._runtime_payload_path;
        prepare._runtime_artifact_key = context._runtime_artifact_key;
        prepare._has_runtime_payload = context._has_runtime_payload;
        prepare._force_reimport = context._force_reimport;
        if (context._storage)
        {
            for (const auto &mount : context._storage->Mounts())
            {
                prepare._mount_roots.emplace_back(mount._scheme, mount._asset_root);
            }
        }
        context._prepared = Core::ThreadPool::Get().Enqueue([&handler, prepare]() { return handler.Prepare(prepare); }).get();
        return handler.Load(context);
    }

    // Handlers return bytes. A test fixture explicitly persists those bytes without publishing any payload.
    inline bool WriteFixtureDocument(const Path &path, const AssetSaveResult &result)
    {
        if (!result)
            return false;
        std::filesystem::create_directories(path.parent_path());
        if (result._mesh_sidecar)
        {
            std::ofstream sidecar(Path(path.wstring() + L".almesh"), std::ios::binary);
            sidecar.write(reinterpret_cast<const char *>(result._mesh_sidecar->data()), result._mesh_sidecar->size());
            if (!sidecar.good())
                return false;
        }
        std::ofstream document(path, std::ios::binary);
        document.write(result._document.data(), result._document.size());
        return document.good();
    }
}
