#include "Vfx/VfxCodec.h"
#include "Vfx/VfxDependencies.h"
#include <map>

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/schema.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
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
#include "VfxParameterCodecSmoke.h"
#include "VfxChildCodecSmoke.h"

    void TestGpuCodec()
    {
        VfxEffectDesc effect;
        auto &emitter = effect._emitters.front();
        emitter._backend = EVfxBackend::kGpu;
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._bounds = VfxEmitterBounds{Vector3f(-10.0f), Vector3f(10.0f)};
        emitter._renderers.front()._sort = EVfxSortMode::kNone;
        emitter._renderers.front()._blend = EVfxBlendMode::kAdditive;
        emitter._emission._bursts = {{0.0f, 10000u}};
        VfxCodecResult result;
        VFX_CHECK(ValidateVfxEffect(effect, &result));
        const String encoded = EncodeVfxEffect(effect);
        VFX_CHECK(encoded.find("\"backend\":\"gpu\"") != String::npos);
        VfxEffectDesc decoded;
        VFX_CHECK(DecodeVfxEffect(encoded, decoded, &result));
        VFX_CHECK(EncodeVfxEffect(decoded) == encoded);
        VFX_CHECK(decoded._emitters.front()._backend == EVfxBackend::kGpu && decoded._emitters.front()._bounds.has_value());
        VFX_CHECK(decoded._emitters.front()._emission._bursts.front()._count == 10000u);
        const auto reject = [&](auto change)
        {
            auto invalid = effect;
            change(invalid);
            VFX_CHECK(!ValidateVfxEffect(invalid, &result));
            VFX_CHECK(!result._error_code.empty() && EncodeVfxEffect(invalid).empty());
        };
        reject([](auto &d) { d._emitters.emplace_back(); });
        reject([](auto &d) { d._emitters.front()._bounds.reset(); });
        reject([](auto &d) { d._emitters.front()._bounds->_bounds_min = Vector3f(11.0f); });
        reject([](auto &d) { d._emitters.front()._bounds->_bounds_max.x = std::numeric_limits<f32>::infinity(); });
        reject([](auto &d) { d._emitters.front()._space = static_cast<EVfxSimulationSpace>(255); });
        reject([](auto &d) { d._emitters.front()._initialize._shape._type = static_cast<EVfxShape>(255); });
        reject([](auto &d) { d._emitters.front()._renderers.front()._type = EVfxRendererType::kTrail; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._type = EVfxRendererType::kMesh; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._flipbook_columns = 2u; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._sort = EVfxSortMode::kFrontToBack; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._apply_medium_fog = true; });
        reject([](auto &d) { d._emitters.front()._update._size_over_lifetime._keys.back()._value = -0.5f; });
        reject([](auto &d) { d._emitters.front()._update._color_over_lifetime._keys.back()._color.a = 1.5f; });
        reject([](auto &d) { d._parameters.emplace_back(); });
        reject([](auto &d) { d._events.emplace_back(); });
        VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"space\":\"world\"", "\"space\":\"unknown\""), decoded, encoded));
        VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"backend\":\"gpu\"", "\"backend\":\"unknown\""), decoded, encoded));
        emitter._initialize._shape._type = EVfxShape::kBox;
        emitter._initialize._shape._size = Vector3f(2.0f);
        emitter._renderers.front()._blend = EVfxBlendMode::kPremultiplied;
        emitter._update._size_over_lifetime._keys = {{0.0f, 2.0f}, {1.0f, 2.0f}};
        VFX_CHECK(ValidateVfxEffect(effect, &result));
        VFX_CHECK(DecodeVfxEffect(EncodeVfxEffect(effect), decoded, &result));
        VFX_CHECK(decoded._emitters.front()._renderers.front()._blend == EVfxBlendMode::kPremultiplied);
        emitter._update._size_over_lifetime._keys = {{0.0f, 2.0f}, {0.25f, 0.6f}, {1.0f, 0.1f}};
        emitter._update._color_over_lifetime._keys = {{0.0f, Vector4f(1.0f)}, {1.0f, Vector4f(0.0f)}};
        const auto add_parameter = [&](const char *name, EVfxParameterType type, EVfxParameterTarget target)
        {
            VfxParameterDesc parameter;
            parameter._name = name;
            parameter._type = type;
            parameter._default_value._type = type;
            if (type == EVfxParameterType::kVector)
                parameter._minimum = -64.0f;
            if (type == EVfxParameterType::kBool)
                parameter._maximum = 1.0f;
            parameter._bindings.push_back({emitter._id, target});
            effect._parameters.push_back(parameter);
        };
        add_parameter("Rate", EVfxParameterType::kFloat, EVfxParameterTarget::kEmissionRateMultiplier);
        add_parameter("Size", EVfxParameterType::kFloat, EVfxParameterTarget::kSizeMultiplier);
        add_parameter("Tint", EVfxParameterType::kColor, EVfxParameterTarget::kColorMultiplier);
        add_parameter("Launch", EVfxParameterType::kVector, EVfxParameterTarget::kBirthVelocity);
        add_parameter("Acceleration", EVfxParameterType::kVector, EVfxParameterTarget::kAcceleration);
        add_parameter("Enabled", EVfxParameterType::kBool, EVfxParameterTarget::kEmissionEnabled);
        add_parameter("Intensity", EVfxParameterType::kFloat, EVfxParameterTarget::kRendererIntensity);
        for (auto space : {EVfxSimulationSpace::kLocal, EVfxSimulationSpace::kWorld})
        {
            emitter._space = space;
            for (auto shape : {EVfxShape::kPoint, EVfxShape::kSphere, EVfxShape::kBox, EVfxShape::kCone, EVfxShape::kCircle})
            {
                emitter._initialize._shape._type = shape;
                for (auto distribution : {EVfxDistribution::kVolume, EVfxDistribution::kSurface})
                {
                    emitter._initialize._shape._distribution = distribution;
                    for (auto renderer : {EVfxRendererType::kBillboard, EVfxRendererType::kStretchedBillboard, EVfxRendererType::kFlipbook})
                    {
                        auto &output = emitter._renderers.front();
                        output._type = renderer;
                        output._flipbook_rows = renderer == EVfxRendererType::kFlipbook ? 4u : 1u;
                        output._flipbook_columns = renderer == EVfxRendererType::kFlipbook ? 4u : 1u;
                        VFX_CHECK(ValidateVfxEffect(effect, &result));
                        const auto body = EncodeVfxEffect(effect);
                        VFX_CHECK(DecodeVfxEffect(body, decoded, &result));
                        VFX_CHECK(EncodeVfxEffect(decoded) == body);
                    }
                }
            }
        }
        VFX_CHECK(decoded._parameters.size() == 7u);
        emitter._space = EVfxSimulationSpace::kWorld;
        auto &output = emitter._renderers.front();
        output._type = EVfxRendererType::kMesh;
        output._mesh_guid = Guid::Generate();
        output._mesh_submesh = 1u;
        output._mesh_scale = Vector3f(0.2f, 1.0f, 2.0f);
        output._mesh_rotation_degrees = Vector3f(30.0f, 90.0f, 0.0f);
        output._mesh_alignment = EVfxMeshAlignment::kVelocity;
        output._flipbook_columns = output._flipbook_rows = 1u;
        output._blend = EVfxBlendMode::kAlpha;
        output._sort = EVfxSortMode::kBackToFront;
        emitter._update._wind_strength = 2.0f;
        emitter._update._collision_plane = VfxPlaneCollisionDesc{0.25f, 0.4f};
        VFX_CHECK(ValidateVfxEffect(effect, &result));
        const String mesh_body = EncodeVfxEffect(effect);
        VFX_CHECK(DecodeVfxEffect(mesh_body, decoded, &result) && EncodeVfxEffect(decoded) == mesh_body);
        VFX_CHECK(decoded._emitters.front()._update._wind_strength == 2.0f &&
                  decoded._emitters.front()._update._collision_plane->_restitution == 0.4f);
        reject([](auto &d) { d._emitters.front()._update._wind_strength = -1.0f; });
        reject([](auto &d) { d._emitters.front()._update._collision_plane->_height = std::numeric_limits<f32>::infinity(); });
        reject([](auto &d) { d._emitters.front()._update._collision_plane->_restitution = 1.1f; });
        reject([](auto &d) { d._emitters.front()._space = EVfxSimulationSpace::kLocal; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._apply_medium_fog = true; });
        output = VfxRendererDesc{};
        output._blend = EVfxBlendMode::kPremultiplied;
        output._sort = EVfxSortMode::kBackToFront;
        output._apply_medium_fog = true;
        VFX_CHECK(ValidateVfxEffect(effect, &result));
        const auto fog_body = EncodeVfxEffect(effect);
        VFX_CHECK(DecodeVfxEffect(fog_body, decoded, &result) && EncodeVfxEffect(decoded) == fog_body &&
                  decoded._emitters.front()._renderers.front()._apply_medium_fog);
        reject([](auto &d) { d._emitters.front()._backend = EVfxBackend::kCpu; });
        reject([](auto &d) { d._emitters.front()._renderers.front()._blend = EVfxBlendMode::kAdditive; });
        reject([](auto &d) { d._parameters.front()._bindings.front()._target = EVfxParameterTarget::kBirthVelocity; });
        reject([](auto &d) { d._parameters.front()._bindings.front()._emitter_id = Guid::Generate(); });
        const Guid parent_guid = Guid::Generate(), child_guid = Guid::Generate();
        VfxEffectDesc parent;
        parent._events.push_back(ChildEvent(child_guid));
        const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &output, String &)
        {
            if (guid != child_guid)
                return false;
            output = effect;
            return true;
        };
        VFX_CHECK(ValidateVfxChildGraph(child_guid, effect, resolver, &result));
        VFX_CHECK(!ValidateVfxChildGraph(parent_guid, parent, resolver, &result) && result._error_code == "unsupported_backend");
        VfxEffectDesc legacy;
        VFX_CHECK(DecodeVfxEffect(R"({"emitters":[{}]})", legacy, &result));
        VFX_CHECK(legacy._emitters.front()._backend == EVfxBackend::kCpu && !legacy._emitters.front()._bounds);
        const auto legacy_body = EncodeVfxEffect(legacy);
        VFX_CHECK(legacy_body.find("\"bounds\"") == String::npos);
        VFX_CHECK(legacy_body.find("\"wind_strength\"") == String::npos && legacy_body.find("\"collision_plane\"") == String::npos &&
                  legacy_body.find("\"medium_fog\"") == String::npos);
    }

    void TestTrailCodec()
    {
        VfxEffectDesc legacy;
        VfxCodecResult validation;
        VFX_CHECK(DecodeVfxEffect(R"({"emitters":[{"renderers":[{"type":"billboard"}]}]})", legacy, &validation));
        const auto &legacy_trail = legacy._emitters.front()._renderers.front()._trail;
        VFX_CHECK(legacy_trail._max_points == 128u && legacy_trail._point_lifetime == 1.0f && legacy_trail._width == 0.1f);
        VFX_CHECK(ValidateVfxEffect(legacy, &validation));
        VfxEffectDesc effect;
        auto &renderer = effect._emitters.front()._renderers.front();
        renderer._type = EVfxRendererType::kTrail;
        renderer._trail._point_lifetime = 2.5f;
        renderer._trail._sample_interval = 0.125f;
        renderer._trail._min_distance = 0.25f;
        renderer._trail._max_points = 32u;
        renderer._trail._width = 0.5f;
        renderer._trail._width_over_length._keys = {{0.0f, 0.0f}, {0.5f, 2.0f}, {1.0f, 0.5f}};
        renderer._trail._color_over_age._keys = {{0.0f, {4.0f, 1.0f, 0.25f, 1.0f}}, {1.0f, {0.0f, 0.0f, 0.0f, 0.0f}}};
        renderer._trail._uv_distance = 2.0f;
        renderer._trail._teleport_distance = 8.0f;
        VFX_CHECK(ValidateVfxEffect(effect, &validation));
        const String encoded = EncodeVfxEffect(effect);
        VfxEffectDesc round_trip;
        VFX_CHECK(DecodeVfxEffect(encoded, round_trip, &validation));
        VFX_CHECK(EncodeVfxEffect(round_trip) == encoded);
        VFX_CHECK(round_trip._emitters.front()._renderers.front()._trail._width_over_length._keys.size() == 3u);
        VFX_CHECK(round_trip._emitters.front()._renderers.front()._trail._color_over_age._keys.front()._color.r == 4.0f);
        VFX_CHECK(encoded.find("\"mode\":\"emitter_trajectory\"") != String::npos);
        VFX_CHECK(encoded.find("\"uv_mode\":\"distance\"") != String::npos);
        const auto rejects = [&](StringView source, const char *code)
        {
            VFX_CHECK(Rejects(source, round_trip, encoded));
            VfxEffectDesc unused;
            VfxCodecResult rejection;
            VFX_CHECK(!DecodeVfxEffect(source, unused, &rejection) && rejection._error_code == code);
        };
        rejects(ReplaceFirst(encoded, "\"mode\":\"emitter_trajectory\"", "\"mode\":\"per_particle\""), "unsupported_trail_mode");
        rejects(ReplaceFirst(encoded, "\"space\":\"world\"", "\"space\":\"local\""), "unsupported_trail_space");
        rejects(ReplaceFirst(encoded, "\"uv_mode\":\"distance\"", "\"uv_mode\":\"normalized\""), "unsupported_trail_uv");
        rejects(ReplaceFirst(encoded, "\"point_lifetime\":2.5", "\"point_lifetime\":0"), "invalid_trail");
        rejects(ReplaceFirst(encoded, "\"max_points\":32", "\"max_points\":1"), "invalid_trail");
        rejects(ReplaceFirst(encoded, "\"max_points\":32", "\"max_points\":1025"), "invalid_trail");
        rejects(ReplaceFirst(encoded, "\"width\":0.5", "\"width\":1e300"), "invalid_number");
        rejects(ReplaceFirst(encoded, "\"trail\":{", "\"trail\":{\"unknown\":1,"), "unknown_field");
        rejects(R"({"emitters":[{"renderers":[{"trail":{"width":2}}]}]})", "invalid_trail");
        rejects(ReplaceFirst(encoded, "\"mesh_submesh\":0", "\"mesh_submesh\":1"), "invalid_mesh");
        const auto invalid_field = [&](f32 VfxTrailDesc::*field, f32 value)
        {
            VfxEffectDesc invalid = effect;
            invalid._emitters.front()._renderers.front()._trail.*field = value;
            VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
        };
        for (const auto field: {&VfxTrailDesc::_point_lifetime, &VfxTrailDesc::_sample_interval, &VfxTrailDesc::_min_distance,
                                &VfxTrailDesc::_width, &VfxTrailDesc::_uv_distance, &VfxTrailDesc::_teleport_distance})
        {
            invalid_field(field, std::numeric_limits<f32>::quiet_NaN());
            invalid_field(field, std::numeric_limits<f32>::infinity());
            invalid_field(field, -0.001f);
        }
        invalid_field(&VfxTrailDesc::_point_lifetime, 30.01f);
        invalid_field(&VfxTrailDesc::_sample_interval, 1.0f / 241.0f);
        invalid_field(&VfxTrailDesc::_sample_interval, 1.01f);
        invalid_field(&VfxTrailDesc::_min_distance, 1000001.0f);
        invalid_field(&VfxTrailDesc::_width, 1000001.0f);
        invalid_field(&VfxTrailDesc::_uv_distance, 0.0f);
        invalid_field(&VfxTrailDesc::_uv_distance, 1000001.0f);
        invalid_field(&VfxTrailDesc::_teleport_distance, 0.0f);
        invalid_field(&VfxTrailDesc::_teleport_distance, 1000001.0f);
        VfxEffectDesc invalid = effect;
        invalid._emitters.front()._renderers.front()._trail._width_over_length._keys[1]._time = 0.0f;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
        invalid = effect;
        invalid._emitters.front()._renderers.front()._trail._color_over_age._keys.front()._color.a = 1.1f;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
        invalid = effect;
        invalid._emitters.front()._renderers.front()._trail._width_over_length._keys.clear();
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
        invalid = effect;
        invalid._emitters.front()._renderers.front()._trail._color_over_age._keys.clear();
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
        VfxEffectDesc boundary = effect;
        auto &boundary_trail = boundary._emitters.front()._renderers.front()._trail;
        boundary_trail._sample_interval = 1.0f / 240.0f;
        boundary_trail._max_points = 2u;
        boundary_trail._min_distance = 0.0f;
        boundary_trail._width = 0.0f;
        VFX_CHECK(ValidateVfxEffect(boundary, &validation));
        VfxEffectDesc budget;
        budget._emitters.clear();
        for (u32 emitter_index = 0u; emitter_index < 4u; ++emitter_index)
        {
            VfxEmitterDesc emitter;
            emitter._renderers.clear();
            for (u32 output_index = 0u; output_index < 16u; ++output_index)
            {
                VfxRendererDesc output;
                output._type = EVfxRendererType::kTrail;
                output._trail._max_points = 1024u;
                emitter._renderers.push_back(std::move(output));
            }
            budget._emitters.push_back(std::move(emitter));
        }
        VFX_CHECK(ValidateVfxEffect(budget, &validation));
        VfxEmitterDesc overflow;
        overflow._renderers.front()._type = EVfxRendererType::kTrail;
        budget._emitters.push_back(overflow);
        VFX_CHECK(!ValidateVfxEffect(budget, &validation) && validation._error_code == "trail_capacity_limit");
        budget._emitters.back()._enabled = false;
        VFX_CHECK(ValidateVfxEffect(budget, &validation));
        rapidjson::Document schema;
        const String schema_json = DescribeVfxSchema();
        schema.Parse(schema_json.data(), schema_json.size());
        VFX_CHECK(!schema.HasParseError() && schema.HasMember("trail_contract"));
        const auto &fields = schema["schema"]["properties"]["emitters"]["items"]["properties"]["renderers"]["items"]["properties"];
        VFX_CHECK(fields.HasMember("trail") && fields["trail"]["properties"].HasMember("width_over_length"));
        rapidjson::SchemaDocument schema_document(schema["schema"]);
        rapidjson::Document document;
        document.Parse(encoded.data(), encoded.size());
        rapidjson::SchemaValidator canonical_validator(schema_document);
        VFX_CHECK(!document.HasParseError() && document.Accept(canonical_validator));
        document["emitters"][0]["renderers"][0]["trail"]["space"].SetString("local");
        rapidjson::SchemaValidator space_validator(schema_document);
        VFX_CHECK(!document.Accept(space_validator));
        document.Parse(encoded.data(), encoded.size());
        document["emitters"][0]["renderers"][0]["trail"]["max_points"].SetUint(1025u);
        rapidjson::SchemaValidator capacity_validator(schema_document);
        VFX_CHECK(!document.Accept(capacity_validator));
    }
}// namespace

