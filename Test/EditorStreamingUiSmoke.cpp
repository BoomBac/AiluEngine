#include "Scene/SceneStreamingTypes.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Common/SceneStreamingAuthoring.h"
#include "Common/Selection.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditors/CameraComponentEditor.h"
#include "Inspector/ComponentEditors/LightComponentEditor.h"
#include "Inspector/ReflectedPropertyPanel.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Mesh.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/SceneStreamingSystem.h"
#include "UI/Basic.h"
#include "UI/Composite.h"
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "UI/TreeView.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_set>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void WriteTextFile(const Path &path, StringView text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        Require(stream.good(), "write test fixture file");
    }

    template<typename TControl>
    TControl *FindNamedControl(UI::UIElement &element, StringView key, bool inside_field = false)
    {
        const bool matches = inside_field || element.Name() == key;
        if (matches)
        {
            if (auto *control = dynamic_cast<TControl *>(&element))
                return control;
        }
        for (const auto &child : element.GetChildren())
        {
            if (auto *control = FindNamedControl<TControl>(*child, key, matches))
                return control;
        }
        return nullptr;
    }

    template<typename TControl>
    void CollectControls(UI::UIElement &element, Vector<TControl *> &out_controls)
    {
        if (auto *control = dynamic_cast<TControl *>(&element))
            out_controls.push_back(control);
        for (const auto &child : element.GetChildren())
            CollectControls<TControl>(*child, out_controls);
    }

    class SceneTreeMirrorDataSource final : public UI::ITreeViewDataSource
    {
    public:
        explicit SceneTreeMirrorDataSource(Scene *scene) : _scene(scene) {}

        void SetScene(Scene *scene) { _scene = scene; }
        void SetSearchQuery(String query) { _search_query = std::move(query); }

        Vector<UI::TreeItemId> GetRootItems() const override
        {
            Vector<UI::TreeItemId> roots;
            if (_scene == nullptr)
                return roots;
            auto &reg = _scene->GetRegister();
            const auto *root_h = reg.GetComponent<ECS::CHierarchy>(_scene->SceneRoot());
            if (root_h == nullptr)
                return roots;
            std::unordered_set<ECS::Entity> visited;
            const u32 max_count = _scene->EntityNum() + 1u;
            ECS::Entity child = root_h->_first_child;
            for (u32 i = 0u; child != ECS::kInvalidEntity && i < max_count; ++i)
            {
                if (!visited.insert(child).second)
                    break;
                if (reg.IsAlive(child) && !_scene->IsSceneRoot(child))
                {
                    if (_search_query.empty() || MatchesOrHasMatchingDescendant(child))
                        roots.push_back(static_cast<UI::TreeItemId>(child));
                }
                const auto *ch = reg.GetComponent<ECS::CHierarchy>(child);
                child = ch != nullptr ? ch->_next_sibling : ECS::kInvalidEntity;
            }
            return roots;
        }

        Vector<UI::TreeItemId> GetChildren(UI::TreeItemId parent) const override
        {
            Vector<UI::TreeItemId> out;
            const auto entity = static_cast<ECS::Entity>(parent);
            if (_scene == nullptr || !_scene->IsValidEntity(entity))
                return out;
            auto &reg = _scene->GetRegister();
            const auto *hier = reg.GetComponent<ECS::CHierarchy>(entity);
            if (hier == nullptr || hier->_children_num == 0)
                return out;
            std::unordered_set<ECS::Entity> visited;
            const u32 max_count = _scene->EntityNum() + 1u;
            ECS::Entity child = hier->_first_child;
            for (u32 i = 0u; child != ECS::kInvalidEntity && i < max_count; ++i)
            {
                if (!visited.insert(child).second)
                    break;
                if (reg.IsAlive(child) && (_search_query.empty() || MatchesOrHasMatchingDescendant(child)))
                    out.push_back(static_cast<UI::TreeItemId>(child));
                const auto *ch = reg.GetComponent<ECS::CHierarchy>(child);
                child = ch != nullptr ? ch->_next_sibling : ECS::kInvalidEntity;
            }
            return out;
        }

        UI::TreeItemId GetParent(UI::TreeItemId item) const override
        {
            const auto entity = static_cast<ECS::Entity>(item);
            if (_scene == nullptr || !_scene->IsValidEntity(entity))
                return UI::kInvalidTreeItemId;
            const auto *hier = _scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
            if (hier == nullptr || hier->_parent == ECS::kInvalidEntity || _scene->IsSceneRoot(hier->_parent))
                return UI::kInvalidTreeItemId;
            return static_cast<UI::TreeItemId>(hier->_parent);
        }

        UI::TreeItemPresentation GetPresentation(UI::TreeItemId item) const override
        {
            UI::TreeItemPresentation pres;
            const auto entity = static_cast<ECS::Entity>(item);
            if (_scene == nullptr || !_scene->IsValidEntity(entity))
            {
                pres._label = "<invalid>";
                return pres;
            }
            const auto *tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
            pres._label = tag != nullptr ? tag->_name : "Entity";
            return pres;
        }

        bool IsValid(UI::TreeItemId item) const override
        {
            return _scene != nullptr && _scene->IsValidEntity(static_cast<ECS::Entity>(item));
        }

    private:
        bool MatchesOrHasMatchingDescendant(ECS::Entity e) const
        {
            const auto *tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(e);
            if (tag != nullptr && tag->_name.find(_search_query) != String::npos)
                return true;
            const auto *hier = _scene->GetRegister().GetComponent<ECS::CHierarchy>(e);
            if (hier == nullptr)
                return false;
            ECS::Entity child = hier->_first_child;
            const u32 max_count = _scene->EntityNum() + 1u;
            for (u32 i = 0u; child != ECS::kInvalidEntity && i < max_count; ++i)
            {
                if (MatchesOrHasMatchingDescendant(child))
                    return true;
                const auto *ch = _scene->GetRegister().GetComponent<ECS::CHierarchy>(child);
                child = ch != nullptr ? ch->_next_sibling : ECS::kInvalidEntity;
            }
            return false;
        }

        Scene *_scene = nullptr;
        String _search_query;
    };

    void PumpLayout(UI::Canvas &canvas, UI::TreeView &tree)
    {
        tree.PreUpdate(0.016f);
        canvas.Update(0.016f);
        canvas.Arrange(0.0f, 0.0f, 360.0f, 260.0f);
    }

    void ApplySceneDeltaToTree(Scene &scene, u64 from_rev, UI::TreeView &tree)
    {
        SceneStructureDelta delta;
        Require(scene.QueryStructureDelta(from_rev, delta) && !delta._requires_full_refresh,
                "scene delta should stay incremental across streaming batch");
        UI::TreeIncrementalUpdate inc;
        for (ECS::Entity e : delta._added_entities)
            inc._added_items.push_back(static_cast<UI::TreeItemId>(e));
        for (ECS::Entity e : delta._removed_entities)
            inc._removed_items.push_back(static_cast<UI::TreeItemId>(e));
        for (ECS::Entity e : delta._reparented_entities)
            inc._reparented_items.push_back(static_cast<UI::TreeItemId>(e));
        tree.ApplyIncrementalUpdate(inc);
    }

    void CheckTreeViewVirtualizationAndIncrementalUpdates()
    {
        Scene scene("TreeVirtualizationScene", false);
        SceneTreeMirrorDataSource source(&scene);
        UI::Canvas canvas;
        auto *tree = canvas.AddChild<UI::TreeView>();
        tree->GetSlotAs<UI::CanvasSlot>().Position({0.0f, 0.0f}).Size({360.0f, 260.0f});
        tree->_row_height = 22.0f;
        tree->SetMultiSelectEnabled(true);
        tree->SetDataSource(&source);

        // 1. Scale comparison: 50 items vs 1002+ items inside a 260px (~11 visible rows) viewport.
        Vector<ECS::Entity> created;
        created.reserve(1050u);
        for (u32 i = 0u; i < 50u; ++i)
            created.push_back(scene.AddObject(std::format("Entity_{:04}", i)));
        tree->Refresh();
        PumpLayout(canvas, *tree);
        const auto m50 = tree->GetMetrics();
        Require(m50._visible_item_count == 50u, "50-item tree must expose all 50 visible items");
        Require(m50._realized_row_count <= 24u, "50-item tree realized rows must stay viewport-bounded");

        tree->ResetMetrics();
        u64 rev_before_stream = scene.StructureRevision();
        const u64 non_streaming_before = scene.NonStreamingStructureRevision();

        // Stream 19 batches of 50 (= 950 more, total 1000) + 2 extra (= 1002 like LongRun) using streaming mutation mode.
        constexpr u32 kBatchSize = 50u;
        for (u32 batch = 0u; batch < 19u; ++batch)
        {
            Require(scene.BeginEntityMutation(true), "begin streaming batch");
            for (u32 i = 0u; i < kBatchSize; ++i)
            {
                const u32 idx = static_cast<u32>(created.size());
                created.push_back(scene.AddObject(std::format("Entity_{:04}", idx)));
            }
            scene.EndEntityMutation(true);
            ApplySceneDeltaToTree(scene, rev_before_stream, *tree);
            rev_before_stream = scene.StructureRevision();
        }
        Require(scene.BeginEntityMutation(true), "begin final streaming batch");
        const ECS::Entity floor_e = scene.AddObject("Floor");
        const ECS::Entity parent_1001 = scene.AddObject("LongRunParent_1001");
        const ECS::Entity deep_child = scene.AddObject("LongRunChild_1002");
        Require(scene.Reparent(deep_child, parent_1001, false), "reparent deep_child");
        scene.EndEntityMutation(true);
        ApplySceneDeltaToTree(scene, rev_before_stream, *tree);

        // Pure streaming batches must not bump NonStreamingStructureRevision().
        Require(scene.NonStreamingStructureRevision() == non_streaming_before,
                "streaming integration must keep NonStreamingStructureRevision unchanged");

        PumpLayout(canvas, *tree);
        const auto m1002 = tree->GetMetrics();
        Require(tree->GetVisibleItems().size() == 1002u, "LongRun-scale tree must preserve all 1002 top-level entities without 1000 cap");
        Require(m1002._realized_row_count <= 24u, "1002-item TreeView realized rows must stay bounded by viewport + overscan");
        Require(m1002._row_create_count <= 32u, "incremental batches must reuse row pool rather than creating O(N) rows");

        std::unordered_set<UI::TreeItemId> seen_ids;
        for (const auto &vi : tree->GetVisibleItems())
            Require(seen_ids.insert(vi._id).second, "visible items must not contain duplicate entities");
        for (ECS::Entity e : created)
            Require(seen_ids.contains(static_cast<UI::TreeItemId>(e)), "visible items must include streamed entities");
        Require(seen_ids.contains(static_cast<UI::TreeItemId>(floor_e)), "Floor entity must be present");
        Require(seen_ids.contains(static_cast<UI::TreeItemId>(parent_1001)), "Entity >1000 must not be dropped");

        // Compare coalesced batch flush (many streaming mutations coalesced into one delta application).
        u64 coalesce_from_rev = scene.StructureRevision();
        Vector<ECS::Entity> coalesced_entities;
        for (u32 b = 0u; b < 5u; ++b)
        {
            Require(scene.BeginEntityMutation(true), "begin coalesced batch");
            for (u32 i = 0u; i < 20u; ++i)
                coalesced_entities.push_back(scene.AddObject(std::format("Coalesced_{}_{}", b, i)));
            scene.EndEntityMutation(true);
        }
        ApplySceneDeltaToTree(scene, coalesce_from_rev, *tree);
        PumpLayout(canvas, *tree);
        Require(tree->GetVisibleItems().size() == 1102u, "coalesced multi-batch flush must reflect all 100 new entities");

        // Unload/remove coalesced batch incrementally.
        u64 remove_from_rev = scene.StructureRevision();
        Require(scene.BeginEntityMutation(true), "begin streaming unload batch");
        for (ECS::Entity e : coalesced_entities)
            scene.RemoveObject(e);
        scene.FlushStreamingDeletions();
        scene.EndEntityMutation(true);
        ApplySceneDeltaToTree(scene, remove_from_rev, *tree);
        PumpLayout(canvas, *tree);
        Require(tree->GetVisibleItems().size() == 1002u, "incremental unload must restore exact 1002 items");

        // 2. Virtualized scroll, GetRowForItem, RealizeRowForItem, ExpandParents, ScrollItemIntoView, row reuse binding.
        const auto offscreen_item = static_cast<UI::TreeItemId>(parent_1001);
        Require(tree->GetRowForItem(offscreen_item) == nullptr, "off-screen row must not be realized before scrolling");
        tree->ExpandParents(static_cast<UI::TreeItemId>(deep_child));
        PumpLayout(canvas, *tree);
        Require(tree->GetVisibleItems().size() == 1003u, "expanding parent_1001 must expose deep_child beyond index 1000");

        const auto deep_item = static_cast<UI::TreeItemId>(deep_child);
        tree->ScrollItemIntoView(deep_item, true);
        PumpLayout(canvas, *tree);
        UI::UIElement *deep_row = tree->GetRowForItem(deep_item);
        Require(deep_row != nullptr, "ScrollItemIntoView(..., true) must realize target item beyond row 1000");
        Require(tree->GetMetrics()._row_reuse_count > 0u, "scrolling to bottom must reuse pooled TreeView rows");

        auto find_row_label = [](UI::UIElement *row) -> String
        {
            if (row == nullptr || row->GetChildren().empty())
                return {};
            auto *box = row->ChildAt(0u);
            if (box == nullptr || box->GetChildren().empty())
                return {};
            if (auto *txt = dynamic_cast<UI::Text *>(box->ChildAt(static_cast<u32>(box->GetChildren().size() - 1u))))
                return txt->GetText();
            return {};
        };
        Require(find_row_label(deep_row) == "LongRunChild_1002", "reused row must bind exact new entity label");

        // Multi-selection across distant indices survives scroll & incremental update.
        const auto first_item = static_cast<UI::TreeItemId>(created.front());
        tree->SetSelectedItems({first_item, deep_item}, false);
        Require(tree->IsItemSelected(first_item) && tree->IsItemSelected(deep_item),
                "multi-selection must retain both off-screen and on-screen items");

        // Search beyond 1000 items.
        source.SetSearchQuery("LongRunChild_1002");
        tree->Refresh();
        PumpLayout(canvas, *tree);
        Require(tree->GetVisibleItems().size() == 2u, "search beyond 1000 items must include parent + matched child");
        source.SetSearchQuery({});
        tree->Refresh();
        PumpLayout(canvas, *tree);

        // User structural mutation bumps NonStreamingStructureRevision().
        const u64 non_streaming_pre = scene.NonStreamingStructureRevision();
        scene.AddObject("UserAdded");
        Require(scene.NonStreamingStructureRevision() > non_streaming_pre,
                "user AddObject must bump NonStreamingStructureRevision()");

        std::cout << "[Metrics] TreeView50 vs TreeView1002: vis50=" << m50._visible_item_count
                  << " realized50=" << m50._realized_row_count
                  << " | vis1002=" << m1002._visible_item_count
                  << " realized1002=" << m1002._realized_row_count
                  << " created1002=" << m1002._row_create_count
                  << " reusedBottom=" << tree->GetMetrics()._row_reuse_count
                  << " lastSyncMs=" << tree->GetMetrics()._last_row_sync_ms << '\n';
    }

    void CheckInspectorHandleResolutionAndInvalidation()
    {
        auto scene_a = MakeRef<Scene>("InspectorStabilityA", false);
        auto scene_b = MakeRef<Scene>("InspectorStabilityB", false);
        Scene *current_scene = scene_a.get();

        const ECS::Entity target = scene_a->AddObject("SelectedEntity");
        auto *camera_comp = &scene_a->GetRegister().AddComponent<ECS::CCamera>(target);
        auto *light_comp = &scene_a->GetRegister().AddComponent<ECS::LightComponent>(target);
        Require(camera_comp != nullptr && light_comp != nullptr, "add camera and light components");
        light_comp->_type = ECS::ELightType::kDirectional;
        light_comp->_light._intensity = 10.0f;

        ComponentEditorInfo cam_info;
        cam_info._component_type = ECS::CCamera::StaticComponentTypeId();
        cam_info._reflection_type = StaticClass<ECS::CCamera>();
        cam_info._display_name = "Camera";
        cam_info._has_component = [](const ECS::Register &reg, ECS::Entity e) { return reg.HasComponent<ECS::CCamera>(e); };
        cam_info._get_component = [](ECS::Register &reg, ECS::Entity e) -> void * { return reg.GetComponent<ECS::CCamera>(e); };

        UI::CheckBox enabled_checkbox;
        enabled_checkbox.SetChecked(true, false);

        bool valid_flag = true;
        u32 rebuild_requests = 0u;
        ComponentEditorContext context;
        context._scene = scene_a.get();
        context._entity = target;
        context._entities = {target};
        context._component_info = &cam_info;
        context._enabled_checkbox = &enabled_checkbox;
        context._is_current = [&]() -> bool
        {
            return valid_flag && current_scene == scene_a.get() && scene_a->IsValidEntity(target);
        };
        context._request_rebuild = [&]() { ++rebuild_requests; };

        UI::VerticalBox panel;
        context._content = &panel;
        CameraComponentEditor camera_editor;
        camera_editor.Build(context);
        LightComponentEditor light_editor;
        light_editor.Build(context);

        ReflectedPropertyPanel reflected;
        UI::VerticalBox reflected_box;
        ReflectedPropertyPanel::BuildArgs args;
        args._type = StaticClass<ECS::LightComponent>();
        args._instance = nullptr;
        args._resolve_instance = [context]() -> void *
        {
            return context.ResolveComponent<ECS::LightComponent>();
        };
        args._parent = &reflected_box;
        reflected.Build(args);

        const void *old_light_ptr = scene_a->GetRegister().GetComponent<ECS::LightComponent>(target);
        Require(scene_a->BeginEntityMutation(true), "begin streaming mutation for inspector test");
        for (u32 i = 0u; i < 600u; ++i)
        {
            const ECS::Entity other = scene_a->AddObject(std::format("StreamedLight_{}", i));
            scene_a->GetRegister().AddComponent<ECS::CCamera>(other);
            scene_a->GetRegister().AddComponent<ECS::LightComponent>(other);
        }
        scene_a->EndEntityMutation(true);
        const void *new_light_ptr = scene_a->GetRegister().GetComponent<ECS::LightComponent>(target);
        Require(new_light_ptr != old_light_ptr,
                "unrelated streaming entity additions must reallocate dense LightComponent storage");
        Require(rebuild_requests == 0u, "unrelated streaming must not request inspector rebuild");

        Vector<UI::Slider *> sliders;
        CollectControls<UI::Slider>(panel, sliders);
        Require(!sliders.empty(), "LightComponentEditor should produce intensity slider");
        sliders.front()->SetValue(42.5f, true);
        Require(std::abs(scene_a->GetRegister().GetComponent<ECS::LightComponent>(target)->_light._intensity - 42.5f) < 1e-3f,
                "post-reallocation slider callback must mutate relocated target component dynamically");

        Require(context.ResolveComponent<ECS::LightComponent>() == new_light_ptr,
                "ResolveComponent must track relocated component address");
        Require(args._resolve_instance() == new_light_ptr, "ReflectedPropertyPanel resolver must track relocated component");

        scene_a->GetRegister().RemoveComponent<ECS::LightComponent>(target);
        Require(context.ResolveComponent<ECS::LightComponent>() == nullptr,
                "removing component must invalidate ResolveComponent<LightComponent>");

        current_scene = scene_b.get();
        Require(!context.IsCurrent() && context.ResolveComponent<ECS::CCamera>() == nullptr,
                "scene switch must invalidate stale ComponentEditorContext");
        const auto prev_filter = scene_a->GetRegister().GetComponent<ECS::CCamera>(target)->_camera.UpsamplingFilter();
        Vector<UI::Dropdown *> dropdowns;
        CollectControls<UI::Dropdown>(panel, dropdowns);
        for (UI::Dropdown *dd : dropdowns)
            dd->SetSelectedIndex(1, true);
        Require(scene_a->GetRegister().GetComponent<ECS::CCamera>(target)->_camera.UpsamplingFilter() == prev_filter,
                "stale scene callback must no-op cleanly");

        current_scene = scene_a.get();
        Require(scene_a->BeginEntityMutation(true), "begin delete mutation");
        scene_a->RemoveObject(target);
        scene_a->FlushStreamingDeletions();
        scene_a->EndEntityMutation(true);
        Require(!context.IsCurrent() && context.ResolveComponent<ECS::CCamera>() == nullptr,
                "entity deletion must invalidate ComponentEditorContext");
    }

    void CheckBatchBoundsBakingAndAuthoringRevisions(const Path &root)
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        fs::create_directories(config._project_library_root);
        fs::create_directories(config._project_asset_root);
        WriteTextFile(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");

        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "initialize CPU-only AssetSystem");
        {
            const Guid mesh_guid = Guid::Generate();
            HashMap<Guid, AABB, GuidHasher> mesh_bounds;
            mesh_bounds.emplace(mesh_guid, AABB(Vector3f(-1.0f, -1.0f, -1.0f), Vector3f(1.0f, 1.0f, 1.0f)));

            SceneAssetDocument doc;
            doc._header._guid = Guid::Generate().ToString();
            doc._header._asset_name = "BatchBounds";
            doc._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
            doc._streaming_enabled = true;

            constexpr u32 kGroupCount = 60u;
            for (u32 g = 0u; g < kGroupCount; ++g)
            {
                const Guid root_guid = Guid::Generate();
                const Guid child_guid = Guid::Generate();
                SceneEntityDocument r;
                r._entity_guid = root_guid;
                r._tag_component._name = std::format("Root_{}", g);
                r._has_transform_component = r._has_hierarchy_component = true;
                r._transform_component._position = Vector3f(static_cast<f32>(g * 10u), 0.0f, 0.0f);
                r._hierarchy_component._sibling_index = g;
                r._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kDistance);
                if (g == 0u)
                {
                    r._streaming_settings._bounds_valid = true;
                    r._streaming_settings._world_bounds_min = Vector3f(-5.0f, -5.0f, -5.0f);
                    r._streaming_settings._world_bounds_max = Vector3f(5.0f, 5.0f, 5.0f);
                }

                SceneEntityDocument c;
                c._entity_guid = child_guid;
                c._tag_component._name = std::format("Child_{}", g);
                c._has_transform_component = c._has_hierarchy_component = c._has_static_mesh_component = true;
                c._hierarchy_component._parent_guid = root_guid;
                c._hierarchy_component._sibling_index = 0u;
                c._static_mesh_component._mesh_guid = mesh_guid.ToString();

                doc._entities.push_back(r);
                doc._entities.push_back(c);
            }

            Vector<SceneStreamingGroupDescriptor> batch_groups;
            HashMap<Guid, Guid, GuidHasher> entity_to_root;
            Require(SceneStreamingSystem::BuildGroupIndex(doc, batch_groups, entity_to_root), "build group index");
            Vector<SceneStreamingGroupDescriptor> single_groups = batch_groups;

            std::unordered_set<Guid, GuidHasher> skip_roots{batch_groups.front()._root_guid};
            SceneStreamingSystem::BakeBoundsOptions opts{};
            opts._skip_roots = &skip_roots;
            opts._stop_on_first_error = true;

            const auto t0 = std::chrono::steady_clock::now();
            Require(SceneStreamingSystem::BakeGroupBounds(doc, batch_groups, mesh_bounds, opts), "batch bake group bounds");
            const f64 batch_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();

            const auto t1 = std::chrono::steady_clock::now();
            for (size_t i = 1u; i < single_groups.size(); ++i)
            {
                Vector<SceneStreamingGroupDescriptor> one{single_groups[i]};
                Require(SceneStreamingSystem::BakeGroupBounds(doc, one, mesh_bounds), "single group bake");
                Require(batch_groups[i]._bounds_valid == one.front()._bounds_valid &&
                        batch_groups[i]._world_bounds._min == one.front()._world_bounds._min &&
                        batch_groups[i]._world_bounds._max == one.front()._world_bounds._max,
                        "batch BakeGroupBounds must match single-group bounds identically");
            }
            const f64 single_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count();
            Require(batch_groups.front()._world_bounds._min == Vector3f(-5.0f, -5.0f, -5.0f),
                    "skipped unloaded root must retain pre-baked bounds");

            std::cout << "[Metrics] BakeGroupBounds(60 groups): batchMs=" << batch_ms
                      << " perGroupLoopMs=" << single_ms << '\n';
        }
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
    }
}

int main(int argc, char **argv)
{
    Path artifact_root = argc >= 2
        ? fs::absolute(argv[1]).lexically_normal()
        : Path("F:/AiluEngine/TestArtifacts/EditorStreamingUiSmoke_Default");
    if (fs::exists(artifact_root))
        fs::remove_all(artifact_root);
    fs::create_directories(artifact_root);
    fs::current_path(artifact_root);

    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "EditorStreamingUiSmoke");
    int result = 0;
    try
    {
        CheckTreeViewVirtualizationAndIncrementalUpdates();
        CheckInspectorHandleResolutionAndInvalidation();
        CheckBatchBoundsBakingAndAuthoringRevisions(artifact_root);
        std::cout << "EditorStreamingUiSmoke PASS checks=" << s_checks << std::endl;
    }
    catch (const std::exception &ex)
    {
        std::cerr << "EditorStreamingUiSmoke FAIL checks=" << s_checks << ": " << ex.what() << std::endl;
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
