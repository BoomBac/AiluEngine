#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Application.h"
#include "UI/Style/UITheme.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Render/Camera.h"
#include "Inspector/TransformPropertyCommand.h"
#include "Scene/EntitySerializer.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Inspector/ComponentEditors/TransformComponentEditor.h"
#include "Inspector/ComponentEditors/CameraComponentEditor.h"
#include "Inspector/ComponentEditors/LightComponentEditor.h"
#include "Inspector/ComponentEditors/StaticMeshComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/MultiComponentEditor.h"
#include "Inspector/PhysicsComponentCommand.h"
#include "Scene/PrefabSystem.h"
#include "Assets/PrefabAsset.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/AudioComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Render/Material.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "Scene/TransformSystem.h"
#include <iostream>
#include <filesystem>
#include <limits>

using namespace Ailu;
using namespace Ailu::Editor;

static bool Failure(u32 line)
{
    std::cout << "FAIL assertion at InspectorMultiEditSmoke.cpp:" << line << '\n';
    return false;
}

static bool CheckSharedEditorForms()
{
    UI::VerticalBox panel;
    UI::HorizontalBox *inspector_value = nullptr;
    auto *inspector_row = AddPropertyRow(&panel, "Inspector", &inspector_value);
    auto *asset_value = AddAssetPropertyRow(&panel, "Asset", 78.0f);
    auto *asset_label = dynamic_cast<EditorText *>(asset_value->GetParent()->ChildAt(0));
    if (inspector_row->ChildAt(0)->GetSlotAs<UI::LinearSlot>()._size.x != 120.0f ||
        asset_label == nullptr || asset_label->GetSlotAs<UI::LinearSlot>()._size.x != 78.0f ||
        inspector_value == nullptr || inspector_value == inspector_row)
        return Failure(__LINE__);

    auto *info_value = AddInfoRow(&panel, "Texture width", 78.0f);
    info_value->SetText("1024");
    panel.Arrange(0.0f, 0.0f, 360.0f, 160.0f);
    panel.Update(0.0f);
    const Vector4f value_rect = info_value->GetArrangeRect();
    const Vector4f label_rect = info_value->GetParent()->GetParent()->ChildAt(0)->GetArrangeRect();
    const Vector4f row_rect = info_value->GetParent()->GetParent()->GetArrangeRect();
    if (value_rect.z < 50.0f || value_rect.w < info_value->FontSize() ||
        value_rect.x < label_rect.x + label_rect.z || value_rect.x + value_rect.z > row_rect.x + row_rect.z ||
        value_rect.y < row_rect.y || value_rect.y + value_rect.w > row_rect.y + row_rect.w)
        return Failure(__LINE__);

    // Secondary text is a semantic theme style, and resolves again when the theme changes.
    auto theme = UI::UITheme::DefaultDark();
    UI::UIElementVisualStyle secondary;
    secondary._visual._content_color = Color(0.2f, 0.3f, 0.4f, 1.0f);
    theme.SetElementVisualStyle("Editor.SecondaryText", secondary);
    UI::UIStyleContext context;
    context._theme = &theme;
    asset_label->ResolveStyle(context);
    if (asset_label->_color != secondary._visual._content_color)
        return Failure(__LINE__);
    secondary._visual._content_color = Color(0.7f, 0.6f, 0.5f, 1.0f);
    theme.SetElementVisualStyle("Editor.SecondaryText", secondary);
    asset_label->ResolveStyle(context);
    if (asset_label->_color != secondary._visual._content_color)
        return Failure(__LINE__);
    return true;
}

template<typename TControl>
static TControl *FindCameraControl(UI::UIElement &element, StringView key, bool inside_field = false)
{
    const bool matches = inside_field || element.Name() == key;
    if (matches)
        if (auto *control = dynamic_cast<TControl *>(&element))
            return control;
    for (const auto &child : element.GetChildren())
        if (auto *control = FindCameraControl<TControl>(*child, key, matches))
            return control;
    return nullptr;
}

struct CommandManagerScope
{
    CommandManagerScope() { EditorCommandManager::Get().Clear(); }
    ~CommandManagerScope() { EditorCommandManager::Get().Clear(); }
};

static bool CheckPropertyPanel()
{
    auto scene = MakeRef<SceneManagement::Scene>("InspectorPanelSmoke", false);
    const auto first = scene->AddObject("First");
    const auto second = scene->AddObject("Second");
    scene->GetRegister().GetComponent<ECS::TransformComponent>(first)->SetLocalPosition({1, 2, 3});
    scene->GetRegister().GetComponent<ECS::TransformComponent>(second)->SetLocalPosition({5, 2, 8});
    UI::VerticalBox panel;
    ComponentEditorContext context;
    context._scene = scene.get();
    context._entity = first;
    context._entities = {first, second};
    context._content = &panel;
    TransformComponentEditor editor;
    editor.Build(context);
    Vector<UI::InputBlock *> inputs;
    const auto collect = [&](auto &&self, UI::UIElement *element) -> void
    {
        if (auto *input = dynamic_cast<UI::InputBlock *>(element))
            inputs.push_back(input);
        for (const auto &child : element->GetChildren())
            self(self, child.get());
    };
    collect(collect, &panel);
    if (inputs.size() != 9)
        return Failure(__LINE__);
    const auto *property = UI::InputBlock::StaticType()->FindPropertyByName("_content");
    const auto text = [&](u32 index) { return property->Get<String>(inputs[index]); };
    if (text(0) != "--" || text(1) != "2.00" || text(2) != "--" || text(6) != "1.00")
        return Failure(__LINE__);
    TransformPropertyCommand change(scene, {first, second}, ETransformProperty::kPosition, 0);
    change.Preview(10);
    editor.Refresh(context);
    if (text(0) != "10.00" || text(2) != "--")
        return Failure(__LINE__);
    // Enter text selection explicitly: right click now opens the native context menu.
    inputs[0]->SelectAllText();
    inputs[0]->SetContent("unfinished input", false);
    editor.Refresh(context);
    if (text(0) != "unfinished input")
        return Failure(__LINE__);
    change.Undo();
    editor.Refresh(context);
    if (text(1) != "2.00" || text(2) != "--")
        return Failure(__LINE__);
    // Runtime SceneMgr copies have no shared ownership, but still use the same per-axis setters.
    ECS::TransformComponent runtime_component;
    runtime_component.SetLocalPosition({4, 5, 6});
    return TransformPropertyCommand::WriteValue(runtime_component, ETransformProperty::kPosition, 1, 20) &&
        runtime_component.GetLocalPosition() == Vector3f(4, 20, 6);
}

