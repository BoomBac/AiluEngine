#pragma once

    VfxEventDesc ChildEvent(const Guid &child, EVfxEventTrigger trigger = EVfxEventTrigger::kGameplay, Guid emitter = Guid::EmptyGuid())
    {
        VfxEventDesc event;
        event._trigger = trigger;
        event._source_emitter_id = emitter;
        event._child_asset_guid = child;
        return event;
    }

    String ChildDocument(const Guid &guid, const VfxEffectDesc &description)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("_header");
        writer.StartObject();
        writer.Key("_format_version");
        writer.Uint(1u);
        writer.Key("_guid");
        writer.String(guid.ToString().c_str());
        writer.Key("_asset_type");
        writer.String("Ailu::VfxAsset");
        writer.Key("_dependencies");
        writer.StartArray();
        for (const auto &dependency: CollectVfxAssetDependencies(description))
        {
            writer.StartObject();
            writer.Key("_guid");
            writer.String(dependency._guid.ToString().c_str());
            writer.Key("_type");
            writer.String("kRuntime");
            writer.EndObject();
        }
        writer.EndArray();
        writer.EndObject();
        writer.Key("_body");
        const String body = EncodeVfxEffect(description);
        writer.String(body.data(), static_cast<rapidjson::SizeType>(body.size()));
        writer.EndObject();
        return String(buffer.GetString(), buffer.GetSize());
    }

    void TestChildCodec()
    {
        VfxEffectDesc legacy;
        VFX_CHECK(DecodeVfxEffect("{}", legacy) && legacy._events.empty());
        const Guid root = Guid::Generate(), child = Guid::Generate();
        VfxEffectDesc description;
        const Guid emitter = description._emitters.front()._id;
        for (u32 index = 0u; index <= static_cast<u32>(EVfxEventTrigger::kGameplay); ++index)
            description._events.push_back(ChildEvent(child, static_cast<EVfxEventTrigger>(index), index < 3u ? emitter : Guid::EmptyGuid()));
        const String canonical = EncodeVfxEffect(description);
        VFX_CHECK(!canonical.empty());
        VfxEffectDesc decoded;
        VfxCodecResult validation;
        VFX_CHECK(DecodeVfxEffect(canonical, decoded, &validation) && EncodeVfxEffect(decoded) == canonical);
        VFX_CHECK(decoded._events.size() == 5u && decoded._events[4]._trigger == EVfxEventTrigger::kGameplay);
        const auto rejects = [&](StringView source, StringView code)
        {
            VFX_CHECK(Rejects(source, decoded, canonical));
            VfxEffectDesc unused;
            VFX_CHECK(!DecodeVfxEffect(source, unused, &validation) && validation._error_code == code);
        };
        rejects(ReplaceFirst(canonical, "\"trigger\":\"particle_birth\"", "\"trigger\":\"collision\""), "invalid_event_trigger");
        rejects(ReplaceFirst(canonical, "\"trigger\":\"particle_birth\"", "\"trigger\":1"), "invalid_type");
        rejects(ReplaceFirst(canonical, "\"name\":\"Child event\"", "\"name\":\"\""), "invalid_event_name");
        rejects(ReplaceFirst(canonical, "\"name\":\"Child event\"", "\"name\":\"   \""), "invalid_event_name");
        rejects(ReplaceFirst(canonical, "\"events\":[{", "\"events\":[{\"enabled\":true,"), "unknown_field");
        rejects(ReplaceFirst(canonical, "\"events\":[{", "\"events\":[{\"gameplay_name\":\"hit\","), "unknown_field");
        rejects(ReplaceFirst(canonical, "\"events\":[{", "\"events\":[{\"trigger\":\"gameplay\","), "duplicate_field");
        rejects(ReplaceFirst(canonical, "\"source_emitter_id\":\"" + emitter.ToString() + "\"", "\"source_emitter_id\":\"\""),
                "event_emitter_not_found");
        rejects(ReplaceFirst(canonical, "\"source_emitter_id\":\"" + emitter.ToString() + "\"",
                             "\"source_emitter_id\":\"" + Guid::Generate().ToString() + "\""), "event_emitter_not_found");
        rejects(ReplaceFirst(canonical, "\"child_asset_guid\":\"" + child.ToString() + "\"", "\"child_asset_guid\":\"\""), "invalid_child_asset");
        rejects(ReplaceFirst(canonical, "\"child_asset_guid\":\"" + child.ToString() + "\"", "\"child_asset_guid\":\"bad\""), "invalid_guid");
        String nul_body = canonical;
        nul_body.push_back('\0');
        nul_body += "garbage";
        rejects(nul_body, "invalid_json");
        VfxEffectDesc invalid = description;
        invalid._events[1]._id = invalid._events.front()._id;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_id");
        invalid = description;
        invalid._events.front()._name = String(129u, 'a');
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_name");
        invalid = description;
        invalid._events.front()._name = String(1u, static_cast<char>(0xc3));
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_name");
        invalid._events.front()._name.clear();
        for (u32 index = 0u; index < 64u; ++index)
            invalid._events.front()._name += "\xc3\xa9";
        VFX_CHECK(ValidateVfxEffect(invalid));
        invalid._events.front()._name += "\xc3\xa9";
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_name");
        invalid = description;
        invalid._events[3]._source_emitter_id = emitter;
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_source");
        invalid = description;
        invalid._events.front()._trigger = static_cast<EVfxEventTrigger>(255u);
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "invalid_event_trigger");
        invalid._events.clear();
        for (u32 index = 0u; index < 64u; ++index)
            invalid._events.push_back(ChildEvent(child));
        VFX_CHECK(ValidateVfxEffect(invalid));
        invalid._events.push_back(ChildEvent(child));
        VFX_CHECK(!ValidateVfxEffect(invalid, &validation) && validation._error_code == "event_limit");

        std::map<Guid, VfxEffectDesc> assets;
        assets.emplace(child, VfxEffectDesc{});
        u32 resolutions = 0u;
        const VfxDescriptionResolver resolver = [&](const Guid &guid, VfxEffectDesc &output, String &error)
        {
            ++resolutions;
            const auto found = assets.find(guid);
            if (found == assets.end())
            {
                error = "fixture child missing";
                return false;
            }
            output = found->second;
            return true;
        };
        VFX_CHECK(ValidateVfxChildGraph(root, description, resolver, &validation) && resolutions == 1u);
        VFX_CHECK(ValidateVfxChildGraph(root, legacy, {}, &validation));
        VFX_CHECK(!ValidateVfxChildGraph(root, description, {}, &validation) && validation._error_code == "child_asset_unavailable");
        VfxEffectDesc self = description;
        self._events.front()._child_asset_guid = root;
        VFX_CHECK(!ValidateVfxChildGraph(root, self, resolver, &validation) && validation._error_code == "child_asset_cycle");
        assets[child]._events = {ChildEvent(root)};
        VFX_CHECK(!ValidateVfxChildGraph(root, description, resolver, &validation) && validation._error_code == "child_asset_cycle");
        assets[root] = description;
        VFX_CHECK(!ValidateVfxChildGraph(child, assets[child], resolver, &validation) && validation._error_code == "child_asset_cycle");
        assets[child]._events.clear();
        VFX_CHECK(ValidateVfxChildGraph(child, assets[child], resolver, &validation));
        VfxChildGraphLimits limits;
        limits._max_nodes = 1u;
        VFX_CHECK(!ValidateVfxChildGraph(root, description, resolver, &validation, limits) && validation._error_code == "child_node_limit");
        limits = {};
        limits._max_edges = 4u;
        VFX_CHECK(!ValidateVfxChildGraph(root, description, resolver, &validation, limits) && validation._error_code == "child_edge_limit");
        limits = {};
        limits._max_depth = 0u;
        VFX_CHECK(!ValidateVfxChildGraph(root, description, resolver, &validation, limits) && validation._error_code == "child_depth_limit");
        VfxEffectDesc chain;
        Guid tail = child;
        chain._events = {ChildEvent(tail)};
        for (u32 index = 0u; index < 3u; ++index)
        {
            const Guid next = Guid::Generate();
            assets[tail]._events = {ChildEvent(next)};
            assets.emplace(next, VfxEffectDesc{});
            tail = next;
        }
        VFX_CHECK(ValidateVfxChildGraph(root, chain, resolver, &validation));
        const Guid too_deep = Guid::Generate();
        assets[tail]._events = {ChildEvent(too_deep)};
        assets.emplace(too_deep, VfxEffectDesc{});
        VFX_CHECK(!ValidateVfxChildGraph(root, chain, resolver, &validation) && validation._error_code == "child_depth_limit");
        // A shared node visited on a short path must still enforce its cached height on the later longer path.
        const Guid branch = Guid::Generate();
        assets[tail]._events.clear();
        assets[branch]._events = {ChildEvent(child)};
        chain._events.push_back(ChildEvent(branch));
        VFX_CHECK(!ValidateVfxChildGraph(root, chain, resolver, &validation) && validation._error_code == "child_depth_limit");

        assets.clear();
        VfxEffectDesc many_nodes;
        for (u32 branch_index = 0u; branch_index < 64u; ++branch_index)
        {
            const Guid branch_guid = Guid::Generate();
            VfxEffectDesc branch_description;
            for (u32 leaf_index = 0u; leaf_index < 4u; ++leaf_index)
            {
                const Guid leaf_guid = Guid::Generate();
                branch_description._events.push_back(ChildEvent(leaf_guid));
                assets.emplace(leaf_guid, VfxEffectDesc{});
            }
            assets.emplace(branch_guid, std::move(branch_description));
            many_nodes._events.push_back(ChildEvent(branch_guid));
        }
        VFX_CHECK(!ValidateVfxChildGraph(root, many_nodes, resolver, &validation) && validation._error_code == "child_node_limit");
        assets.clear();
        assets.emplace(child, VfxEffectDesc{});
        VfxEffectDesc many_edges;
        for (u32 branch_index = 0u; branch_index < 17u; ++branch_index)
        {
            const Guid branch_guid = Guid::Generate();
            VfxEffectDesc branch_description;
            for (u32 edge_index = 0u; edge_index < 64u; ++edge_index)
                branch_description._events.push_back(ChildEvent(child));
            assets.emplace(branch_guid, std::move(branch_description));
            many_edges._events.push_back(ChildEvent(branch_guid));
        }
        VFX_CHECK(!ValidateVfxChildGraph(root, many_edges, resolver, &validation) && validation._error_code == "child_edge_limit");
        auto &renderer = description._emitters.front()._renderers.front();
        renderer._material_guid = Guid::Generate();
        renderer._texture_guid = Guid::Generate();
        renderer._type = EVfxRendererType::kMesh;
        renderer._mesh_guid = Guid::Generate();
        const auto references = CollectVfxAssetReferences(description);
        const auto dependencies = CollectVfxAssetDependencies(description);
        VFX_CHECK(references.size() == 8u && dependencies.size() == 4u);
        for (const auto &reference: references)
            VFX_CHECK(reference._kind == EAssetReferenceKind::kOptionalRuntime && !reference._expected_type.empty() && !reference._origin_field.empty());
        for (const auto &dependency: dependencies)
            VFX_CHECK(dependency._type == EAssetDependencyType::kRuntime);
        const String document = ChildDocument(root, description);
        VFX_CHECK(DecodeVfxAssetDocument(document, root, decoded, &validation) && EncodeVfxEffect(decoded) == EncodeVfxEffect(description));
        const String before = EncodeVfxEffect(decoded);
        VFX_CHECK(!DecodeVfxAssetDocument(document, child, decoded, &validation) && validation._error_code == "vfx_document_identity");
        VFX_CHECK(EncodeVfxEffect(decoded) == before);
        VFX_CHECK(!DecodeVfxAssetDocument(ReplaceFirst(document, "Ailu::VfxAsset", "Ailu::Material"), root, decoded, &validation));
        VFX_CHECK(!DecodeVfxAssetDocument(document + "garbage", root, decoded, &validation));
        const auto extracted = ExtractAssetDocumentReferences("Ailu::VfxAsset", document);
        VFX_CHECK(extracted._errors.empty());
        bool mesh_seen = false, child_seen = false;
        for (const auto &reference: extracted._references)
        {
            VFX_CHECK(reference._kind == EAssetReferenceKind::kOptionalRuntime);
            mesh_seen |= reference._guid == renderer._mesh_guid && reference._expected_type == "Mesh";
            child_seen |= reference._guid == child && reference._expected_type == "VfxAsset";
        }
        VFX_CHECK(mesh_seen && child_seen);
        rapidjson::Document schema;
        const String schema_json = DescribeVfxSchema();
        schema.Parse(schema_json.data(), schema_json.size());
        VFX_CHECK(!schema.HasParseError());
        rapidjson::SchemaDocument schema_document(schema["schema"]);
        rapidjson::Document body;
        const String final_body = EncodeVfxEffect(description);
        body.Parse(final_body.data(), final_body.size());
        rapidjson::SchemaValidator validator(schema_document);
        VFX_CHECK(body.Accept(validator));
        body["events"][0]["trigger"].SetString("collision");
        rapidjson::SchemaValidator invalid_validator(schema_document);
        VFX_CHECK(!body.Accept(invalid_validator));
    }
