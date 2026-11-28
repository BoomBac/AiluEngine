#include "BuildPipeline/BuildProfileStore.h"

#include "Assets/AssetPersistence.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <fstream>
#include <set>

namespace Ailu::Build
{
    namespace
    {
        bool ReadProfile(const Path &path, const String &name, rapidjson::Document &document, rapidjson::Value *&profile, String &error)
        {
            error.clear();
            if (name.empty() || name.find('\0') != String::npos)
            {
                error = "Expected a non-empty profile name without NUL characters";
                return false;
            }
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            const auto length = input ? input.tellg() : std::streampos(-1);
            if (length <= 0 || static_cast<u64>(length) > 4u * 1024u * 1024u)
            {
                error = "BuildProfiles.json is missing, empty or oversized";
                return false;
            }
            String text(static_cast<size_t>(length), '\0');
            input.seekg(0);
            if (!input.read(text.data(), static_cast<std::streamsize>(text.size())))
            {
                error = "BuildProfiles.json could not be read";
                return false;
            }
            document.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
            if (document.HasParseError() || !document.IsObject() || !document.HasMember("version") || !document["version"].IsUint() ||
                document["version"].GetUint() != 1u || !document.HasMember("profiles") || !document["profiles"].IsObject() ||
                !document["profiles"].HasMember(name.c_str()) || !document["profiles"][name.c_str()].IsObject())
            {
                error = "Expected BuildProfiles version 1 and an existing profile: " + name;
                return false;
            }
            profile = &document["profiles"][name.c_str()];
            return true;
        }
    }

    bool BuildProfileStore::ReadAdditionalAssets(const Path &path, const String &profile_name, Vector<String> &assets, String &error)
    {
        rapidjson::Document document;
        rapidjson::Value *profile = nullptr;
        if (!ReadProfile(path, profile_name, document, profile, error)) return false;
        assets.clear();
        if (!profile->HasMember("additionalAssets")) return true;
        const auto &array = (*profile)["additionalAssets"];
        if (!array.IsArray())
        {
            error = "additionalAssets must be an array";
            return false;
        }
        for (const auto &entry : array.GetArray())
        {
            if (!entry.IsString() || entry.GetStringLength() == 0u || String(entry.GetString(), entry.GetStringLength()).find('\0') != String::npos)
            {
                error = "additionalAssets entries must be non-empty asset URI/GUID strings";
                return false;
            }
            assets.emplace_back(entry.GetString(), entry.GetStringLength());
        }
        return true;
    }

    bool BuildProfileStore::WriteAdditionalAssets(const Path &path, const String &profile_name, const Vector<String> &assets, String &error)
    {
        rapidjson::Document document;
        rapidjson::Value *profile = nullptr;
        if (!ReadProfile(path, profile_name, document, profile, error)) return false;
        rapidjson::Value array(rapidjson::kArrayType);
        std::set<String> unique;
        for (const auto &asset : assets)
        {
            if (asset.empty() || asset.find('\0') != String::npos)
            {
                error = "Additional root must be a non-empty asset URI/GUID";
                return false;
            }
            if (!unique.emplace(asset).second) continue;
            rapidjson::Value value;
            value.SetString(asset.data(), static_cast<rapidjson::SizeType>(asset.size()), document.GetAllocator());
            array.PushBack(value, document.GetAllocator());
        }
        if (profile->HasMember("additionalAssets")) (*profile)["additionalAssets"].Swap(array);
        else profile->AddMember("additionalAssets", array, document.GetAllocator());
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        document.Accept(writer);
        if (!SaveAssetTextAtomically(StringView(buffer.GetString(), buffer.GetSize()), path))
        {
            error = "BuildProfiles.json could not be committed; the old file was retained";
            return false;
        }
        return true;
    }
}
