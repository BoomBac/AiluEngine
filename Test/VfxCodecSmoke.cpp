#include "Vfx/VfxCodec.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/schema.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace
{
    using namespace Ailu;
    u32 s_checks = 0;
    void Require(bool condition, int line)
    {
        ++s_checks;
        if (!condition)
        {
            std::fprintf(stderr, "VfxCodecSmoke FAIL line=%d\n", line);
            std::exit(1);
        }
    }
#define VFX_CHECK(condition) Require((condition), __LINE__)

    String ReplaceFirst(String text, StringView from, StringView to)
    {
        const size_t position = text.find(from);
        VFX_CHECK(position != String::npos);
        text.replace(position, from.size(), to.data(), to.size());
        return text;
    }

    bool Rejects(StringView json, VfxEffectDesc &output, const String &original)
    {
        VfxCodecResult result;
        const bool accepted = DecodeVfxEffect(json, output, &result);
        VFX_CHECK(!accepted);
        VFX_CHECK(!result._success);
        VFX_CHECK(!result._error_code.empty());
        VFX_CHECK(EncodeVfxEffect(output) == original);
        return !accepted;
    }
}// namespace

int main()
{
    using namespace Ailu;

    VfxEffectDesc description;
    VFX_CHECK(description._seed == 1);
    VFX_CHECK(description._emitters.size() == 1);
    VFX_CHECK(description._emitters.front()._capacity == 1024);

    VfxEmitterDesc &emitter = description._emitters.front();
    emitter._initialize._size_x = {0.25f, 0.75f};
    emitter._initialize._size_y = {0.5f, 1.25f};
    emitter._renderers.front()._material_guid = Guid::Generate();
    emitter._renderers.front()._texture_guid = Guid::Generate();
    emitter._update._size_over_lifetime._keys = {{0.0f, 0.2f}, {0.5f, 1.1f}, {1.0f, 0.0f}};
    emitter._update._color_over_lifetime._keys = {
            {0.0f, Vector4f(3.0f, 1.0f, 0.25f, 1.0f)},
            {1.0f, Vector4f(1.0f, 0.0f, 0.0f, 0.0f)},
    };
    emitter._emission._bursts = {{0.0f, 12u}, {0.5f, 3u}};

    VfxCodecResult validation;
    VFX_CHECK(ValidateVfxEffect(description, &validation));
    VFX_CHECK(validation._success);
    const String encoded = EncodeVfxEffect(description);
    VFX_CHECK(!encoded.empty());
    VfxEffectDesc round_trip;
    VFX_CHECK(DecodeVfxEffect(encoded, round_trip, &validation));
    VFX_CHECK(EncodeVfxEffect(round_trip) == encoded);
    VFX_CHECK(round_trip._emitters.front()._initialize._size_x._min == 0.25f);
    VFX_CHECK(round_trip._emitters.front()._initialize._size_x._max == 0.75f);
    VFX_CHECK(round_trip._emitters.front()._initialize._size_y._min == 0.5f);
    VFX_CHECK(round_trip._emitters.front()._initialize._size_y._max == 1.25f);
    VFX_CHECK(round_trip._emitters.front()._renderers.front()._material_guid == emitter._renderers.front()._material_guid);
    VFX_CHECK(!round_trip._emitters.front()._update._size_over_lifetime._keys.empty());

    const String original = EncodeVfxEffect(round_trip);
    VFX_CHECK(Rejects("{", round_trip, original));
    VFX_CHECK(Rejects("{\"seed\":1,\"unknown\":true}", round_trip, original));
    VFX_CHECK(Rejects("{\"seed\":1,\"seed\":2}", round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"backend\":\"cpu\"", "\"backend\":\"gpu\""), round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"type\":\"billboard\"", "\"type\":\"mesh\""), round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"id\":\"", "\"id\":\"not-a-guid"), round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"update\":{\"size_over_lifetime\":[{\"t\":0}]}}]}", round_trip, original));

    VfxEffectDesc invalid = description;
    invalid._emitters.front()._capacity = 65537;
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    invalid = description;
    invalid._emitters.front()._update._gravity.x = std::numeric_limits<f32>::quiet_NaN();
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    invalid = description;
    invalid._emitters.front()._initialize._color.r = -0.1f;
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));

    rapidjson::Document schema;
    const String schema_json = DescribeVfxSchema();
    schema.Parse(schema_json.data(), schema_json.size());
    VFX_CHECK(!schema.HasParseError() && schema.IsObject());
    VFX_CHECK(schema["schema"].HasMember("definitions") && schema["schema"]["definitions"].IsObject());
    const auto &properties = schema["schema"]["properties"];
    VFX_CHECK(properties.HasMember("seed") && properties.HasMember("emitters"));
    const auto &emitter_properties = properties["emitters"]["items"]["properties"];
    const char *emitter_fields[] = {"id",       "name", "enabled",  "backend",    "space",  "capacity", "start_delay",
                                    "duration", "loop", "emission", "initialize", "update", "renderers"};
    for (const char *field: emitter_fields) VFX_CHECK(emitter_properties.HasMember(field));
    VFX_CHECK(emitter_properties["capacity"].HasMember("minimum") && emitter_properties["capacity"].HasMember("maximum"));
    VFX_CHECK(emitter_properties["backend"].HasMember("default") && emitter_properties["backend"].HasMember("enum"));
    const char *emission_fields[] = {"rate", "bursts"};
    for (const char *field: emission_fields) VFX_CHECK(emitter_properties["emission"]["properties"].HasMember(field));
    const char *initialize_fields[] = {"shape", "lifetime", "speed", "size", "rotation", "color", "direction"};
    for (const char *field: initialize_fields) VFX_CHECK(emitter_properties["initialize"]["properties"].HasMember(field));
    const char *shape_fields[] = {"type", "distribution", "size", "radius", "angle_degrees"};
    for (const char *field: shape_fields) VFX_CHECK(emitter_properties["initialize"]["properties"]["shape"]["properties"].HasMember(field));
    const char *update_fields[] = {"gravity", "acceleration", "drag", "angular_velocity_degrees", "size_over_lifetime", "color_over_lifetime"};
    for (const char *field: update_fields) VFX_CHECK(emitter_properties["update"]["properties"].HasMember(field));
    const char *renderer_fields[] = {
            "id", "type", "blend", "sort", "material_guid", "texture_guid", "flipbook_columns", "flipbook_rows", "soft_particle_distance"};
    const auto &renderer_properties = emitter_properties["renderers"]["items"]["properties"];
    for (const char *field: renderer_fields) VFX_CHECK(renderer_properties.HasMember(field));
    VFX_CHECK(schema["schema"]["definitions"].HasMember("scalar") && schema["schema"]["definitions"].HasMember("curve") &&
              schema["schema"]["definitions"].HasMember("gradient"));

    rapidjson::SchemaDocument schema_document(schema["schema"]);
    rapidjson::Document canonical;
    canonical.Parse(encoded.data(), encoded.size());
    rapidjson::SchemaValidator canonical_validator(schema_document);
    const bool canonical_valid = !canonical.HasParseError() && canonical.Accept(canonical_validator);
    if (!canonical_valid)
    {
        rapidjson::StringBuffer schema_path, document_path;
        canonical_validator.GetInvalidSchemaPointer().StringifyUriFragment(schema_path);
        canonical_validator.GetInvalidDocumentPointer().StringifyUriFragment(document_path);
        std::fprintf(stderr, "canonical schema rejection schema=%s document=%s keyword=%s\n", schema_path.GetString(), document_path.GetString(),
                     canonical_validator.GetInvalidSchemaKeyword());
    }
    VFX_CHECK(canonical_valid);
    canonical["emitters"][0]["renderers"][0]["material_guid"].SetString("");
    rapidjson::SchemaValidator empty_reference_validator(schema_document);
    VFX_CHECK(canonical.Accept(empty_reference_validator));
    canonical["emitters"][0]["renderers"][0]["material_guid"].SetString("bad-guid");
    rapidjson::SchemaValidator bad_reference_validator(schema_document);
    VFX_CHECK(!canonical.Accept(bad_reference_validator));
    rapidjson::Document invalid_schema_value;
    invalid_schema_value.Parse(encoded.data(), encoded.size());
    invalid_schema_value["emitters"][0]["initialize"]["lifetime"].SetDouble(0.0);
    rapidjson::SchemaValidator invalid_validator(schema_document);
    VFX_CHECK(!invalid_schema_value.Accept(invalid_validator));

    invalid_schema_value.Parse(encoded.data(), encoded.size());
    invalid_schema_value["emitters"][0]["initialize"]["color"][3].SetDouble(2.0);
    rapidjson::SchemaValidator invalid_alpha_validator(schema_document);
    VFX_CHECK(!invalid_schema_value.Accept(invalid_alpha_validator));
    std::printf("VfxCodecSmoke PASS checks=%u\n", s_checks);
    return 0;
}