static bool CheckMultiEdit()
{
    auto scene = MakeRef<SceneManagement::Scene>("InspectorMultiEditSmoke", false);
    const auto first = scene->AddObject("First");
    const auto second = scene->AddObject("Second");
    const auto get = [&](ECS::Entity entity)
        { return scene->GetRegister().GetComponent<ECS::TransformComponent>(entity); };
    get(first)->SetLocalPosition({1, 2, 3});
    get(second)->SetLocalPosition({5, 2, 8});
    const auto revision = scene->EditRevision();
    auto command = MakeScope<TransformPropertyCommand>(scene, Vector<ECS::Entity>{first, second},
        ETransformProperty::kPosition, 0);
    command->Preview(9);
    command->Preview(10);
    if (get(first)->GetLocalPosition() != Vector3f(10, 2, 3) ||
        get(second)->GetLocalPosition() != Vector3f(10, 2, 8) || scene->EditRevision() <= revision)
        return Failure(__LINE__);
    EditorCommandManager manager;
    manager.ExecuteCommand(std::move(command));
    if (manager.UndoViews().size() != 1)
        return Failure(__LINE__);
    manager.Undo();
    if (get(first)->GetLocalPosition() != Vector3f(1, 2, 3) ||
        get(second)->GetLocalPosition() != Vector3f(5, 2, 8))
        return Failure(__LINE__);
    manager.Redo();
    if (get(first)->GetLocalPosition() != Vector3f(10, 2, 3) ||
        get(second)->GetLocalPosition() != Vector3f(10, 2, 8))
        return Failure(__LINE__);
    auto document = SceneManagement::EntitySerializer::BuildEntityDocument(*scene, second);
    JsonArchive writer;
    const String name = "entity";
    SerializerWrapper<SceneEntityDocument>::Serialize(&document, writer, &name);
    JsonArchive reader;
    if (!reader.LoadFromString(writer.SaveToString()))
        return Failure(__LINE__);
    SceneEntityDocument loaded;
    SerializerWrapper<SceneEntityDocument>::Deserialize(&loaded, reader, &name);
    if (loaded._transform_component._position != Vector3f(10, 2, 8))
        return Failure(__LINE__);
    TransformPropertyCommand single(scene, {first}, ETransformProperty::kScale, 1);
    single.Preview(4);
    if (get(first)->GetLocalScale() != Vector3f(1, 4, 1) || get(second)->GetLocalScale() != Vector3f(1, 1, 1))
        return Failure(__LINE__);
    single.Undo();
    if (get(first)->GetLocalScale() != Vector3f(1, 1, 1))
        return Failure(__LINE__);
    TransformPropertyCommand no_op(scene, {first}, ETransformProperty::kPosition, 0);
    no_op.Preview(std::numeric_limits<f32>::infinity());
    no_op.Preview(10);
    if (no_op.HasChanges())
        return Failure(__LINE__);
    get(first)->SetLocalRotation(Quaternion::EulerAngles({10, 20, 30}));
    get(second)->SetLocalRotation(Quaternion::EulerAngles({40, 50, 60}));
    const auto old_first = get(first)->_local_transform._rotation;
    const auto old_second = get(second)->_local_transform._rotation;
    TransformPropertyCommand rotation(scene, {first, second}, ETransformProperty::kRotation, 0);
    rotation.Preview(15);
    const auto first_euler = TransformPropertyCommand::ReadValue(*get(first), ETransformProperty::kRotation);
    const auto second_euler = TransformPropertyCommand::ReadValue(*get(second), ETransformProperty::kRotation);
    if (std::abs(first_euler.x - 15) > .001f || std::abs(first_euler.y - 20) > .001f ||
        std::abs(second_euler.x - 15) > .001f || std::abs(second_euler.z - 60) > .001f)
        return Failure(__LINE__);
    rotation.Undo();
    if (get(first)->_local_transform._rotation != old_first || get(second)->_local_transform._rotation != old_second)
        return Failure(__LINE__);
    scene->RemoveObject(second);
    const auto replacement = scene->AddObject("Replacement");
    get(replacement)->SetLocalPosition({99, 98, 97});
    manager.Undo();
    manager.Redo();
    if (get(replacement)->GetLocalPosition() != Vector3f(99, 98, 97))
        return Failure(__LINE__);
    EditorCommandManager pending_manager;
    auto pending = MakeScope<TransformPropertyCommand>(scene, Vector<ECS::Entity>{first},
        ETransformProperty::kPosition, 0);
    pending->Preview(25);
    const auto subscription = pending_manager.BeforeHistoryChange().Subscribe([&]()
    {
        if (pending != nullptr)
            pending_manager.ExecuteCommand(std::move(pending));
    });
    pending_manager.Undo();
    pending_manager.BeforeHistoryChange().Unsubscribe(subscription);
    if (get(first)->GetLocalPosition().x != 10 || !pending_manager.UndoViews().empty())
        return Failure(__LINE__);
    pending_manager.Redo();
    if (get(first)->GetLocalPosition().x != 25)
        return Failure(__LINE__);
    scene->GetRegister().RemoveComponent<ECS::TransformComponent>(first);
    manager.Undo();
    manager.Redo();
    scene.reset();
    manager.Undo();
    manager.Redo();
    return true;
}

static void RegisterCoverageComponents()
{
    auto &registry = ComponentEditorRegistry::Get();
#define REGISTER(component) registry.Register<ECS::component>(#component)
    registry.RegisterCustom<ECS::TransformComponent, TransformComponentEditor>("Transform", "Core", 0,
        false, false, false);
    REGISTER(ScriptComponent);
    REGISTER(LightComponent);
    REGISTER(StaticMeshComponent);
    REGISTER(CLightProbe);
    REGISTER(CLightProbeGroup);
    REGISTER(DDGIVolumeComponent);
    REGISTER(SurfelGIComponent);
    REGISTER(EnvironmentComponent);
    REGISTER(CCamera);
    REGISTER(PostprocessVolumeComponent);
    REGISTER(SpriteRendererComponent);
    REGISTER(AnimatorComponent);
    REGISTER(CSkeletonMesh);
    REGISTER(CRigidBody);
    REGISTER(CCollider);
    REGISTER(RigidBody2DComponent);
    REGISTER(Collider2DComponent);
    REGISTER(LocalFogVolumeComponent);
    REGISTER(CVXGI);
    REGISTER(AudioSourceComponent);
    REGISTER(AudioListenerComponent);
    registry.Register<ECS::TagComponent>("Tag", "Core", 10, false, false, false);
    registry.Register<ECS::PersistentIdComponent>("Persistent ID", "Core", 20, false, false, false);
    registry.Register<ECS::CHierarchy>("Hierarchy", "Core", 30, false, false, false);
#undef REGISTER
}

