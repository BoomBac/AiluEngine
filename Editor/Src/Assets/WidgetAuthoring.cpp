#include "Assets/WidgetAuthoring.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"

#include "Assets/WidgetAsset.h"
#include "UI/WidgetEditing.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"

#include <Ext/rapidjson/inc/document.h>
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

        Result FromOperation(const AssetOperationResult &operation)
        {
            Result result;
            result._success = operation._success;
            result._reused = operation._reused;
            result._guid = operation._guid;
            result._code = operation._code.starts_with("asset_") ? "widget_" + operation._code.substr(6u) : operation._code;
            result._message = operation._message;
            return result;
        }

        bool ResolveWidgetPath(const String &input, String &uri, fs::path &path, String &error)
        {
            return AssetSystem::Get().Authoring().ResolveWritablePath(input, uri, path, error) && uri.ends_with(".alasset");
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

    }

    Result Create(const String &asset_uri, const String &widget_json)
    {
        String uri;
        fs::path path;
        String error;
        if (!ResolveWidgetPath(asset_uri, uri, path, error))
            return Failure("widget_path_invalid", "Expected a writable project://*.alasset path: " + asset_uri + "; " + error);
        Result validation;
        auto widget = MakeRef<WidgetAsset>(PathUtils::ToUtf8(path.stem()));
        if (!widget_json.empty())
        {
            rapidjson::Document body;
            body.Parse(widget_json.data(), widget_json.size());
            if (body.HasParseError() || !body.IsObject() || body.HasMember("_header"))
                return Failure("widget_body_invalid", "Widget body must be an object without _header: " + uri);
            if (!ValidateWidgetAuthoringJson(widget_json, path.wstring(), validation._diagnostics))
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
        if (AssetSystem::Get().Database().Find(uri).has_value())
        {
            if (!ValidateWidgetDocumentFile(path.wstring(), validation._diagnostics))
            {
                validation._code = "widget_validation_failed";
                validation._message = "Registered Widget document is invalid: " + uri;
                return validation;
            }
            Result result = FromOperation(AssetSystem::Get().Authoring().RegisterDocument(uri, WidgetAsset::StaticType()));
            if (result._success && !widget_json.empty() && Body(*AssetSystem::Get().LoadSnapshot<WidgetAsset>(result._guid)) != Body(*widget))
                return Failure("widget_content_conflict", "Existing Widget content differs; edit and save it without replacing its identity: " + uri);
            return result;
        }
        return FromOperation(AssetSystem::Get().Authoring().CreateAndSave(uri, widget));
    }

    Result RegisterExisting(const String &asset_uri)
    {
        String uri;
        fs::path path;
        String error;
        if (!ResolveWidgetPath(asset_uri, uri, path, error))
            return Failure("widget_path_invalid", "Expected a writable project://*.alasset path: " + asset_uri + "; " + error);
        Result validation;
        if (!ValidateWidgetDocumentFile(path.wstring(), validation._diagnostics))
        {
            validation._code = "widget_validation_failed";
            validation._message = "Widget document is invalid: " + uri;
            return validation;
        }
        return FromOperation(AssetSystem::Get().Authoring().RegisterDocument(uri, WidgetAsset::StaticType()));
    }
}
