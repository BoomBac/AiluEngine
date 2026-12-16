#include "Framework/Common/Profiler.h"
#include "Assets/AssetPersistence.h"

#include "Framework/Math/Guid.h"
#include "Objects/JsonArchive.h"

#include <Windows.h>
#include <filesystem>
#include <fstream>

namespace Ailu
{
    namespace
    {
        template<class Writer>
        bool SaveAtomically(const Path &path, Writer &&write)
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
                if (write(temporary))
                {
                    CpuDiagnosticScope replacement_scope("asset.atomic_replacement");
                    saved = exists ? ReplaceFileW(path.c_str(), temporary.c_str(), nullptr, 0u, nullptr, nullptr) != FALSE
                                   : MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
                }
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

    bool SaveAssetArchiveAtomically(JsonArchive &archive, const Path &path)
    {
        return SaveAtomically(path, [&archive](const Path &temporary) { return archive.Save(temporary); });
    }

    bool SaveAssetTextAtomically(StringView text, const Path &path)
    {
        CpuDiagnosticScope diagnostic_scope("asset.write_atomic_text");
        PROFILE_BLOCK_CPU("asset.write_atomic_text");
        return SaveAtomically(path, [text](const Path &temporary)
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
            output.flush();
            const bool written = output.good();
            output.close();
            if (written && !output.fail())
            {
                CpuDiagnosticCollector::Count("asset.file_write.completed");
                CpuDiagnosticCollector::Count("asset.file_write.bytes", text.size());
            }
            else
                CpuDiagnosticCollector::Count("asset.file_write.failures");
            return written && !output.fail();
        });
    }
}
