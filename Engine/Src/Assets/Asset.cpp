#include "Assets/Asset.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/StringEncoding.h"
#include <stdexcept>
#include "pch.h"

namespace Ailu
{

    Asset::Asset(const Type *type, StringView asset_path) : Asset(Guid::Generate(), type, asset_path) {}

    Asset::Asset(Guid guid, const Type *type, StringView asset_path) : _guid(guid), _asset_type(type)
    {
        WString validated;
        if (asset_path.find('\0') != StringView::npos || !Utf8ToWide(asset_path, validated))
            throw std::invalid_argument("Asset: invalid UTF-8 logical URI");
        _asset_path = asset_path;
        _name = PathUtils::GetFileName(_asset_path);
    }

    void Asset::CopyFrom(const Asset &other)
    {
        _addi_info = other._addi_info;
        _external_asset_path = other._external_asset_path;
        _p_obj = other._p_obj;
        _guid = other._guid;
        _asset_path = other._asset_path;
        _asset_type = other._asset_type;
        _name = other._name;
        _domain = other._domain;
        _artifact_key = other._artifact_key;
        _dependencies = other._dependencies;
    }

    void Asset::AssignGuid(const Guid &guid)
    {
        _guid = guid;
    }

    Asset::~Asset()
    {
    }
}// namespace Ailu
