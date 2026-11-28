#include "Assets/WidgetAuthoring.h"

#include "Assets/AssetHandlers.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include "Objects/JsonArchive.h"

#include <Ext/rapidjson/inc/document.h>
#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>

namespace Ailu::Editor::WidgetAuthoring
{
    namespace
    {
        namespace fs = std::filesystem;

        Result Failure(const char *code, const String &message)
        {
            Result result;
            result._code = code;
            result._message = message;
            return result;
        }

        bool Resolve(const String &input, String &uri, fs::path &path)
        {
            if (!input.starts_with("project://") || !ResourceMgr::TryNormalizeAssetUri(input, uri, EAssetDomain::kProject) ||
                !uri.starts_with("project://") || !uri.ends_with(".alasset") ||
                !ResourceMgr::TryResolveAssetUri(uri, path, EAssetDomain::kProject))
                return false;
            // Win32 trailing-dot/space aliases and reparse directories must not redirect a project write.
            fs::path cursor = path.root_path();
            for (const auto &part : path.relative_path())
            {
                const WString text = part.wstring();
                if (text.empty() || text.back() == L'.' || text.back() == L' ' || text.find(L':') != WString::npos)
                    return false;
                if (std::any_of(text.begin(), text.end(), [](wchar_t value)
                    { return value < 32 || WStringView(L"<>\"|?*").find(value) != WStringView::npos; }))
                    return false;
                WString base = text.substr(0u, text.find(L'.'));
                while (!base.empty() && base.back() == L' ') base.pop_back();
                std::transform(base.begin(), base.end(), base.begin(), [](wchar_t value) { return static_cast<wchar_t>(std::towupper(value)); });
                if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" ||
                    (base.size() == 4u && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
                     ((base[3] >= L'1' && base[3] <= L'9') || base[3] == L'\u00b9' || base[3] == L'\u00b2' || base[3] == L'\u00b3')))
                    return false;
                cursor /= part;
                const DWORD attributes = GetFileAttributesW(cursor.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return false;
            }
            return true;
        }

        String Body(const WidgetAsset &asset)
        {
            WidgetAssetDocument document;
            document._design_size = asset.DesignSize();
            document._root = asset.RootRef();
            JsonArchive archive;
            for (const auto &property : document.GetType()->GetProperties())
                if (property.Name() != "_header") property.Serialize(&document, archive);
            return archive.SaveToString();
        }

        Asset *FindGuid(const Guid &guid)
        {
            auto &resources = ResourceMgr::Get();
            for (auto it = resources.Begin(); it != resources.End(); ++it)
                if (it->second->GetGuid() == guid) return it->second.get();
            return nullptr;
        }

        Result Reuse(Asset *asset, const String &uri)
        {
            if (asset->_asset_type != WidgetAsset::StaticType())
                return Failure("widget_path_conflict", "A different asset type owns " + uri);
            const auto path = ResourceMgr::GetResSysPath(uri);
            Result result;
            if (!ValidateWidgetDocumentFile(path.wstring(), result._diagnostics))
            {
                result._code = "widget_validation_failed";
                result._message = "Registered Widget document is invalid: " + uri;
                return result;
            }
            AssetDocumentHeader header;
            if (!LoadAssetDocumentHeader(path.wstring(), header) || Guid(header._guid) != asset->GetGuid() ||
                header._asset_type != WidgetAsset::StaticType()->FullName())
                return Failure("widget_path_conflict", "Registered URI and document identity differ: " + uri);
            if (asset->_p_obj == nullptr && ResourceMgr::Get().Load<WidgetAsset>(uri) == nullptr)
                return Failure("widget_load_failed", "Registered Widget could not be loaded: " + uri);
            result._success = true;
            result._reused = true;
            result._asset = asset;
            return result;
        }

        Result Publish(Scope<Asset> candidate, const fs::path &path, bool new_file)
        {
            auto &resources = ResourceMgr::Get();
            const String uri = candidate->_asset_path;
            // Persist a borrowed candidate before publishing it. CreateAsset's pending-save queue is intentionally not involved in rollback.
            if (new_file && !resources.SaveAsset(candidate.get()))
            {
                std::error_code ec;
                fs::remove(path, ec);
                return Failure(ec ? "widget_rollback_failed" : "widget_save_failed", "Could not save Widget: " + uri);
            }
            if (!resources.SaveAssetDB(EAssetDomain::kProject, candidate.get()))
            {
                std::error_code ec;
                if (new_file) fs::remove(path, ec);
                return Failure(ec ? "widget_rollback_failed" : "widget_database_save_failed", "Could not persist Widget registration: " + uri);
            }
            Asset *asset = resources.RegisterAsset(std::move(candidate), false);
            if (asset == nullptr)
            {
                const bool restored = resources.SaveAssetDB(EAssetDomain::kProject);
                std::error_code ec;
                if (new_file) fs::remove(path, ec);
                return Failure(restored && !ec ? "widget_registration_failed" : "widget_rollback_failed", "Could not publish Widget: " + uri);
            }
            resources.RegisterResource(uri, asset->_p_obj);
            AssetDocumentHeader header;
            if (LoadAssetDocumentHeader(path.wstring(), header))
                resources.GetMutableAssetRegistry().SetDependencies(resources.GetOrCreateAssetHandle<Object>(asset->GetGuid()), header._dependencies);
            Result result;
            result._success = true;
            result._asset = asset;
            return result;
        }
    }