int main(int argc, char **argv)
{
    using namespace Ailu;

    const bool trail_only = argc == 2 && StringView(argv[1]) == "--trail-only";
    const bool parameters_only = argc == 2 && StringView(argv[1]) == "--parameters-only";
    const bool children_only = argc == 2 && StringView(argv[1]) == "--children-only";
    if (argc > 1 && !trail_only && !parameters_only && !children_only)
    {
        std::fprintf(stderr, "usage: VfxCodecSmoke [--trail-only|--parameters-only|--children-only]\n");
        return 2;
    }
    if (children_only)
    {
        TestChildCodec();
        std::printf("VfxChildCodecSmoke PASS checks=%u\n", s_checks);
        return 0;
    }
    if (parameters_only)
    {
        TestParameterCodec();
        std::printf("VfxParameterCodecSmoke PASS checks=%u\n", s_checks);
        return 0;
    }
    if (!trail_only)
    {
        TestGpuCodec();
        TestChildCodec();
    }
    if (!trail_only)
        TestParameterCodec();
    TestTrailCodec();
    if (trail_only)
    {
        std::printf("VfxTrailCodecSmoke PASS checks=%u\n", s_checks);
        return 0;
    }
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

    VfxEffectDesc legacy;
    VFX_CHECK(DecodeVfxEffect("{\"emitters\":[{\"renderers\":[{\"type\":\"billboard\"}]}]}", legacy, &validation));
    const auto &legacy_renderer = legacy._emitters.front()._renderers.front();
    VFX_CHECK(legacy_renderer._mesh_guid.IsEmpty() && legacy_renderer._mesh_submesh == 0u);
    VFX_CHECK(legacy_renderer._mesh_scale.x == 1.0f && legacy_renderer._mesh_scale.y == 1.0f && legacy_renderer._mesh_scale.z == 1.0f);
    VFX_CHECK(legacy_renderer._mesh_rotation_degrees.x == 0.0f && legacy_renderer._mesh_rotation_degrees.y == 0.0f &&
              legacy_renderer._mesh_rotation_degrees.z == 0.0f && legacy_renderer._mesh_alignment == EVfxMeshAlignment::kWorld);

    VfxEffectDesc mesh = description;
    auto &mesh_renderer = mesh._emitters.front()._renderers.front();
    mesh_renderer._type = EVfxRendererType::kMesh;
    mesh_renderer._mesh_guid = Guid("d5d415bf-e429-4690-93be-bcfcad000001");
    mesh_renderer._mesh_submesh = 3u;
    mesh_renderer._mesh_scale = Vector3f(0.5f, 2.0f, 3.0f);
    mesh_renderer._mesh_rotation_degrees = Vector3f(-15.0f, 30.0f, 90.0f);
    mesh_renderer._mesh_alignment = EVfxMeshAlignment::kVelocity;
    VFX_CHECK(ValidateVfxEffect(mesh, &validation));
    const String mesh_encoded = EncodeVfxEffect(mesh);
    VfxEffectDesc mesh_round_trip;
    VFX_CHECK(!mesh_encoded.empty() && DecodeVfxEffect(mesh_encoded, mesh_round_trip, &validation));
    VFX_CHECK(EncodeVfxEffect(mesh_round_trip) == mesh_encoded);
    const auto &decoded_mesh = mesh_round_trip._emitters.front()._renderers.front();
    VFX_CHECK(decoded_mesh._type == EVfxRendererType::kMesh && decoded_mesh._mesh_guid == mesh_renderer._mesh_guid && decoded_mesh._mesh_submesh == 3u);
    VFX_CHECK(decoded_mesh._mesh_scale.x == 0.5f && decoded_mesh._mesh_scale.y == 2.0f && decoded_mesh._mesh_scale.z == 3.0f);
    VFX_CHECK(decoded_mesh._mesh_rotation_degrees.x == -15.0f && decoded_mesh._mesh_rotation_degrees.y == 30.0f &&
              decoded_mesh._mesh_rotation_degrees.z == 90.0f && decoded_mesh._mesh_alignment == EVfxMeshAlignment::kVelocity);
    VfxEffectDesc mesh_limits = mesh;
    auto &limit_renderer = mesh_limits._emitters.front()._renderers.front();
    limit_renderer._mesh_submesh = 65535u;
    limit_renderer._mesh_scale = Vector3f(0.0f, 1.0e6f, 1.0f);
    limit_renderer._mesh_rotation_degrees = Vector3f(-1.0e6f, 1.0e6f, 0.0f);
    VFX_CHECK(ValidateVfxEffect(mesh_limits, &validation));

    const String original = EncodeVfxEffect(round_trip);
    VFX_CHECK(Rejects("{", round_trip, original));
    VFX_CHECK(Rejects("{\"seed\":1,\"unknown\":true}", round_trip, original));
    VFX_CHECK(Rejects("{\"seed\":1,\"seed\":2}", round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"backend\":\"cpu\"", "\"backend\":\"gpu\""), round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"type\":\"billboard\"", "\"type\":\"mesh\""), round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(encoded, "\"id\":\"", "\"id\":\"not-a-guid"), round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"update\":{\"size_over_lifetime\":[{\"t\":0}]}}]}", round_trip, original));

    VFX_CHECK(Rejects("{\"emitters\":[{\"renderers\":[{\"type\":\"mesh\"}]}]}", round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(mesh_encoded, "\"mesh_alignment\":\"velocity\"", "\"mesh_alignment\":\"camera\""), round_trip, original));
    VFX_CHECK(Rejects(ReplaceFirst(mesh_encoded, mesh_renderer._mesh_guid.ToString(), "not-a-guid"), round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"renderers\":[{\"mesh_scale\":[2,1,1]}]}]}", round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"renderers\":[{\"mesh_submesh\":1}]}]}", round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"renderers\":[{\"mesh_rotation_degrees\":[0,0,1]}]}]}", round_trip, original));
    VFX_CHECK(Rejects("{\"emitters\":[{\"renderers\":[{\"mesh_alignment\":\"velocity\"}]}]}", round_trip, original));

    VfxEffectDesc invalid = mesh;
    invalid._emitters.front()._renderers.front()._mesh_guid = Guid::EmptyGuid();
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    invalid = mesh;
    invalid._emitters.front()._renderers.front()._mesh_submesh = 65536u;
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    for (const f32 invalid_scale: {-0.01f, 1.0e6f + 1.0f, std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::quiet_NaN()})
    {
        invalid = mesh;
        invalid._emitters.front()._renderers.front()._mesh_scale.z = invalid_scale;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    }
    for (const f32 invalid_rotation: {-1.0e6f - 1.0f, 1.0e6f + 1.0f, std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::quiet_NaN()})
    {
        invalid = mesh;
        invalid._emitters.front()._renderers.front()._mesh_rotation_degrees.y = invalid_rotation;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    }
    invalid = mesh;
    invalid._emitters.front()._renderers.front()._mesh_alignment = static_cast<EVfxMeshAlignment>(255u);
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    invalid = mesh;
    invalid._emitters.front()._renderers.front()._type = EVfxRendererType::kBillboard;
    VFX_CHECK(!ValidateVfxEffect(invalid, &validation));
    invalid = description;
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
            "id", "type", "blend", "sort", "material_guid", "texture_guid", "flipbook_columns", "flipbook_rows", "soft_particle_distance",
            "mesh_guid", "mesh_submesh", "mesh_scale", "mesh_rotation_degrees", "mesh_alignment", "trail"};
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
    rapidjson::Document mesh_canonical;
    mesh_canonical.Parse(mesh_encoded.data(), mesh_encoded.size());
    rapidjson::SchemaValidator mesh_validator(schema_document);
    VFX_CHECK(!mesh_canonical.HasParseError() && mesh_canonical.Accept(mesh_validator));
    mesh_canonical["emitters"][0]["renderers"][0]["mesh_submesh"].SetUint(65536u);
    rapidjson::SchemaValidator mesh_submesh_validator(schema_document);
    VFX_CHECK(!mesh_canonical.Accept(mesh_submesh_validator));
    mesh_canonical.Parse(mesh_encoded.data(), mesh_encoded.size());
    mesh_canonical["emitters"][0]["renderers"][0]["mesh_scale"][1].SetDouble(-0.1);
    rapidjson::SchemaValidator mesh_scale_validator(schema_document);
    VFX_CHECK(!mesh_canonical.Accept(mesh_scale_validator));
    mesh_canonical.Parse(mesh_encoded.data(), mesh_encoded.size());
    mesh_canonical["emitters"][0]["renderers"][0]["mesh_alignment"].SetString("camera");
    rapidjson::SchemaValidator mesh_alignment_validator(schema_document);
    VFX_CHECK(!mesh_canonical.Accept(mesh_alignment_validator));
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
