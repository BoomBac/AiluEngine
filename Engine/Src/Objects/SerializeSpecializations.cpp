#include "Framework/Common/StringConversion.h"
#include "Objects/Serialize.h"
#include "Objects/SerializeSpecializations.h"

namespace Ailu
{
    namespace Detail
    {
        FStructedArchive *RequireStructedArchiveImpl(FArchive &ar, const char *action, const char *func_name, std::source_location location)
        {
            auto *sar = dynamic_cast<FStructedArchive *>(&ar);
            if (sar == nullptr && IsSerializationDiagnosticEnabled(false))
            {
                ReportSerializationDiagnostic(false, location, func_name, "SerializerWrapper container {} requires FStructedArchive", action);
            }
            return sar;
        }
    }// namespace Detail

    #define EXPORT_TEMPLATE_SPECIALIZATION(type) template struct AILU_API SerializerWrapper<type>;
    void SerializerWrapper<String>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(String)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name)
            sar->BeginObject(*name);
        ar << *static_cast<String *>(data);
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<String>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(String)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name && sar->IsLoading() && !sar->HasField(*name))
            return;
        if (sar && name)
            sar->BeginObject(*name);
        ar >> *static_cast<String *>(data);
        if (sar && name)
            sar->EndObject();
    }


    void SerializerWrapper<WString>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(WString)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name)
            sar->BeginObject(*name);
        String value = ToChar(*static_cast<WString *>(data));
        ar << value;
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<WString>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(WString)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name && sar->IsLoading() && !sar->HasField(*name))
            return;
        if (sar && name)
            sar->BeginObject(*name);
        String value;
        ar >> value;
        *static_cast<WString *>(data) = ToWChar(value);
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<Guid>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(Guid)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name)
            sar->BeginObject(*name);
        String value = static_cast<Guid *>(data)->ToString();
        ar << value;
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<Guid>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(Guid)
        FStructedArchive *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name && sar->IsLoading() && !sar->HasField(*name))
            return;
        if (sar && name)
            sar->BeginObject(*name);
        String value;
        ar >> value;
        *static_cast<Guid *>(data) = Guid(value);
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<Matrix4x4f>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(Matrix4x4f)
        auto &value = *static_cast<Matrix4x4f *>(data);
        Vector<f32> values;
        values.reserve(16u);
        for (u32 row = 0u; row < 4u; ++row)
            for (u32 column = 0u; column < 4u; ++column)
                values.emplace_back(value[row][column]);
        SerializerWrapper<Vector<f32>>::Serialize(&values, ar, name);
    }

    void SerializerWrapper<Matrix4x4f>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(Matrix4x4f)
        auto &value = *static_cast<Matrix4x4f *>(data);
        auto *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar == nullptr)
            return;
        if (name)
            sar->BeginObject(*name);
        FStructedArchive::EStructedDataType type{};
        const u32 count = sar->BeginArray(type);
        const u32 read_count = std::min<u32>(count, 16u);
        auto *json_ar = dynamic_cast<JsonArchive *>(sar);
        for (u32 index = 0u; index < read_count; ++index)
        {
            f32 component = 0.0f;
            if (json_ar != nullptr)
            {
                json_ar->BeginArrayElement(index);
                SerializerWrapper<f32>::Deserialize(&component, ar, nullptr);
                json_ar->EndArrayElement();
            }
            else
            {
                const String item_name = Detail::MakeArrayReadItemName(index);
                SerializerWrapper<f32>::Deserialize(&component, ar, &item_name);
            }
            value[index / 4u][index % 4u] = component;
        }
        for (u32 index = read_count; index < 16u; ++index)
            value[index / 4u][index % 4u] = 0.0f;
        if (count != 16u)
            AE_SERIALIZATION_ERROR("SerializerWrapper<Matrix4x4f>::Deserialize: expected 16 values, got {}", count);
        sar->EndArray();
        if (name)
            sar->EndObject();
    }

    void SerializerWrapper<Color>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(Color)
        auto &value = *static_cast<Color *>(data);
        if (dynamic_cast<JsonArchive *>(&ar) != nullptr)
        {
            Color srgb = value.ToSrgb();
            SerializerWrapper<Vector4f>::Serialize(static_cast<Vector4f *>(&srgb), ar, name);
            return;
        }
        SerializerWrapper<Vector4f>::Serialize(static_cast<Vector4f *>(&value), ar, name);
    }

    void SerializerWrapper<Color>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(Color)
        auto &value = *static_cast<Color *>(data);
        if (dynamic_cast<JsonArchive *>(&ar) != nullptr)
        {
            Vector4f srgb;
            SerializerWrapper<Vector4f>::Deserialize(&srgb, ar, name);
            value = Color::FromSrgb(Color(srgb));
            return;
        }
        SerializerWrapper<Vector4f>::Deserialize(static_cast<Vector4f *>(&value), ar, name);
    }

    void SerializerWrapper<Quaternion>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(Quaternion)
        SerializerWrapper<Vector4D<f32>>::Serialize(&static_cast<Quaternion *>(data)->_quat, ar, name);
    }

    void SerializerWrapper<Quaternion>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(Quaternion)
        SerializerWrapper<Vector4D<f32>>::Deserialize(&static_cast<Quaternion *>(data)->_quat, ar, name);
    }

    void SerializerWrapper<Transform>::Serialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_S(Transform)
        auto *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name)
            sar->BeginObject(*name);
        auto &value = *static_cast<Transform *>(data);
        static const String kPosition = "_position";
        static const String kRotation = "_rotation";
        static const String kScale = "_scale";
        SerializerWrapper<Vector3f>::Serialize(&value._position, ar, &kPosition);
        SerializerWrapper<Quaternion>::Serialize(&value._rotation, ar, &kRotation);
        SerializerWrapper<Vector3f>::Serialize(&value._scale, ar, &kScale);
        if (sar && name)
            sar->EndObject();
    }

    void SerializerWrapper<Transform>::Deserialize(void *data, FArchive &ar, const String *name)
    {
        DATA_CHECK_DS(Transform)
        auto *sar = dynamic_cast<FStructedArchive *>(&ar);
        if (sar && name)
            sar->BeginObject(*name);
        auto &value = *static_cast<Transform *>(data);
        static const String kPosition = "_position";
        static const String kRotation = "_rotation";
        static const String kScale = "_scale";
        SerializerWrapper<Vector3f>::Deserialize(&value._position, ar, &kPosition);
        SerializerWrapper<Quaternion>::Deserialize(&value._rotation, ar, &kRotation);
        SerializerWrapper<Vector3f>::Deserialize(&value._scale, ar, &kScale);
        if (sar && name)
            sar->EndObject();
    }

    EXPORT_TEMPLATE_SPECIALIZATION(String)
    EXPORT_TEMPLATE_SPECIALIZATION(WString)
    EXPORT_TEMPLATE_SPECIALIZATION(Guid)
}
