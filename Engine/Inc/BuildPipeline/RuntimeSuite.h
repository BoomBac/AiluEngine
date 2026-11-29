#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu::Build
{
    struct AILU_API RuntimeSuiteFile
    {
        String _path;
        String _role;
        String _sha256;
        u64 _size = 0u;
    };

    struct AILU_API RuntimeSuite
    {
        u32 _version = 1u;
        String _suite_id;
        String _configuration;
        String _player_path;
        String _engine_path;
        String _player_identity;
        String _engine_identity;
        Vector<RuntimeSuiteFile> _files;
    };

    class AILU_API RuntimeSuiteReader final
    {
    public:
        static String Sha256File(const WString &path, u64 *size = nullptr);
        static bool ReadIdentity(const WString &path, String &identity_json, String &error);
        static bool InspectEngineImports(const WString &player, const WString &engine, Vector<String> &missing, String &error);
        static bool ValidatePair(const WString &player, const WString &engine, String &player_identity, String &engine_identity, String &error);
        static bool Load(const WString &record_path, RuntimeSuite &suite, String &error);
    };

    class AILU_API RuntimeSuiteProducer final
    {
    public:
        // Only the official producer seals a completed candidate. Embedded Player-to-Engine binding is still mandatory.
        static bool Seal(const WString &suite_root, const String &player_name, const String &engine_name, String &error);
    };
}
