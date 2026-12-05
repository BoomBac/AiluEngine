#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDocument.h"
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
