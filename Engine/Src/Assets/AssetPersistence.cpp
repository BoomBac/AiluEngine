#include "Assets/AssetPersistence.h"

#include "Framework/Math/Guid.h"
#include "Objects/JsonArchive.h"

#include <Windows.h>
#include <filesystem>

namespace Ailu
{
    bool SaveAssetArchiveAtomically(JsonArchive &archive, const Path &path)
    {
        namespace fs = std::filesystem;
        if (path.empty())
            return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        const bool exists = attributes != INVALID_FILE_ATTRIBUTES;
        if (exists && (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY)) != 0u)
            return false;
        Path temporary = path;
        temporary += Path(".pending-" + Guid::Generate().ToString());
        bool saved = false;
        try
        {
            if (archive.Save(temporary))
                saved = exists ? ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0u, nullptr, nullptr) != FALSE
                               : MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        }
        catch (...)
        {
            std::error_code error;
            fs::remove(temporary, error);
            return false;
        }
        std::error_code error;
        fs::remove(temporary, error);
        return saved;
    }
}