static bool CheckComponentCoverage()
{
    RegisterCoverageComponents();
    u32 checked_fields = 0;
    for (const auto &info : ComponentEditorRegistry::Get().Components())
    {
        if (info._component_type == ECS::CLightProbe::StaticComponentTypeId())
        {
            const auto editor = ComponentEditorRegistry::Get().CreateEditor(info, true);
            if (!editor || !editor->SupportsMultiEdit()) return Failure(__LINE__);
            std::cout << "PASS factory: CLightProbe (GPU allocation requires runtime validation)\n";
            continue;
        }
        auto scene = MakeRef<InspectorScene>("ComponentCoverage", false);
        const auto first = scene->AddObject("First");
        const auto second = scene->AddObject("Second");
        for (auto entity : {first, second})
            if (!info._has_component(scene->GetRegister(), entity))
                info._add_component(scene->GetRegister(), entity);
        UI::VerticalBox panel;
        ComponentEditorContext context;
        context._scene = scene.get();
        context._entity = first;
        context._entities = {first, second};
        context._component_info = &info;
        context._content = &panel;
        auto editor = ComponentEditorRegistry::Get().CreateEditor(info, true);
        if (!editor || !editor->SupportsMultiEdit())
            return Failure(__LINE__);
        editor->Build(context);
        const Vector<Guid> guids = {*scene->FindEntityGuid(first), *scene->FindEntityGuid(second)};
        for (const auto &field : BuildComponentInspectorFields(context))
        {
            const auto aggregate = ReadInspectorAggregate(field, *scene, guids);
            if (!aggregate._available || !aggregate._value || field._action || field._asset_type)
                continue;
            const auto original = *aggregate._value;
            const auto second_original = field._read(*scene, second);
            InspectorValue sample = original;
            if (auto *value = std::get_if<bool>(&sample)) *value = !*value;
            if (auto *value = std::get_if<double>(&sample)) *value += .125;
            if (auto *value = std::get_if<i64>(&sample))
            {
                if (field._choices.empty()) ++*value;
                else if (field._choice_values.empty()) *value = (*value + 1) % field._choices.size();
                else *value = field._choice_values.back();
            }
            if (auto *value = std::get_if<String>(&sample)) *value = "CoverageValue";
            if (auto *value = std::get_if<Vector4f>(&sample)) value->x += .125f;
            // Resource/relationship identity is tested separately; never load fabricated assets.
            if (std::holds_alternative<Guid>(sample))
                continue;
            InspectorPropertyCommand command(scene, guids, field);
            command.Preview(sample);
            const auto edited = field._read(*scene, first);
            if (field._read_only && edited != aggregate._value)
                return Failure(__LINE__);
            if (field._read(*scene, second) != edited)
                return Failure(__LINE__);
            command.Execute();
            command.Undo();
            if (field._read(*scene, first) != aggregate._value || field._read(*scene, second) != second_original)
            {
                std::cout << "FAIL restore: " << info._display_name << "/" << field._label << '\n';
                return Failure(__LINE__);
            }
            command.Execute();
            if (field._read(*scene, first) != edited || field._read(*scene, second) != edited)
                return Failure(__LINE__);
            command.Undo();
            ++checked_fields;
        }
        std::cout << "PASS component: " << info._display_name << '\n';
    }
    std::cout << "PASS coverage: 25 registered components, " << checked_fields << " field undo/redo checks\n";
    return ComponentEditorRegistry::Get().Components().size() == 25 && checked_fields > 150;
}

static bool CheckDynamicAndCoupledFields()
{
    auto scene = MakeRef<InspectorScene>("DynamicFields", false);
    const auto first = scene->AddObject("First");
    const auto second = scene->AddObject("Second");
    auto &registry = scene->GetRegister();
    const Vector<Guid> guids = {*scene->FindEntityGuid(first), *scene->FindEntityGuid(second)};
    ComponentEditorContext context;
    context._scene = scene.get();
    context._entity = first;
    context._entities = {first, second};
    const auto fields_for = [&](ECS::ComponentTypeId type)
    {
        context._component_info = ComponentEditorRegistry::Get().Find(type);
        for (auto entity : {first, second})
            if (!context._component_info->_has_component(registry, entity))
                context._component_info->_add_component(registry, entity);
        return BuildComponentInspectorFields(context);
    };
    const auto find = [](const Vector<InspectorField> &fields, const String &key) -> InspectorField
    {
        for (const auto &field : fields)
            if (field._key == key) return field;
        return {};
    };
    auto fields = fields_for(ECS::AnimatorComponent::StaticComponentTypeId());
    const Guid first_controller = Guid::Generate(), second_controller = Guid::Generate(), clip = Guid::Generate();
    registry.GetComponent<ECS::AnimatorComponent>(first)->_controller = first_controller;
    registry.GetComponent<ECS::AnimatorComponent>(second)->_controller = second_controller;
    InspectorPropertyCommand animator(scene, guids, find(fields, "_clip"));
    if (!animator.Preview(clip)) return Failure(__LINE__);
    animator.Execute();
    for (auto entity : {first, second})
        if (!registry.GetComponent<ECS::AnimatorComponent>(entity)->_controller.IsEmpty()) return Failure(__LINE__);
    animator.Undo();
    if (registry.GetComponent<ECS::AnimatorComponent>(first)->_controller != first_controller ||
        registry.GetComponent<ECS::AnimatorComponent>(second)->_controller != second_controller) return Failure(__LINE__);

    fields = fields_for(ECS::Collider2DComponent::StaticComponentTypeId());
    InspectorPropertyCommand add(scene, guids, find(fields, "add_shape"));
    add.Preview(true);
    add.Execute();
    fields = BuildComponentInspectorFields(context);
    const auto shape_key = fields.back()._key;
    InspectorPropertyCommand remove(scene, guids, find(fields, shape_key));
    remove.Preview(true);
    remove.Execute();
    if (!registry.GetComponent<ECS::Collider2DComponent>(first)->_shapes.empty()) return Failure(__LINE__);
    remove.Undo();
    if (registry.GetComponent<ECS::Collider2DComponent>(second)->_shapes.size() != 1) return Failure(__LINE__);
    remove.Execute();
    remove.Undo();
    add.Undo();
    if (!registry.GetComponent<ECS::Collider2DComponent>(second)->_shapes.empty()) return Failure(__LINE__);
    auto *collider = registry.GetComponent<ECS::Collider2DComponent>(first);
    collider->_preset = ECS::ECollisionPreset2D::kPlayer;
    ECS::ApplyCollisionPreset2D(collider->_collision_profile, collider->_preset);
    const auto previous_channel = collider->_collision_profile._object_type;
    InspectorPropertyCommand preset(scene, guids, find(fields, "object_type"));
    preset.Preview(i64(ECS::ECollisionChannel2D::kWorldStatic));
    preset.Execute();
    if (collider->_preset != ECS::ECollisionPreset2D::kCustom) return Failure(__LINE__);
    preset.Undo();
    if (collider->_preset != ECS::ECollisionPreset2D::kPlayer ||
        collider->_collision_profile._object_type != previous_channel) return Failure(__LINE__);

    fields = fields_for(ECS::StaticMeshComponent::StaticComponentTypeId());
    registry.GetComponent<ECS::StaticMeshComponent>(second)->_material_guids.resize(2);
    InspectorPropertyCommand add_slot(scene, guids, find(fields, "add_material"));
    add_slot.Preview(true);
    add_slot.Execute();
    if (registry.GetComponent<ECS::StaticMeshComponent>(first)->_p_mats.size() != 1 ||
        registry.GetComponent<ECS::StaticMeshComponent>(second)->_p_mats.size() != 3) return Failure(__LINE__);
    add_slot.Undo();
    if (!registry.GetComponent<ECS::StaticMeshComponent>(second)->_p_mats.empty() ||
        registry.GetComponent<ECS::StaticMeshComponent>(second)->_material_guids.size() != 2) return Failure(__LINE__);

    auto material = MakeRef<Render::Material>();
    material->SetCullMode(Render::ECullMode::kBack);
    for (auto entity : {first, second})
        registry.GetComponent<ECS::StaticMeshComponent>(entity)->_p_mats = {material};
    fields = BuildComponentInspectorFields(context);
    InspectorPropertyCommand shared_material(scene, guids, find(fields, "material:0:cull"));
    if (!shared_material.Preview(i64(Render::ECullMode::kFront))) return Failure(__LINE__);
    shared_material.Execute();
    shared_material.Undo();
    if (material->GetCullMode() != Render::ECullMode::kBack) return Failure(__LINE__);
    shared_material.Execute();
    if (material->GetCullMode() != Render::ECullMode::kFront) return Failure(__LINE__);
    auto replacement_material = MakeRef<Render::Material>();
    replacement_material->SetCullMode(Render::ECullMode::kNone);
    registry.GetComponent<ECS::StaticMeshComponent>(first)->_p_mats = {replacement_material};
    shared_material.Undo();
    if (material->GetCullMode() != Render::ECullMode::kBack ||
        replacement_material->GetCullMode() != Render::ECullMode::kNone) return Failure(__LINE__);

    fields = fields_for(ECS::ScriptComponent::StaticComponentTypeId());
    ECS::ScriptPropertyData script_property;
    script_property._name = "speed";
    script_property._type = ECS::EScriptPropertyType::kFloat;
    script_property._float_value = 1;
    registry.GetComponent<ECS::ScriptComponent>(first)->_properties = {script_property};
    script_property._float_value = 3;
    registry.GetComponent<ECS::ScriptComponent>(second)->_properties = {script_property};
    fields = BuildComponentInspectorFields(context);
    const auto speed = fields.back();
    if (!ReadInspectorAggregate(speed, *scene, guids)._mixed) return Failure(__LINE__);
    InspectorPropertyCommand script(scene, guids, speed);
    script.Preview(double(7));
    script.Execute();
    script.Undo();
    if (registry.GetComponent<ECS::ScriptComponent>(first)->_properties[0]._float_value != 1 ||
        registry.GetComponent<ECS::ScriptComponent>(second)->_properties[0]._float_value != 3) return Failure(__LINE__);
    registry.GetComponent<ECS::ScriptComponent>(second)->_properties[0]._type = ECS::EScriptPropertyType::kInt;
    if (ReadInspectorAggregate(speed, *scene, guids)._available) return Failure(__LINE__);
    registry.GetComponent<ECS::ScriptComponent>(second)->_properties.clear();
    script.Execute(); // Stale dynamic field safely skips the missing property.
    if (!registry.GetComponent<ECS::ScriptComponent>(second)->_properties.empty()) return Failure(__LINE__);

    fields = fields_for(ECS::CCamera::StaticComponentTypeId());
    registry.GetComponent<ECS::CCamera>(first)->_camera.Type(Render::ECameraType::kPerspective);
    registry.GetComponent<ECS::CCamera>(second)->_camera.Type(Render::ECameraType::kOrthographic);
    if (ReadInspectorAggregate(find(fields, "fov"), *scene, guids)._available ||
        ReadInspectorAggregate(find(fields, "size"), *scene, guids)._available) return Failure(__LINE__);
    fields = fields_for(ECS::CRigidBody::StaticComponentTypeId());
    registry.GetComponent<ECS::CRigidBody>(first)->_velocity = {1, 2, 3};
    registry.GetComponent<ECS::CRigidBody>(second)->_velocity = {4, 5, 6};
    InspectorPropertyCommand velocity(scene, guids, find(fields, "_velocity[0]"));
    const auto runtime_revision = scene->EditRevision();
    if (velocity.Preview(double(9)) || scene->EditRevision() != runtime_revision ||
        registry.GetComponent<ECS::CRigidBody>(second)->_velocity != Vector3f(4, 5, 6)) return Failure(__LINE__);
    InspectorPropertyCommand axis(scene, guids, find(fields, "_gravity_scale"));
    if (!axis.Preview(double(9))) return Failure(__LINE__);
    axis.Execute();
    if (registry.GetComponent<ECS::CRigidBody>(second)->_gravity_scale != 9) return Failure(__LINE__);
    scene->RemoveObject(second);
    const auto replacement = scene->AddObject("Replacement");
    registry.AddComponent<ECS::CRigidBody>(replacement);
    registry.GetComponent<ECS::CRigidBody>(replacement)->_velocity = {99, 98, 97};
    axis.Undo();
    axis.Execute();
    if (registry.GetComponent<ECS::CRigidBody>(replacement)->_velocity != Vector3f(99, 98, 97)) return Failure(__LINE__);
    scene.reset();
    axis.Undo();
    axis.Execute();
    std::cout << "PASS dynamic: animator coupled state, shape arrays, collision profile, material slots, "
        "script schema intersection, camera subtypes, vector axes and GUID lifetime\n";
    return true;
}

