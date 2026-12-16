#include "Objects/Serialize.h"
#include "Objects/SerializationDiagnostics.h"
#include "Objects/Type.h"
#include "Framework/Common/Log.h"

namespace Ailu
{
    bool IsSerializationDiagnosticEnabled(bool warning)
    {
        return LogMgr::Get().IsEnabled(warning ? ELogLevel::kWarning : ELogLevel::kError);
    }

    void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format)
    {
        LogMgr::Get().LogMsg(warning ? ELogLevel::kWarning : ELogLevel::kError, loc, function, format);
    }

    void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format, std::string_view value)
    {
        LogMgr::Get().LogMsg(warning ? ELogLevel::kWarning : ELogLevel::kError, loc, function, format, value);
    }

    void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format,
                                       std::string_view first, std::string_view second)
    {
        LogMgr::Get().LogMsg(warning ? ELogLevel::kWarning : ELogLevel::kError, loc, function, format, first, second);
    }

    void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format, u64 value)
    {
        LogMgr::Get().LogMsg(warning ? ELogLevel::kWarning : ELogLevel::kError, loc, function, format, value);
    }

    void ReportSerializationDiagnostic(bool warning, const std::source_location &loc, const char *function, const char *format, u64 first, u64 second)
    {
        LogMgr::Get().LogMsg(warning ? ELogLevel::kWarning : ELogLevel::kError, loc, function, format, first, second);
    }

    const String &GetReflectedEnumValueName(const Enum *enum_type, u32 index)
    {
        return enum_type->GetNameByIndex(index);
    }

    i32 GetReflectedEnumValueIndex(const Enum *enum_type, const String &value)
    {
        return enum_type->GetIndexByName(value);
    }

    const String &GetReflectedEnumTypeName(const Enum *enum_type)
    {
        return enum_type->Name();
    }

    void SerializeReflectedProperties(const Type *type, void *instance, FArchive &archive)
    {
        for (const PropertyInfo &property: type->GetProperties())
        {
            property.Serialize(instance, archive);
        }
    }

    void DeserializeReflectedProperties(const Type *type, void *instance, FArchive &archive)
    {
        for (const PropertyInfo &property: type->GetProperties())
        {
            property.Deserialize(instance, archive);
        }
    }

    Object *CreateReflectedObject(const String &type_name, bool &type_found)
    {
        const Type *object_type = Type::Find(type_name);
        type_found = object_type != nullptr;
        return object_type != nullptr ? object_type->CreateInstance<Object>() : nullptr;
    }

    void SerializeObject::Serialize(FArchive &ar)
    {
        const Type *class_type = GetType();
        if (FStructedArchive *structured_archive = dynamic_cast<FStructedArchive *>(&ar); structured_archive != nullptr)
        {
            structured_archive->BeginObject("_type_name");
            *structured_archive << class_type->FullName();
            structured_archive->EndObject();
        }

        while (class_type != nullptr)
        {
            for (const PropertyInfo &property: class_type->GetProperties())
                property.Serialize(this, ar);
            class_type = class_type->BaseType();
        }
    }

    void SerializeObject::Deserialize(FArchive &ar)
    {
        const Type *class_type = GetType();
        auto *structured_archive = dynamic_cast<FStructedArchive *>(&ar);
        while (class_type != nullptr)
        {
            for (const PropertyInfo &property: class_type->GetProperties())
            {
                // Object identity is runtime metadata.  It was not written by older UI/resource
                // documents, so retain constructor defaults when those legacy fields are absent.
                if (class_type == Object::StaticType() && structured_archive != nullptr &&
                    !structured_archive->HasField(property.Name()))
                    continue;
                property.Deserialize(this, ar);
            }
            class_type = class_type->BaseType();
        }
    }
}
