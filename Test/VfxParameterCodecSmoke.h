#pragma once

    void TestParameterCodec()
    {
        VfxCodecResult validation;
        VfxEffectDesc legacy;
        VFX_CHECK(DecodeVfxEffect(R"({"seed":5})", legacy, &validation) && legacy._parameters.empty());
        const String legacy_encoded = EncodeVfxEffect(legacy);
        VfxEffectDesc legacy_round_trip;
        VFX_CHECK(DecodeVfxEffect(legacy_encoded, legacy_round_trip, &validation) && legacy_round_trip._parameters.empty());
        VfxEffectDesc effect;
        const Guid emitter_id = effect._emitters.front()._id;
        const auto parameter = [&](const char *name, EVfxParameterType type, EVfxParameterTarget target)
        {
            VfxParameterDesc description;
            description._name = name;
            description._type = type;
            description._default_value._type = type;
            if (type == EVfxParameterType::kVector)
            {
                description._minimum = -64.0f;
                description._default_value._value = Vector4f(1.0f, 2.0f, 3.0f, 1.0f);
            }
            else if (type == EVfxParameterType::kBool)
                description._maximum = 1.0f;
            else if (type == EVfxParameterType::kColor)
                description._default_value._value = Vector4f(2.0f, 0.5f, 0.25f, 1.0f);
            description._unit = "test units";
            description._tooltip = "Typed instance override";
            description._bindings.push_back({emitter_id, target});
            return description;
        };
        effect._parameters = {
                parameter("Rate", EVfxParameterType::kFloat, EVfxParameterTarget::kEmissionRateMultiplier),
                parameter("Size", EVfxParameterType::kFloat, EVfxParameterTarget::kSizeMultiplier),
                parameter("Tint", EVfxParameterType::kColor, EVfxParameterTarget::kColorMultiplier),
                parameter("Launch", EVfxParameterType::kVector, EVfxParameterTarget::kBirthVelocity),
                parameter("Force", EVfxParameterType::kVector, EVfxParameterTarget::kAcceleration),
                parameter("Enabled", EVfxParameterType::kBool, EVfxParameterTarget::kEmissionEnabled),
                parameter("Intensity", EVfxParameterType::kFloat, EVfxParameterTarget::kRendererIntensity)};
        VFX_CHECK(ValidateVfxEffect(effect, &validation));
        const String encoded = EncodeVfxEffect(effect);
        VFX_CHECK(!encoded.empty());
        VfxEffectDesc round_trip;
        VFX_CHECK(DecodeVfxEffect(encoded, round_trip, &validation) && EncodeVfxEffect(round_trip) == encoded);
        VFX_CHECK(round_trip._parameters.size() == 7u && round_trip._parameters[2]._default_value._value.r == 2.0f);
        VFX_CHECK(round_trip._parameters[3]._default_value._type == EVfxParameterType::kVector &&
                  round_trip._parameters[3]._default_value._value.z == 3.0f);
        VFX_CHECK(round_trip._parameters[5]._default_value._type == EVfxParameterType::kBool &&
                  round_trip._parameters[5]._default_value._bool_value && round_trip._parameters[5]._maximum == 1.0f);
        const auto rejects_document = [&](const String &json, const char *code)
        {
            VFX_CHECK(Rejects(json, round_trip, encoded));
            VfxEffectDesc unused;
            VFX_CHECK(!DecodeVfxEffect(json, unused, &validation) && validation._error_code == code);
        };
        const auto json_text = [](const rapidjson::Value &value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            value.Accept(writer);
            return String(buffer.GetString(), buffer.GetSize());
        };
        rapidjson::Document document;
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["default"].SetDouble(64.00000000001);
        rejects_document(json_text(document), "parameter_out_of_range");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["max"].SetDouble(64.00000000001);
        rejects_document(json_text(document), "parameter_out_of_range");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["min"].SetDouble(1.000000001);
        document["parameters"][0]["max"].SetDouble(1.0000000009);
        rejects_document(json_text(document), "invalid_parameter_range");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["default"].SetBool(true);
        rejects_document(json_text(document), "parameter_type_mismatch");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["type"].SetString("integer");
        rejects_document(json_text(document), "invalid_parameter_type");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["bindings"][0]["target"].SetString("arbitrary.memory.path");
        rejects_document(json_text(document), "invalid_parameter_target");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][0]["bindings"][0].RemoveMember("target");
        rejects_document(json_text(document), "missing_field");
        document.Parse(encoded.data(), encoded.size());
        document["parameters"][5].RemoveMember("min");
        document["parameters"][5].RemoveMember("max");
        VfxEffectDesc bool_defaults;
        VFX_CHECK(DecodeVfxEffect(json_text(document), bool_defaults, &validation) && bool_defaults._parameters[5]._minimum == 0.0f &&
                  bool_defaults._parameters[5]._maximum == 1.0f);
        rejects_document(ReplaceFirst(encoded, "\"parameters\":[{", "\"parameters\":[{\"unknown\":0,"), "unknown_field");
        const auto invalid_effect = [&](VfxEffectDesc invalid, const char *code)
        {
            VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == code);
        };
        VfxEffectDesc invalid = effect;
        invalid._parameters[1]._id = invalid._parameters[0]._id;
        invalid_effect(invalid, "duplicate_parameter_id");
        invalid = effect;
        invalid._parameters[1]._name = invalid._parameters[0]._name;
        invalid_effect(invalid, "duplicate_parameter_name");
        invalid = effect;
        invalid._parameters[0]._name.clear();
        invalid_effect(invalid, "invalid_parameter_name");
        invalid = effect;
        invalid._parameters[0]._bindings.clear();
        invalid_effect(invalid, "invalid_parameter_binding");
        invalid = effect;
        invalid._parameters[0]._bindings.front()._emitter_id = Guid::Generate();
        invalid_effect(invalid, "parameter_emitter_not_found");
        invalid = effect;
        invalid._parameters[0]._bindings.front()._target = EVfxParameterTarget::kColorMultiplier;
        invalid_effect(invalid, "parameter_binding_type_mismatch");
        invalid = effect;
        invalid._parameters[0]._bindings.front()._target = static_cast<EVfxParameterTarget>(255u);
        invalid_effect(invalid, "invalid_parameter_target");
        invalid = effect;
        invalid._parameters[0]._bindings.push_back(invalid._parameters[0]._bindings.front());
        invalid_effect(invalid, "duplicate_parameter_binding");
        invalid = effect;
        invalid._parameters[1]._bindings = invalid._parameters[0]._bindings;
        invalid_effect(invalid, "duplicate_parameter_binding");
        invalid = effect;
        invalid._parameters[0]._default_value._type = EVfxParameterType::kBool;
        invalid_effect(invalid, "parameter_type_mismatch");
        invalid = effect;
        invalid._parameters[5]._maximum = 64.0f;
        invalid_effect(invalid, "invalid_parameter_range");
        invalid = effect;
        invalid._parameters[2]._default_value._value.a = 2.0f;
        invalid_effect(invalid, "parameter_out_of_range");
        invalid = effect;
        invalid._parameters[3]._default_value._value.y = std::numeric_limits<f32>::quiet_NaN();
        invalid_effect(invalid, "invalid_parameter_value");
        invalid = effect;
        invalid._parameters.resize(65u);
        invalid_effect(invalid, "parameter_limit");
        VfxEffectDesc binding_budget;
        binding_budget._emitters.clear();
        VfxParameterDesc rate = effect._parameters[0];
        rate._bindings.clear();
        for (u32 index = 0u; index < 256u; ++index)
        {
            VfxEmitterDesc emitter;
            emitter._capacity = 1u;
            rate._bindings.push_back({emitter._id, EVfxParameterTarget::kEmissionRateMultiplier});
            binding_budget._emitters.push_back(std::move(emitter));
        }
        binding_budget._parameters.push_back(rate);
        VFX_CHECK(ValidateVfxEffect(binding_budget, &validation));
        VfxParameterDesc overflow = effect._parameters[1];
        overflow._bindings = {{binding_budget._emitters.front()._id, EVfxParameterTarget::kSizeMultiplier}};
        binding_budget._parameters.push_back(overflow);
        invalid_effect(binding_budget, "parameter_binding_limit");
        VfxParameterValue value;
        VFX_CHECK(DecodeVfxParameterValue("2.5", effect._parameters[0], value, &validation) && value._type == EVfxParameterType::kFloat &&
                  value._value.x == 2.5f && EncodeVfxParameterValue(value) == "2.5");
        VFX_CHECK(DecodeVfxParameterValue("[-1,2,3]", effect._parameters[3], value, &validation) && value._type == EVfxParameterType::kVector &&
                  value._value.x == -1.0f && value._value.y == 2.0f && value._value.z == 3.0f);
        const VfxParameterValue original_value = value;
        const auto rejects_value = [&](StringView json, const VfxParameterDesc &description, const char *code)
        {
            VFX_CHECK(!DecodeVfxParameterValue(json, description, value, &validation) && validation._error_code == code);
            VFX_CHECK(value._type == original_value._type && value._value == original_value._value && value._bool_value == original_value._bool_value);
        };
        rejects_value("64.00000000001", effect._parameters[0], "parameter_out_of_range");
        rejects_value("true", effect._parameters[0], "parameter_type_mismatch");
        rejects_value("[1,2]", effect._parameters[3], "parameter_type_mismatch");
        rejects_value("[1,2,3,1.000000000001]", effect._parameters[2], "parameter_out_of_range");
        rejects_value("1", effect._parameters[5], "parameter_type_mismatch");
        rejects_value("{\"value\":1}", effect._parameters[0], "parameter_type_mismatch");
        rejects_value("1 trailing", effect._parameters[0], "invalid_json");
        VfxParameterDesc bounded_vector = effect._parameters[3];
        bounded_vector._minimum = -1000000.0f;
        bounded_vector._maximum = 1000000.0f;
        rejects_value("[-1000000.0000000001,0,0]", bounded_vector, "parameter_out_of_range");
        VFX_CHECK(DecodeVfxParameterValue("[4,2,1,0.5]", effect._parameters[2], value, &validation) && value._value.r == 4.0f && value._value.a == 0.5f);
        VFX_CHECK(ValidateVfxParameterValue(effect._parameters[2], value, &validation));
        value._type = EVfxParameterType::kFloat;
        VFX_CHECK(!ValidateVfxParameterValue(effect._parameters[2], value, &validation) && validation._error_code == "parameter_type_mismatch");
        VFX_CHECK(DecodeVfxParameterValue("false", effect._parameters[5], value, &validation) && value._type == EVfxParameterType::kBool &&
                  !value._bool_value && EncodeVfxParameterValue(value) == "false");
        value._type = EVfxParameterType::kFloat;
        value._value.x = 1.0f;
        value._value.y = std::numeric_limits<f32>::quiet_NaN();
        VFX_CHECK(ValidateVfxParameterValue(effect._parameters[0], value, &validation));
        value._value.x = std::numeric_limits<f32>::infinity();
        VFX_CHECK(!ValidateVfxParameterValue(effect._parameters[0], value, &validation) && EncodeVfxParameterValue(value).empty());
        rapidjson::Document schema;
        const String schema_json = DescribeVfxSchema();
        schema.Parse(schema_json.data(), schema_json.size());
        VFX_CHECK(!schema.HasParseError() && schema.HasMember("parameter_contract"));
        const auto &parameter_schema = schema["schema"]["properties"]["parameters"];
        VFX_CHECK(parameter_schema["maxItems"].GetUint() == 64u && !parameter_schema["items"]["properties"]["default"].HasMember("type"));
        rapidjson::SchemaDocument schema_document(schema["schema"]);
        document.Parse(encoded.data(), encoded.size());
        rapidjson::SchemaValidator canonical_validator(schema_document);
        VFX_CHECK(!document.HasParseError() && document.Accept(canonical_validator));
        document["parameters"][0]["bindings"][0]["target"].SetString("unknown");
        rapidjson::SchemaValidator target_validator(schema_document);
        VFX_CHECK(!document.Accept(target_validator));
    }