static bool CheckPhysicsConfiguration()
{
    auto source = MakeRef<InspectorScene>("PhysicsPrefabSource", false);
    const auto original = source->AddObject("PhysicsRoot");
    source->GetRegister().AddComponent<ECS::CRigidBody>(original);
    source->GetRegister().AddComponent<ECS::CCollider>(original);
    auto prefab = SceneManagement::PrefabSystem::CreatePrefabDocument(*source, original);
    auto scene = MakeRef<InspectorScene>("PhysicsInspector", false);
    const auto first = SceneManagement::PrefabSystem::Instantiate(*scene, *prefab)._root;
    const auto second = SceneManagement::PrefabSystem::Instantiate(*scene, *prefab)._root;
    auto &registry = scene->GetRegister();
    registry.GetComponent<ECS::CCollider>(second)->_friction = .8f;
    const Vector<Guid> guids = {*scene->FindEntityGuid(first), *scene->FindEntityGuid(second)};
    ComponentEditorContext context;
    context._scene = scene.get(); context._entity = first; context._entities = {first, second};
    context._component_info = ComponentEditorRegistry::Get().Find(ECS::CCollider::StaticComponentTypeId());
    const auto find = [&](const String &key)
    {
        for (const auto &field : BuildComponentInspectorFields(context))
            if (field._key == key) return field;
        return InspectorField{};
    };
    auto friction = find("_friction");
    if (!ReadInspectorAggregate(friction, *scene, guids)._mixed) return Failure(__LINE__);
    const auto revision = scene->EditRevision();
    InspectorPropertyCommand invalid(scene, guids, friction);
    if (invalid.Preview(double(-1)) || invalid.Preview(std::numeric_limits<double>::infinity()) ||
        scene->EditRevision() != revision || !scene->PrefabInstances()[0]._overrides.empty()) return Failure(__LINE__);
    CommandManagerScope history_scope;
    auto &manager = EditorCommandManager::Get();
    auto change = MakeScope<InspectorPropertyCommand>(scene, guids, friction);
    if (!change->Preview(double(.3))) return Failure(__LINE__);
    manager.ExecuteCommand(std::move(change));
    if (manager.UndoViews().size() != 1 || scene->PrefabInstances()[0]._overrides.size() != 1 ||
        scene->PrefabInstances()[1]._overrides.size() != 1) return Failure(__LINE__);
    manager.Undo();
    if (registry.GetComponent<ECS::CCollider>(first)->_friction != .5f || registry.GetComponent<ECS::CCollider>(second)->_friction != .8f ||
        !scene->PrefabInstances()[0]._overrides.empty() || !scene->PrefabInstances()[1]._overrides.empty()) return Failure(__LINE__);
    manager.Redo();
    if (registry.GetComponent<ECS::CCollider>(second)->_friction != .3f) return Failure(__LINE__);
    if (!SceneManagement::PrefabSystem::RevertProperty(*scene, first, *prefab, ECS::CCollider::StaticTypeName(), "_friction") ||
        registry.GetComponent<ECS::CCollider>(first)->_friction != .5f) return Failure(__LINE__);
    InspectorPropertyCommand shape(scene, guids, find("_type"));
    if (!shape.Preview(i64(ECS::EColliderType::kCapsule))) return Failure(__LINE__);
    shape.Execute();
    if (registry.GetComponent<ECS::CCollider>(first)->_param != Vector3f(.5f, 1, 1)) return Failure(__LINE__);
    shape.Undo();
    if (registry.GetComponent<ECS::CCollider>(first)->_type != ECS::EColliderType::kBox ||
        registry.GetComponent<ECS::CCollider>(first)->_param != Vector3f(.5f)) return Failure(__LINE__);
    shape.Execute();
    context._component_info = ComponentEditorRegistry::Get().Find(ECS::CRigidBody::StaticComponentTypeId());
    const auto mass = find("_mass");
    registry.GetComponent<ECS::CRigidBody>(first)->_motion = EPhysics3DMotion::kStatic;
    InspectorPropertyCommand disabled(scene, guids, mass);
    if (disabled.Preview(double(10)) || registry.GetComponent<ECS::CRigidBody>(second)->_mass != 1) return Failure(__LINE__);
    registry.GetComponent<ECS::CRigidBody>(first)->_motion = EPhysics3DMotion::kDynamic;
    UI::VerticalBox panel;
    context._content = &panel;
    bool passed = false;
    {
        MultiComponentEditor editor;
        editor.Build(context);
        UI::InputBlock *input = nullptr;
        UI::Text *error = nullptr;
        const auto collect = [&](auto &&self, UI::UIElement *element, bool in_mass) -> void
        {
            in_mass |= element->Name() == "_mass";
            if (in_mass) if (auto *candidate = dynamic_cast<UI::InputBlock *>(element)) input = candidate;
            if (element->Name() == "_mass:error") error = dynamic_cast<UI::Text *>(element);
            for (const auto &child : element->GetChildren()) self(self, child.get(), in_mass);
        };
        collect(collect, &panel, false);
        if (input && error)
        {
            input->SetContent("2"); input->SetContent("20");
            passed = registry.GetComponent<ECS::CRigidBody>(first)->_mass == 1;
            editor.FinishEdit();
            passed &= registry.GetComponent<ECS::CRigidBody>(second)->_mass == 20;
            input->SetContent("-1"); editor.FinishEdit(); editor.Refresh(context);
            passed &= registry.GetComponent<ECS::CRigidBody>(first)->_mass == 20 && input->GetContent() == "-1" &&
                !error->GetText().empty();
            input->SetContent("3"); editor.FinishEdit();
            passed &= registry.GetComponent<ECS::CRigidBody>(first)->_mass == 3;
        }
    }
    if (!passed) return Failure(__LINE__);
    registry.GetComponent<ECS::CRigidBody>(first)->_velocity = Vector3f(9);
    registry.SetComponentEnabled<ECS::CRigidBody>(first, false);
    PhysicsComponentCommand<ECS::CRigidBody> remove(scene, first, false);
    remove.Execute();
    if (registry.HasComponent<ECS::CRigidBody>(first)) return Failure(__LINE__);
    remove.Undo();
    if (registry.GetComponent<ECS::CRigidBody>(first)->_mass != 3 || registry.IsComponentEnabled<ECS::CRigidBody>(first) ||
        registry.GetComponent<ECS::CRigidBody>(first)->_velocity != Vector3f::kZero) return Failure(__LINE__);
    remove.Execute();
    PhysicsComponentCommand<ECS::CRigidBody> add(scene, first, true);
    add.Execute(); add.Undo(); add.Execute();
    if (!registry.HasComponent<ECS::CRigidBody>(first)) return Failure(__LINE__);
    scene->RemoveObject(first);
    const auto replacement = scene->AddObject("Replacement");
    add.Undo(); remove.Undo();
    if (registry.HasComponent<ECS::CRigidBody>(replacement)) return Failure(__LINE__);
    {
        auto runtime_scene = std::make_unique<InspectorScene>(*source);
        UI::VerticalBox runtime_panel;
        context._scene = runtime_scene.get(); context._entity = original; context._entities = {original};
        context._content = &runtime_panel;
        MultiComponentEditor runtime_editor;
        runtime_editor.Build(context);
        UI::InputBlock *runtime_input = nullptr;
        const auto collect = [&](auto &&self, UI::UIElement *element) -> void
        {
            if (auto *input = dynamic_cast<UI::InputBlock *>(element)) runtime_input = input;
            for (const auto &child : element->GetChildren()) self(self, child.get());
        };
        collect(collect, &runtime_panel);
        if (!runtime_input) return Failure(__LINE__);
        runtime_scene.reset();
        runtime_input->SetContent("7");
        runtime_editor.FinishEdit(); runtime_editor.Refresh(context);
        if (source->GetRegister().GetComponent<ECS::CRigidBody>(original)->_mass != 1) return Failure(__LINE__);
    }
    std::cout << "PASS physics: deferred input, rejected range, readonly velocity, disabled mass, grouped friction undo, Prefab override and component undo\n";
    return true;
}