    Result Create(const String &asset_uri, const String &widget_json)
    {
        String uri;
        fs::path path;
        if (!Resolve(asset_uri, uri, path))
            return Failure("widget_path_invalid", "Expected a mounted, unaliased project://*.alasset path: " + asset_uri);
        Result validation;
        auto widget = MakeRef<WidgetAsset>(PathUtils::ToUtf8(path.stem()));
        if (!widget_json.empty())
        {
            rapidjson::Document body;
            body.Parse(widget_json.data(), widget_json.size());
            if (body.HasParseError() || !body.IsObject() || body.HasMember("_header"))
                return Failure("widget_body_invalid", "Widget body must be an object without _header: " + uri);
            if (!ValidateWidgetDocumentJson(widget_json, path.wstring(), validation._diagnostics))
            {
                validation._code = "widget_validation_failed";
                validation._message = "Widget control tree is invalid: " + uri;
                return validation;
            }
            JsonArchive archive;
            WidgetAssetDocument document;
            if (!archive.LoadFromString(widget_json)) return Failure("widget_body_invalid", "Cannot read Widget body: " + uri);
            try
            {
                for (const auto &property : document.GetType()->GetProperties())
                    if (property.Name() != "_header") property.Deserialize(&document, archive);
            }
            catch (const std::exception &exception)
            {
                return Failure("widget_body_invalid", "Cannot deserialize " + uri + ": " + exception.what());
            }
            widget->SetDesignSize(document._design_size);
            widget->SetRoot(std::move(document._root));
        }
        if (!ValidateWidgetAsset(*widget, path.wstring(), validation._diagnostics))
        {
            validation._code = "widget_validation_failed";
            validation._message = "Widget control tree is invalid: " + uri;
            return validation;
        }
        if (Asset *existing = ResourceMgr::Get().GetAsset(uri))
        {
            Result result = Reuse(existing, uri);
            if (result._success && !widget_json.empty() && Body(*existing->As<WidgetAsset>()) != Body(*widget))
                return Failure("widget_content_conflict", "Existing Widget content differs; edit and save it without replacing its identity: " + uri);
            return result;
        }
        std::error_code ec;
        if (fs::exists(path, ec) || ec)
            return Failure("widget_file_exists", "A document already exists; use register_existing to preserve its GUID: " + uri);
        fs::create_directories(path.parent_path(), ec);
        if (ec) return Failure("widget_directory_failed", "Cannot create Widget directory: " + uri);
        auto candidate = MakeScope<Asset>(WidgetAsset::StaticType(), uri);
        candidate->_p_obj = widget;
        candidate->_domain = EAssetDomain::kProject;
        candidate->MarkDirty();
        return Publish(std::move(candidate), path, true);
    }

    Result RegisterExisting(const String &asset_uri)
    {
        String uri;
        fs::path path;
        if (!Resolve(asset_uri, uri, path))
            return Failure("widget_path_invalid", "Expected a mounted, unaliased project://*.alasset path: " + asset_uri);
        Result validation;
        if (!ValidateWidgetDocumentFile(path.wstring(), validation._diagnostics))
        {
            validation._code = "widget_validation_failed";
            validation._message = "Widget document is invalid: " + uri;
            return validation;
        }
        AssetDocumentHeader header;
        if (!LoadAssetDocumentHeader(path.wstring(), header) || header._format_version != kSerializedAssetDocumentVersion ||
            header._asset_type != WidgetAsset::StaticType()->FullName() || header._guid.size() != 36u)
            return Failure("widget_header_invalid", "A valid WidgetAsset header and stable GUID are required: " + uri);
        for (size_t index = 0u; index < header._guid.size(); ++index)
        {
            const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
            if (separator ? header._guid[index] != '-' : !std::isxdigit(static_cast<unsigned char>(header._guid[index])))
                return Failure("widget_header_invalid", "Malformed Widget GUID: " + uri);
        }
        if (Guid(header._guid).IsEmpty()) return Failure("widget_header_invalid", "Empty Widget GUID: " + uri);
        if (Asset *owner = FindGuid(Guid(header._guid)); owner != nullptr && owner->_asset_path != uri)
            return Failure("widget_guid_conflict", "Widget GUID is already owned by " + owner->_asset_path + "; requested " + uri);
        if (Asset *existing = ResourceMgr::Get().GetAsset(uri))
        {
            if (existing->GetGuid() != Guid(header._guid))
                return Failure("widget_path_conflict", "Registered URI and document GUID differ: " + uri);
            return Reuse(existing, uri);
        }
        WidgetAssetHandler handler;
        AssetLoadContext context;
        context._resource_mgr = &ResourceMgr::Get();
        context._asset_path = uri;
        context._system_path = path;
        auto candidate = static_cast<IAssetHandler &>(handler).Load(context);
        if (candidate == nullptr) return Failure("widget_load_failed", "Cannot load Widget: " + uri);
        return Publish(std::move(candidate), path, false);
    }
}
