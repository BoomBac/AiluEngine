#pragma once
#include "Framework/Common/CpuPayloadContext.h"
#include "Scene/Components/ScriptComponents.h"

#include "Assets/ScriptAsset.h"
#include "Assets/PrefabAsset.h"
#include "Assets/WidgetAsset.h"
#include "Graph/GraphAsset.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include <type_traits>

namespace Ailu::CpuPayloadTests
{
    inline void CheckDocumentPayload(void (*check)(bool, const char *))
    {
        static_assert(std::is_base_of_v<ICpuPayloadProvider, ScriptAsset>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, PrefabAssetDocument>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, GraphAsset>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, WidgetAsset>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, WidgetAssetDocument>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, Render::StaticDiffuseProbeData>);
        static_assert(std::is_base_of_v<ICpuPayloadProvider, SceneManagement::Scene>);

        ScriptAsset script;
        const auto empty_script = script.GetCpuPayloadUsage();
        script.SourceFile(String(256u, 's'));
        const auto script_usage = script.GetCpuPayloadUsage();
        check(empty_script._available && empty_script._used_bytes == 0u && script_usage._used_bytes == 256u &&
                  script_usage._capacity_bytes >= 257u, "Script counts retained external path bytes without reading source text");

        GraphAsset graph;
        graph.MutableNodes().resize(1u);
        auto &node = graph.MutableNodes().front();
        node._property_data.assign(1024u, 'p');
        node._pins.resize(1u);
        node._pins.front()._default_value.assign(512u, 'v');
        const auto graph_before_reserve = graph.GetCpuPayloadUsage();
        graph.MutableNodes().reserve(16u);
        const auto graph_after_reserve = graph.GetCpuPayloadUsage();
        check(graph_before_reserve._available && graph_before_reserve._used_bytes >= 1536u + sizeof(GraphNodeData) + sizeof(GraphPinData),
              "Graph counts nested pin arrays and property/default-value string buffers");
        check(graph_after_reserve._used_bytes == graph_before_reserve._used_bytes &&
                  graph_after_reserve._capacity_bytes > graph_before_reserve._capacity_bytes,
              "Graph reserve changes capacity without changing live node payload");

        Render::StaticDiffuseProbeData probes;
        probes._probes.reserve(8u);
        probes._probes.resize(2u);
        const auto probe_usage = probes.GetCpuPayloadUsage();
        check(probe_usage._available && probe_usage._used_bytes == 2u * sizeof(Render::SphericalHarmonicsL2) &&
                  probe_usage._capacity_bytes == probes._probes.capacity() * sizeof(Render::SphericalHarmonicsL2),
              "Probe payload reports coefficient vector used bytes and retained capacity independently");

        PrefabAssetDocument prefab;
        prefab._entities.resize(1u);
        auto &entity = prefab._entities.front()._entity;
        entity._script_component._properties.resize(1u);
        entity._script_component._properties.front()._string_value.assign(768u, 'v');
        const auto prefab_usage = prefab.GetCpuPayloadUsage();
        check(prefab_usage._available && prefab_usage._used_bytes >= sizeof(PrefabEntityDocument) + sizeof(ECS::ScriptPropertyData) + 768u &&
                  prefab_usage._capacity_bytes >= prefab_usage._used_bytes,
              "Prefab counts retained document storage and nested component properties without serialization");

        WidgetAsset widget;
        widget.SetRoot(nullptr);
        check(widget.GetCpuPayloadUsage()._available && widget.GetCpuPayloadUsage()._used_bytes == 0u,
              "Widget with no authored root has known zero tree payload");
        auto root = MakeRef<UI::Canvas>();
        widget.SetRoot(root);
        const auto widget_empty_tree = widget.GetCpuPayloadUsage();
        root->AddChild<UI::Text>(String(640u, 't'));
        const auto widget_usage = widget.GetCpuPayloadUsage();
        check(widget_usage._available && widget_usage._used_bytes >= widget_empty_tree._used_bytes + sizeof(UI::Text) + 640u &&
                  root->GetChildren().size() == 1u,
              "Widget counts owned UI objects, child storage and text characters without mutating the authored tree");
        WidgetAsset shared_widget;
        shared_widget.SetRoot(root);
        WidgetAssetDocument shared_document;
        shared_document._root = root;
        shared_document._header._asset_name.assign(128u, 'a');
        CpuPayloadContext shared_context;
        const auto first_tree = widget.GetCpuPayloadUsage(shared_context);
        const auto second_tree = shared_widget.GetCpuPayloadUsage(shared_context);
        const auto shared_document_usage = shared_document.GetCpuPayloadUsage(shared_context);
        check(first_tree._used_bytes == widget_usage._used_bytes && second_tree._available && second_tree._used_bytes == 0u &&
                  second_tree._capacity_bytes == 0u && shared_document_usage._used_bytes == 128u,
              "Shared Widget roots are attributed once across providers while independent document metadata remains counted");

        SceneManagement::Scene empty_scene;
        check(empty_scene.GetCpuPayloadUsage()._available && empty_scene.GetCpuPayloadUsage()._used_bytes == 0u,
              "Default Scene can query empty ECS payload without initialized component managers");
        SceneManagement::Scene scene("CpuPayloadScene", false);
        const auto scene_before = scene.GetCpuPayloadUsage();
        const auto object = scene.AddObject(String(256u, 'e'));
        auto &component = scene.GetRegister().AddComponent<ECS::ScriptComponent>(object);
        component._properties.resize(1u);
        component._properties.front()._string_value.assign(1024u, 'p');
        const auto scene_after = scene.GetCpuPayloadUsage();
        check(scene_after._available && scene_after._used_bytes >= scene_before._used_bytes + 1280u &&
                  scene_after._capacity_bytes >= scene_after._used_bytes,
              "Scene includes ECS packed storage plus owned entity/script buffers while excluding referenced assets");
    }
}
