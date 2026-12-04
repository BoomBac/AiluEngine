#include "Assets/Asset.h"

#include "Framework/Common/Path.h"
#include "Framework/Core/StringEncoding.h"

#include <stdexcept>

namespace Ailu
{
    Asset::Asset(const Type *type, StringView asset_path) : Asset(Guid::Generate(), type, asset_path) {}

    Asset::Asset(Guid guid, const Type *type, StringView asset_path)
    {
        WString validated;
        if (asset_path.find('\0') != StringView::npos || !Utf8ToWide(asset_path, validated))
        {
            throw std::invalid_argument("Asset: invalid UTF-8 logical URI");
        }
        _candidate_record._guid = std::move(guid);
        _candidate_record._type = type;
        _candidate_record._uri = asset_path;
        _candidate_record._name = PathUtils::GetFileName(_candidate_record._uri);
        if (asset_path.starts_with("engine://"))
        {
            _candidate_record._domain = EAssetDomain::kEngine;
        }
        else if (asset_path.starts_with("editor://"))
        {
            _candidate_record._domain = EAssetDomain::kEditor;
        }
    }

    AssetRecord Asset::Record() const
    {
        if (_database == nullptr)
        {
            return _candidate_record;
        }
        const auto record = _database->Find(_guid);
        if (!record)
        {
            throw std::logic_error("Registered Asset has no catalog identity");
        }
        return *record;
    }

    AssetRecord &Asset::CandidateRecord()
    {
        if (_database != nullptr)
        {
            throw std::logic_error("Registered Asset metadata must be changed through AssetDatabase");
        }
        return _candidate_record;
    }

    void Asset::BindDatabase(AssetDatabase *database)
    {
        if (database == nullptr || (_database != nullptr && _database != database))
        {
            throw std::logic_error("Asset requires its owning database");
        }
        const Guid guid = GetGuid();
        if (!database->Find(guid))
        {
            throw std::logic_error("Asset must be registered before binding its payload adapter");
        }
        _guid = guid;
        _database = database;
        _candidate_record = {};
        _candidate_edit = {};
    }

    void Asset::CopyFrom(const Asset &other)
    {
        _addi_info = other._addi_info;
        _p_obj = other._p_obj;
        _artifact_key = other._artifact_key;
        if (_database == nullptr)
        {
            _candidate_record = other.Record();
        }
    }

    void Asset::AssignGuid(const Guid &guid)
    {
        if (_database != nullptr)
        {
            if (_guid != guid)
            {
                throw std::logic_error("Registered Asset GUID cannot change");
            }
            return;
        }
        _candidate_record._guid = guid;
    }

    String Asset::Name() const
    {
        return Record()._name;
    }

    void Asset::Name(const String &name)
    {
        if (_database == nullptr)
        {
            _candidate_record._name = name;
            return;
        }
        auto record = Record();
        record._name = name;
        if (const auto result = _database->Update(std::move(record)); !result)
        {
            throw std::logic_error(result._message);
        }
    }

    AssetEditState Asset::EditState() const
    {
        if (_database == nullptr)
        {
            return _candidate_edit;
        }
        const auto state = _database->GetEditState(_guid);
        if (!state)
        {
            throw std::logic_error("Registered Asset has no catalog edit state");
        }
        return *state;
    }

    void Asset::StoreEditState(AssetEditState state)
    {
        if (_database == nullptr)
        {
            _candidate_edit = state;
        }
        else if (const auto result = _database->SetEditState(_guid, state); !result)
        {
            throw std::logic_error(result._message);
        }
    }

    Asset::Revision Asset::MarkModified()
    {
        auto state = EditState();
        const auto revision = state.MarkModified();
        StoreEditState(state);
        return revision;
    }

    void Asset::RestoreRevision(Revision revision)
    {
        auto state = EditState();
        state.RestoreRevision(revision);
        StoreEditState(state);
    }

    void Asset::MarkSaved(Revision revision)
    {
        auto state = EditState();
        state.MarkSaved(revision);
        StoreEditState(state);
    }
}