static bool CheckGenericPanel()
{
    auto scene = MakeRef<InspectorScene>("GenericPanel", false);
    const auto first = scene->AddObject("First");
    const auto second = scene->AddObject("Second");
    auto &registry = scene->GetRegister();
    registry.AddComponent<ECS::AudioSourceComponent>(first);
    registry.AddComponent<ECS::AudioSourceComponent>(second);
    registry.GetComponent<ECS::AudioSourceComponent>(first)->_volume = .2f;
    registry.GetComponent<ECS::AudioSourceComponent>(second)->_volume = .7f;
    registry.SetComponentEnabled<ECS::AudioSourceComponent>(second, false);
    UI::VerticalBox panel;
    CommandManagerScope history_scope;
    auto &manager = EditorCommandManager::Get();
    bool current = true;
    bool passed = false;
    {
        MultiComponentEditor editor;
        ComponentEditorContext context;
        context._scene = scene.get();
        context._entity = first;
        context._entities = {first, second};
        context._component_info = ComponentEditorRegistry::Get().Find(
            ECS::AudioSourceComponent::StaticComponentTypeId());
        context._content = &panel;
        context._is_current = [&] { return current; };
        editor.Build(context);
        UI::InputBlock *volume = nullptr;
        UI::CheckBox *enabled = nullptr;
        const auto collect = [&](auto &&self, UI::UIElement *element, String key) -> void
        {
            if (element->Name() == "_volume" || element->Name() == "component_enabled") key = element->Name();
            if (key == "_volume")
                if (auto *input = dynamic_cast<UI::InputBlock *>(element)) volume = input;
            if (key == "component_enabled")
                if (auto *checkbox = dynamic_cast<UI::CheckBox *>(element)) enabled = checkbox;
            for (const auto &child : element->GetChildren()) self(self, child.get(), key);
        };
        collect(collect, &panel, "");
        const auto *content = UI::InputBlock::StaticType()->FindPropertyByName("_content");
        if (volume && enabled && enabled->IsMixed() && content->Get<String>(volume) == "--")
        {
            volume->SetContent(".5");
            volume->SetContent(".6");
            manager.Undo(); // Finishes the pending field before undoing it.
            passed = registry.GetComponent<ECS::AudioSourceComponent>(first)->_volume == .2f &&
                registry.GetComponent<ECS::AudioSourceComponent>(second)->_volume == .7f;
            manager.Redo();
            passed &= registry.GetComponent<ECS::AudioSourceComponent>(first)->_volume == .6f &&
                registry.GetComponent<ECS::AudioSourceComponent>(second)->_volume == .6f;
            enabled->SetChecked(true);
            passed &= registry.IsComponentEnabled<ECS::AudioSourceComponent>(second);
            manager.Undo();
            passed &= registry.IsComponentEnabled<ECS::AudioSourceComponent>(first) &&
                !registry.IsComponentEnabled<ECS::AudioSourceComponent>(second);
            current = false;
            volume->SetContent(".9");
            passed &= registry.GetComponent<ECS::AudioSourceComponent>(first)->_volume == .6f;
        }
    }
    return passed;
}

static bool CheckCameraInspectorUndo()
{
    auto scene = MakeRef<InspectorScene>("CameraInspectorUndo", false);
    const auto first = scene->AddObject("First Camera");
    const auto second = scene->AddObject("Second Camera");
    auto &registry = scene->GetRegister();
    registry.AddComponent<ECS::CCamera>(first);
    registry.AddComponent<ECS::CCamera>(second);
    auto *first_camera = registry.GetComponent<ECS::CCamera>(first);
    auto *second_camera = registry.GetComponent<ECS::CCamera>(second);
    first_camera->_camera.Near(0.1f);
    second_camera->_camera.Near(0.2f);
    first_camera->_camera.Aspect(1.2f);
    second_camera->_camera.Aspect(1.8f);
    first_camera->_camera.Type(Render::ECameraType::kPerspective);
    second_camera->_camera.Type(Render::ECameraType::kPerspective);

    const auto *info = ComponentEditorRegistry::Get().Find(ECS::CCamera::StaticComponentTypeId());
    if (info == nullptr) return Failure(__LINE__);
    CommandManagerScope history_scope;
    auto &manager = EditorCommandManager::Get();
    bool passed = true;

    UI::VerticalBox single_panel;
    UI::CheckBox single_enabled;
    ComponentEditorContext single_context;
    single_context._scene = scene.get();
    single_context._entity = first;
    single_context._entities = {first};
    single_context._component_info = info;
    single_context._content = &single_panel;
    single_context._enabled_checkbox = &single_enabled;
    single_context._is_current = [] { return true; };
    single_enabled.SetChecked(true, false);
    UI::InputBlock *single_vertical_fov = nullptr;
    bool single_has_orthographic_size = false;
    {
        CameraComponentEditor editor;
        editor.Build(single_context);
        auto *near_input = FindCameraControl<UI::InputBlock>(single_panel, "near");
        auto *aspect_input = FindCameraControl<UI::InputBlock>(single_panel, "aspect");
        auto *type_dropdown = FindCameraControl<UI::Dropdown>(single_panel, "type");
        single_vertical_fov = FindCameraControl<UI::InputBlock>(single_panel, "fov");
        single_has_orthographic_size =
            FindCameraControl<UI::InputBlock>(single_panel, "size") != nullptr;
        if (near_input == nullptr || aspect_input == nullptr || single_vertical_fov == nullptr ||
            single_has_orthographic_size || type_dropdown == nullptr)
            passed = false;
        else
        {
            near_input->SetContent("0.3");
            near_input->SetContent("0.35");
            aspect_input->SetContent("1.6");
            single_vertical_fov->SetContent("72");
            passed &= std::abs(first_camera->_camera.Near() - 0.35f) < 0.0001f &&
                std::abs(first_camera->_camera.Aspect() - 1.6f) < 0.0001f &&
                std::abs(first_camera->_camera.VerticalFov() - 72.0f) < 0.0001f &&
                manager.UndoViews().size() == 2u; // FOV is still being previewed until Undo finishes the edit.
            manager.Undo();
            passed &= std::abs(first_camera->_camera.VerticalFov() - 60.0f) < 0.0001f;
            manager.Undo();
            passed &= std::abs(first_camera->_camera.Aspect() - 1.2f) < 0.0001f &&
                std::abs(first_camera->_camera.Near() - 0.35f) < 0.0001f;
            manager.Undo();
            passed &= std::abs(first_camera->_camera.Near() - 0.1f) < 0.0001f;
            manager.Redo();
            passed &= std::abs(first_camera->_camera.Near() - 0.35f) < 0.0001f;
            manager.Redo();
            passed &= std::abs(first_camera->_camera.Aspect() - 1.6f) < 0.0001f;
            manager.Redo();
            passed &= std::abs(first_camera->_camera.VerticalFov() - 72.0f) < 0.0001f;
            type_dropdown->SetSelectedIndex(static_cast<i32>(Render::ECameraType::kOrthographic));
            passed &= first_camera->_camera.Type() == Render::ECameraType::kOrthographic;
            manager.Undo();
            passed &= first_camera->_camera.Type() == Render::ECameraType::kPerspective;
            manager.Redo();
            passed &= first_camera->_camera.Type() == Render::ECameraType::kOrthographic;
            single_enabled.SetChecked(false);
            passed &= !registry.IsComponentEnabled<ECS::CCamera>(first);
            manager.Undo();
            passed &= registry.IsComponentEnabled<ECS::CCamera>(first);
            manager.Redo();
            passed &= !registry.IsComponentEnabled<ECS::CCamera>(first);
        }
    }
    if (!passed) return Failure(__LINE__);
    {
        UI::VerticalBox orthographic_panel;
        single_context._content = &orthographic_panel;
        CameraComponentEditor editor;
        editor.Build(single_context);
        const bool has_size = FindCameraControl<UI::InputBlock>(orthographic_panel, "size") != nullptr;
        const bool has_vertical_fov =
            FindCameraControl<UI::InputBlock>(orthographic_panel, "fov") != nullptr;
        if (!has_size || has_vertical_fov) return Failure(__LINE__);
    }

    UI::VerticalBox multi_panel;
    ComponentEditorContext multi_context;
    multi_context._scene = scene.get();
    multi_context._entity = first;
    multi_context._entities = {first, second};
    multi_context._component_info = info;
    multi_context._content = &multi_panel;
    multi_context._is_current = [] { return true; };
    {
        MultiComponentEditor editor;
        editor.Build(multi_context);
        auto *near_input = FindCameraControl<UI::InputBlock>(multi_panel, "near");
        auto *aspect_input = FindCameraControl<UI::InputBlock>(multi_panel, "aspect");
        if (near_input == nullptr || aspect_input == nullptr)
            passed = false;
        else
        {
            passed &= near_input->GetContent() == "--" && aspect_input->GetContent() == "--";
            near_input->SetContent("0.4");
            near_input->SetContent("0.45");
            aspect_input->SetContent("1.7");
            editor.FinishEdit();
            passed &= std::abs(first_camera->_camera.Near() - 0.45f) < 0.0001f &&
                std::abs(second_camera->_camera.Near() - 0.45f) < 0.0001f &&
                std::abs(first_camera->_camera.Aspect() - 1.7f) < 0.0001f &&
                std::abs(second_camera->_camera.Aspect() - 1.7f) < 0.0001f;
            manager.Undo();
            passed &= std::abs(first_camera->_camera.Aspect() - 1.6f) < 0.0001f &&
                std::abs(second_camera->_camera.Aspect() - 1.8f) < 0.0001f &&
                std::abs(first_camera->_camera.Near() - 0.45f) < 0.0001f;
            manager.Undo();
            passed &= std::abs(first_camera->_camera.Near() - 0.35f) < 0.0001f &&
                std::abs(second_camera->_camera.Near() - 0.2f) < 0.0001f;
            manager.Redo();
            manager.Redo();
            passed &= std::abs(first_camera->_camera.Near() - 0.45f) < 0.0001f &&
                std::abs(second_camera->_camera.Near() - 0.45f) < 0.0001f &&
                std::abs(first_camera->_camera.Aspect() - 1.7f) < 0.0001f &&
                std::abs(second_camera->_camera.Aspect() - 1.7f) < 0.0001f;
        }
    }
    if (!passed) return Failure(__LINE__);
    std::cout << "PASS camera_inspector: single and multi Camera fields preserve independent Undo/Redo values\n";
    return true;
}

static bool CheckLightRadiusInspector()
{
    auto scene = MakeRef<SceneManagement::Scene>("LightRadiusInspectorSmoke", false);
    const auto first = scene->AddObject("FirstLight");
    scene->GetRegister().AddComponent<ECS::LightComponent>(first);
    auto &scene_registry = scene->GetRegister();
    ECS::Signature transform_signature;
    transform_signature.set(scene_registry.GetComponentTypeID<ECS::TransformComponent>(), true);
    auto *transforms = scene_registry.RegisterSystem<ECS::TransformSystem>(transform_signature);
    const auto light = [&](ECS::Entity entity) { return scene->GetRegister().GetComponent<ECS::LightComponent>(entity); };
    const auto accepts_cpu_profile = [&]()
    {
        for (auto entity : scene_registry.EntityView<ECS::TransformComponent>())
            scene_registry.EntitySignatureChanged(entity);
        transforms->Update(scene_registry, 0.0f);
        auto snapshot = Render::LightTransport::BuildCpuTraceSceneSnapshot(*scene);
        if (!snapshot._success)
        {
            std::cout << "CPU snapshot fixture failed: " << snapshot._error << '\n';
            return false;
        }
        Render::LightTransport::CpuTransportSceneAccess access;
        String error;
        return Render::LightTransport::BuildCpuTransportSceneAccess(snapshot._scene, Vector3f::kZero, false, access, error);
    };
    for (const auto type : {ECS::ELightType::kSpot, ECS::ELightType::kPoint, ECS::ELightType::kDirectional})
    {
        light(first)->_type = type;
        light(first)->_light._source_radius = 0.05f;
        light(first)->_light._angular_radius = 0.265f;
        if (accepts_cpu_profile()) return Failure(__LINE__);
        UI::VerticalBox panel;
        ComponentEditorContext context;
        context._scene = scene.get();
        context._entity = first;
        context._entities = {first};
        context._content = &panel;
        LightComponentEditor editor;
        editor.Build(context);
        auto *radius = FindCameraControl<UI::Slider>(panel,
            type == ECS::ELightType::kDirectional ? "LightAngularRadius" : "LightSourceRadius");
        if (radius == nullptr) return Failure(__LINE__);
        const auto revision = scene->EditRevision();
        radius->SetValue(0.0f);
        if (radius->GetValue() != 0.0f || scene->EditRevision() <= revision || !accepts_cpu_profile())
            return Failure(__LINE__);
        CommandManagerScope history_scope;
        auto &manager = EditorCommandManager::Get();
        manager.Undo(); // Commits the pending slider edit, then undoes it.
        const f32 initial_radius = type == ECS::ELightType::kDirectional ? 0.265f : 0.05f;
        const f32 restored_radius = type == ECS::ELightType::kDirectional
            ? light(first)->_light._angular_radius : light(first)->_light._source_radius;
        if (std::abs(restored_radius - initial_radius) > 0.0001f || accepts_cpu_profile())
            return Failure(__LINE__);
        manager.Redo();
        const f32 redone_radius = type == ECS::ELightType::kDirectional
            ? light(first)->_light._angular_radius : light(first)->_light._source_radius;
        if (std::abs(redone_radius) > 0.0001f || !accepts_cpu_profile())
            return Failure(__LINE__);
    }
    const auto second = scene->AddObject("SecondLight");
    scene->GetRegister().AddComponent<ECS::LightComponent>(second);
    light(first)->_type = ECS::ELightType::kSpot;
    light(first)->_light._source_radius = 0.05f;
    light(second)->_type = ECS::ELightType::kPoint;
    light(second)->_light._source_radius = 0.2f;
    auto &registry = ComponentEditorRegistry::Get();
    if (registry.Find(ECS::LightComponent::StaticComponentTypeId()) == nullptr)
        registry.Register<ECS::LightComponent>("Light");
    ComponentEditorContext context;
    context._scene = scene.get();
    context._entity = first;
    context._entities = {first, second};
    context._component_info = registry.Find(ECS::LightComponent::StaticComponentTypeId());
    bool found = false;
    for (const auto &field : BuildComponentInspectorFields(context))
    {
        if (field._key != "_light._source_radius") continue;
        if (!field._read(*scene, first) || !field._read(*scene, second)) return Failure(__LINE__);
        InspectorPropertyCommand command(scene, {*scene->FindEntityGuid(first), *scene->FindEntityGuid(second)}, field);
        command.Preview(0.0);
        command.Execute();
        if (light(first)->_light._source_radius != 0.0f || light(second)->_light._source_radius != 0.0f || !accepts_cpu_profile())
            return Failure(__LINE__);
        command.Undo();
        if (light(first)->_light._source_radius != 0.05f || light(second)->_light._source_radius != 0.2f || accepts_cpu_profile())
            return Failure(__LINE__);
        command.Execute();
        if (!accepts_cpu_profile()) return Failure(__LINE__);
        found = true;
    }
    return found;
}

static bool CheckStaticMeshEditorUndo()
{
    auto scene = MakeRef<SceneManagement::Scene>("StaticMeshEditorUndoSmoke", false);
    const auto entity = scene->AddObject("Mesh");
    auto &registry = scene->GetRegister();
    registry.AddComponent<ECS::StaticMeshComponent>(entity);
    auto material = MakeRef<Render::Material>();
    material->SetCullMode(Render::ECullMode::kBack);
    auto *component = registry.GetComponent<ECS::StaticMeshComponent>(entity);
    component->_p_mats = {material};
    component->_material_guids = {Guid::EmptyGuid()};
    const auto *info = ComponentEditorRegistry::Get().Find(ECS::StaticMeshComponent::StaticComponentTypeId());
    if (info == nullptr) return Failure(__LINE__);

    CommandManagerScope history_scope;
    auto &manager = EditorCommandManager::Get();
    UI::VerticalBox panel;
    ComponentEditorContext context;
    context._scene = scene.get();
    context._entity = entity;
    context._entities = {entity};
    context._component_info = info;
    context._content = &panel;
    context._is_current = [] { return true; };
    u32 rebuild_count = 0u;
    context._request_rebuild = [&rebuild_count] { ++rebuild_count; };
    {
        StaticMeshComponentEditor editor;
        editor.Build(context);
        Vector<UI::Dropdown *> material_dropdowns;
        const auto collect = [&](auto &&self, UI::UIElement *element) -> void
        {
            if (auto *dropdown = dynamic_cast<UI::Dropdown *>(element);
                dropdown != nullptr && dynamic_cast<UI::ObjectAssetDropdown *>(element) == nullptr)
                material_dropdowns.push_back(dropdown);
            for (const auto &child : element->GetChildren())
                self(self, child.get());
        };
        collect(collect, &panel);
        if (material_dropdowns.size() != 2u)
            return Failure(__LINE__);
        auto *surface_dropdown = material_dropdowns[0];
        auto *cull_dropdown = material_dropdowns[1];
        if (surface_dropdown->GetSelectedIndex() != static_cast<i32>(Render::ESurfaceType::kOpaque) ||
            cull_dropdown->GetSelectedIndex() != static_cast<i32>(Render::ECullMode::kBack))
            return Failure(__LINE__);

        const auto scene_revision = scene->EditRevision();
        cull_dropdown->SetSelectedIndex(static_cast<i32>(Render::ECullMode::kFront));
        if (material->GetCullMode() != Render::ECullMode::kFront || manager.UndoViews().size() != 1u ||
            scene->EditRevision() != scene_revision)
            return Failure(__LINE__);
        manager.Undo();
        if (material->GetCullMode() != Render::ECullMode::kBack)
            return Failure(__LINE__);
        manager.Redo();
        if (material->GetCullMode() != Render::ECullMode::kFront)
            return Failure(__LINE__);
    }
    std::cout << "PASS static_mesh_editor: material cull edits Undo/Redo without Scene dirtying\n";
    return true;
}

// Exercise the exact shared command used by the view and outliner, against an unsaved temporary scene.
static bool CheckEntityDeleteUndo()
{
    using namespace Ailu::SceneManagement;
    CommandManagerScope history;
    auto scene=MakeRef<Scene>("Delete Undo Fixture",false);
    auto &sm=SceneMgr::Get(); sm.OpenTemporaryScene(scene);
    struct Close {SceneMgr &sm;~Close(){sm.CloseTemporaryScene();}} close{sm};
    if(sm.ActiveScene()!=scene.get()) return Failure(__LINE__);
    const auto a=scene->AddObject("A"), b=scene->AddObject("B"), c=scene->AddObject("C");
    const auto child=scene->AddObject("Child"), grand=scene->AddObject("Grandchild");
    if(!scene->Reparent(child,b,false) || !scene->Reparent(grand,child,false)) return Failure(__LINE__);
    const Guid ga=scene->GetEntityGuid(a), gb=scene->GetEntityGuid(b), gc=scene->GetEntityGuid(c);
    const Guid gchild=scene->GetEntityGuid(child), gg=scene->GetEntityGuid(grand);
    auto &reg=scene->GetRegister();
    auto *transform=reg.GetComponent<ECS::TransformComponent>(child);
    const Transform before=transform->_local_transform;
    transform->_local_transform._position.x=17.f;
    scene->SetEntityEnabled(grand,false);
    auto &manager=EditorCommandManager::Get();
    if(!manager.ExecuteCommand(MakeScope<TransformCommand>(*scene,child,before))._success) return Failure(__LINE__);
    if(!DeleteEntitiesWithUndo(*scene,{child,b,a,child}) || scene->FindEntity(ga)!=ECS::kInvalidEntity ||
        scene->FindEntity(gb)!=ECS::kInvalidEntity || scene->FindEntity(gg)!=ECS::kInvalidEntity ||
        scene->FindEntity(gc)!=c) return Failure(__LINE__);
    auto exact=[&]{
        const auto aa=scene->FindEntity(ga),bb=scene->FindEntity(gb),cc=scene->FindEntity(gchild),dd=scene->FindEntity(gg);
        const auto *ar=reg.GetComponent<ECS::CHierarchy>(aa),*br=reg.GetComponent<ECS::CHierarchy>(bb);
        const auto *cr=reg.GetComponent<ECS::CHierarchy>(cc),*dr=reg.GetComponent<ECS::CHierarchy>(dd);
        return ar && br && cr && dr && reg.GetComponent<ECS::CHierarchy>(scene->SceneRoot())->_first_child==aa &&
            ar->_next_sibling==bb && br->_next_sibling==c && br->_first_child==cc && cr->_parent==bb &&
            cr->_first_child==dd && dr->_parent==cc && !dr->_enabled &&
            reg.GetComponent<ECS::TransformComponent>(cc)->_local_transform._position.x==17.f;
    };
    if(!manager.Undo()._success || !exact() || !manager.Redo()._success || !manager.Undo()._success || !exact())
        return Failure(__LINE__);
    // Undo the preceding transform across the delete/restore boundary; the runtime entity changed.
    if(!manager.Undo()._success ||
        reg.GetComponent<ECS::TransformComponent>(scene->FindEntity(gchild))->_local_transform._position.x!=before._position.x ||
        !manager.Redo()._success || !exact()) return Failure(__LINE__);
    const auto restored_b=scene->FindEntity(gb);
    reg.GetComponent<ECS::TagComponent>(restored_b)->_prefab_entity=Guid::Generate();
    if(DeleteEntitiesWithUndo(*scene,{c,restored_b}) || !scene->IsValidEntity(c) || !exact()) return Failure(__LINE__);
    return true;
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf;
    if (argc != 4)
    {
        std::cerr << "Usage: InspectorMultiEditSmoke <project.ailuproject> <engine_res_root> <cache_directory>\n";
        return 2;
    }

    const std::filesystem::path project_path(argv[1]);
    const std::filesystem::path engine_res_root(argv[2]);
    const std::filesystem::path cache_root(argv[3]);
    std::filesystem::create_directories(cache_root);
    Application::SetAppCachePath(cache_root.wstring());

    LogMgr::Init();
    ApplicationInitContext init;
    init._project_file_path = project_path.wstring();
    init._runtime_engine_root = engine_res_root.wstring();
    init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    init._enable_audio = false;
    init._batch = true;
    init._render_width = 64u;
    init._render_height = 64u;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 64u;
    desc._window_height = desc._gameview_height = 64u;
    Application app;
    if (app.Initialize(desc, init) != 0)
    {
        app.Finalize();
        LogMgr::Shutdown();
        return 1;
    }

    bool passed = true;
    const auto run = [&](const char *name, auto check)
    {
        const bool result = check();
        std::cout << (result ? "PASS group=" : "FAIL group=") << name << '\n';
        passed &= result;
    };
    try
    {
        run("entity_delete_undo", CheckEntityDeleteUndo);
        run("shared_editor_forms", CheckSharedEditorForms);
        run("transform", CheckMultiEdit);
        run("transform_panel", CheckPropertyPanel);
        run("coverage", CheckComponentCoverage);
        run("dynamic", CheckDynamicAndCoupledFields);
        run("generic_panel", CheckGenericPanel);
        run("camera_inspector_undo", CheckCameraInspectorUndo);
        run("physics", CheckPhysicsConfiguration);
        run("light_radius_inspector", CheckLightRadiusInspector);
        run("static_mesh_editor", CheckStaticMeshEditorUndo);
        std::cout << (passed ? "PASS" : "FAIL")
            << ": Inspector mixed-value UI, multi-edit, undo/redo, serialization and lifetime\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "InspectorMultiEditSmoke FAIL: " << error.what() << '\n';
        passed = false;
    }
    app.Finalize();
    LogMgr::Shutdown();
    return passed ? 0 : 1;
}
