#include "Framework/Script/ScriptEntity.h"
#include "Objects/Type.h"

#include "Framework/Math/MatrixMath.h"
#include "Framework/Math/Transform.h"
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
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/Scene.h"
#include "Assets/PrefabAsset.h"
#include "Assets/AssetDatabase.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Animation/Clip.h"
#include "Audio/AudioClip.h"
#include "Input/InputActionAsset.h"
#include "Render/2D/Sprite.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Framework/Common/AssetSystem.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Vfx/VfxAsset.h"

#include <stdexcept>

namespace Ailu
{
    namespace
    {
        template<typename T>
        T MakeScriptHandle(SceneManagement::Scene *scene, ECS::Entity entity)
        {
            T result;
            result._scene = scene;
            result._entity = entity;
            return result;
        }

        ScriptComponent MakeScriptComponent(SceneManagement::Scene *scene, ECS::Entity entity, const String &type_name)
        {
            ScriptComponent result = MakeScriptHandle<ScriptComponent>(scene, entity);
            result._type_name = type_name;
            return result;
        }

        ScriptAssetValue MakeScriptAssetValue(const Guid &guid, const String &asset_type)
        {
            ScriptAssetValue result;
            result._guid = guid;
            result._asset_type = asset_type;
            return result;
        }

        String NormalizeComponentProperty(String property)
        {
            if (!property.empty() && property.front() != '_')
                property.insert(property.begin(), '_');
            return property;
        }

        bool IsComponentType(const String &type_name, StringView short_name)
        {
            return type_name == std::format("Ailu.ECS.{}", short_name);
        }

        template<typename T>
        T *GetComponent(const ScriptComponent &component)
        {
            return component.IsValid() && component._type_name == T::StaticTypeName()
                       ? component._scene->GetRegister().GetComponent<T>(component._entity)
                       : nullptr;
        }

        bool AddComponentByName(SceneManagement::Scene &scene, ECS::Entity entity, const String &type_name)
        {
            auto &reg = scene.GetRegister();
            if (type_name == ECS::TagComponent::StaticTypeName()) reg.AddComponent<ECS::TagComponent>(entity);
            else if (type_name == ECS::PersistentIdComponent::StaticTypeName()) reg.AddComponent<ECS::PersistentIdComponent>(entity);
            else if (type_name == ECS::TransformComponent::StaticTypeName()) reg.AddComponent<ECS::TransformComponent>(entity);
            else if (type_name == ECS::ScriptComponent::StaticTypeName()) reg.AddComponent<ECS::ScriptComponent>(entity);
            else if (type_name == ECS::StaticMeshComponent::StaticTypeName()) reg.AddComponent<ECS::StaticMeshComponent>(entity);
            else if (type_name == ECS::LightComponent::StaticTypeName()) reg.AddComponent<ECS::LightComponent>(entity);
            else if (type_name == ECS::CCamera::StaticTypeName()) reg.AddComponent<ECS::CCamera>(entity);
            else if (type_name == ECS::EnvironmentComponent::StaticTypeName()) reg.AddComponent<ECS::EnvironmentComponent>(entity);
            else if (type_name == ECS::CHierarchy::StaticTypeName()) reg.AddComponent<ECS::CHierarchy>(entity);
            else if (type_name == ECS::CLightProbe::StaticTypeName()) reg.AddComponent<ECS::CLightProbe>(entity);
            else if (type_name == ECS::DDGIVolumeComponent::StaticTypeName()) reg.AddComponent<ECS::DDGIVolumeComponent>(entity);
            else if (type_name == ECS::CRigidBody::StaticTypeName()) reg.AddComponent<ECS::CRigidBody>(entity);
            else if (type_name == ECS::CCollider::StaticTypeName()) reg.AddComponent<ECS::CCollider>(entity);
            else if (type_name == ECS::RigidBody2DComponent::StaticTypeName()) reg.AddComponent<ECS::RigidBody2DComponent>(entity);
            else if (type_name == ECS::Collider2DComponent::StaticTypeName()) reg.AddComponent<ECS::Collider2DComponent>(entity);
            else if (type_name == ECS::CSkeletonMesh::StaticTypeName()) reg.AddComponent<ECS::CSkeletonMesh>(entity);
            else if (type_name == ECS::CVXGI::StaticTypeName()) reg.AddComponent<ECS::CVXGI>(entity);
            else if (type_name == ECS::SpriteRendererComponent::StaticTypeName()) reg.AddComponent<ECS::SpriteRendererComponent>(entity);
            else if (type_name == ECS::VfxComponent::StaticTypeName())
                reg.AddComponent<ECS::VfxComponent>(entity);
            else if (type_name == ECS::AudioSourceComponent::StaticTypeName()) reg.AddComponent<ECS::AudioSourceComponent>(entity);
            else if (type_name == ECS::AudioListenerComponent::StaticTypeName()) reg.AddComponent<ECS::AudioListenerComponent>(entity);
            else return false;
            scene.MarkStructureChanged();
            return true;
        }

        bool RemoveComponentByName(SceneManagement::Scene &scene, ECS::Entity entity, const String &type_name)
        {
            auto &reg = scene.GetRegister();
            if (type_name == ECS::TagComponent::StaticTypeName()) reg.RemoveComponent<ECS::TagComponent>(entity);
            else if (type_name == ECS::PersistentIdComponent::StaticTypeName()) reg.RemoveComponent<ECS::PersistentIdComponent>(entity);
            else if (type_name == ECS::TransformComponent::StaticTypeName()) reg.RemoveComponent<ECS::TransformComponent>(entity);
            else if (type_name == ECS::ScriptComponent::StaticTypeName()) reg.RemoveComponent<ECS::ScriptComponent>(entity);
            else if (type_name == ECS::RigidBody2DComponent::StaticTypeName()) reg.RemoveComponent<ECS::RigidBody2DComponent>(entity);
            else if (type_name == ECS::Collider2DComponent::StaticTypeName()) reg.RemoveComponent<ECS::Collider2DComponent>(entity);
            else if (type_name == ECS::DDGIVolumeComponent::StaticTypeName()) reg.RemoveComponent<ECS::DDGIVolumeComponent>(entity);
            else if (type_name == ECS::SpriteRendererComponent::StaticTypeName()) reg.RemoveComponent<ECS::SpriteRendererComponent>(entity);
            else if (type_name == ECS::VfxComponent::StaticTypeName())
                reg.RemoveComponent<ECS::VfxComponent>(entity);
            else return false;
            scene.MarkStructureChanged();
            return true;
        }

        ECS::TransformComponent *ResolveTransform(const ScriptTransform &script_transform)
        {
            if (script_transform._scene == nullptr || !script_transform._scene->IsValidEntity(script_transform._entity))
                return nullptr;
            return script_transform._scene->GetRegister().GetComponent<ECS::TransformComponent>(script_transform._entity);
        }

        Transform GetWorldTransform(const ECS::TransformComponent &transform)
        {
            return transform._world_dirty
                       ? transform._local_transform
                       : Transform(transform.GetPosition(), transform.GetRotation(), transform.GetScale());
        }

        void SetWorldTransform(const ScriptTransform &script_transform, const Transform &world_transform)
        {
            auto *transform = ResolveTransform(script_transform);
            if (transform == nullptr)
                return;

            Matrix4x4f local_matrix = Transform::ToMatrix(world_transform);
            const auto *hierarchy = script_transform._scene->GetRegister().GetComponent<ECS::CHierarchy>(script_transform._entity);
            if (hierarchy != nullptr && hierarchy->_parent != ECS::kInvalidEntity &&
                !script_transform._scene->IsSceneRoot(hierarchy->_parent))
            {
                const auto *parent = script_transform._scene->GetRegister().GetComponent<ECS::TransformComponent>(hierarchy->_parent);
                if (parent != nullptr)
                    local_matrix = local_matrix * Math::MatrixInverse(parent->_world_matrix);
            }

            const Transform local_transform = Transform::FromMatrix(local_matrix);
            bool edited = false;
            edited |= transform->SetLocalPosition(local_transform._position);
            edited |= transform->SetLocalRotation(local_transform._rotation);
            edited |= transform->SetLocalScale(local_transform._scale);
            if (edited)
                script_transform._scene->MarkEdited();
        }
    }

    bool ScriptComponent::IsValid() const
    {
        return _scene != nullptr && _scene->IsValidEntity(_entity) &&
               _scene->GetRegister().HasComponentType(_entity, ECS::RegisterComponentType(_type_name));
    }

    String ScriptComponent::GetTypeName() const { return _type_name; }

    bool ScriptComponent::IsEnabled() const
    {
        if (!IsValid()) return false;
        const auto &reg = _scene->GetRegister();
        if (IsComponentType(_type_name, "RigidBody2DComponent")) return reg.IsComponentEnabled<ECS::RigidBody2DComponent>(_entity);
        if (IsComponentType(_type_name, "Collider2DComponent")) return reg.IsComponentEnabled<ECS::Collider2DComponent>(_entity);
        if (IsComponentType(_type_name, "SpriteRendererComponent")) return reg.IsComponentEnabled<ECS::SpriteRendererComponent>(_entity);
        return true;
    }

    void ScriptComponent::SetEnabled(bool enabled) const
    {
        if (!IsValid()) return;
        auto &reg = _scene->GetRegister();
        if (IsComponentType(_type_name, "RigidBody2DComponent")) reg.SetComponentEnabled<ECS::RigidBody2DComponent>(_entity, enabled);
        else if (IsComponentType(_type_name, "Collider2DComponent")) reg.SetComponentEnabled<ECS::Collider2DComponent>(_entity, enabled);
        else if (IsComponentType(_type_name, "SpriteRendererComponent")) reg.SetComponentEnabled<ECS::SpriteRendererComponent>(_entity, enabled);
        _scene->MarkEdited();
    }

    bool ScriptComponent::SetFloat(const String &property, f32 value) const
    {
        if (!IsValid()) return false;
        const String name = NormalizeComponentProperty(property);
        if (auto *comp = GetComponent<ECS::RigidBody2DComponent>(*this))
        {
            if (name == "_gravity_scale") comp->_gravity_scale = value;
            else if (name == "_linear_damping") comp->_linear_damping = value;
            else if (name == "_angular_damping") comp->_angular_damping = value;
            else return false;
        }
        else if (auto *comp = GetComponent<ECS::Collider2DComponent>(*this); comp != nullptr && !comp->_shapes.empty())
        {
            auto &shape = comp->_shapes.back();
            if (name == "_radius") shape._radius = value;
            else if (name == "_height") shape._height = value;
            else if (name == "_density") shape._density = value;
            else if (name == "_friction") shape._friction = value;
            else if (name == "_restitution") shape._restitution = value;
            else return false;
        }
        else return false;
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::SetInt(const String &property, i32 value) const
    {
        if (!IsValid()) return false;
        const String name = NormalizeComponentProperty(property);
        if (auto *comp = GetComponent<ECS::SpriteRendererComponent>(*this))
        {
            if (name == "_sorting_layer") comp->_sorting_layer = static_cast<i16>(value);
            else if (name == "_order_in_layer") comp->_order_in_layer = value;
            else return false;
        }
        else return false;
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::SetBool(const String &property, bool value) const
    {
        if (!IsValid()) return false;
        const String name = NormalizeComponentProperty(property);
        if (auto *comp = GetComponent<ECS::RigidBody2DComponent>(*this))
        {
            if (name == "_fixed_rotation") comp->_fixed_rotation = value;
            else if (name == "_continuous") comp->_continuous = value;
            else if (name == "_allow_sleep") comp->_allow_sleep = value;
            else return false;
        }
        else if (auto *comp = GetComponent<ECS::SpriteRendererComponent>(*this))
        {
            if (name == "_flip_x") comp->_flip_x = value;
            else if (name == "_flip_y") comp->_flip_y = value;
            else if (name == "_visible") comp->_visible = value;
            else return false;
        }
        else if (auto *comp = GetComponent<ECS::Collider2DComponent>(*this); comp != nullptr && !comp->_shapes.empty())
        {
            if (name != "_is_trigger") return false;
            comp->_shapes.back()._is_trigger = value;
        }
        else return false;
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::SetString(const String &, const String &) const { return false; }
    bool ScriptComponent::SetVector2(const String &property, const Vector2f &value) const
    {
        if (!IsValid()) return false;
        auto *comp = GetComponent<ECS::Collider2DComponent>(*this);
        if (comp == nullptr || comp->_shapes.empty() || NormalizeComponentProperty(property) != "_size") return false;
        comp->_shapes.back()._size = value;
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::SetVector3(const String &property, const Vector3f &value) const
    {
        if (!IsValid()) return false;
        const String name = NormalizeComponentProperty(property);
        if (auto *rigid_body = GetComponent<ECS::CRigidBody>(*this); rigid_body != nullptr && name == "_velocity")
            rigid_body->_velocity = value;
        else if (auto *collider = GetComponent<ECS::CCollider>(*this); collider != nullptr && name == "_center")
            collider->_center = value;
        else if (auto *collider = GetComponent<ECS::CCollider>(*this); collider != nullptr && name == "_param")
            collider->_param = value;
        else return false;
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::AddBoxShape(const Vector2f &size, bool is_trigger) const
    {
        auto *comp = GetComponent<ECS::Collider2DComponent>(*this);
        if (comp == nullptr) return false;
        ECS::ColliderShape2D shape;
        shape._size = size;
        shape._is_trigger = is_trigger;
        comp->_shapes.emplace_back(shape);
        _scene->MarkEdited();
        return true;
    }

    bool ScriptComponent::Add(const ScriptEntity &entity, const String &type_name)
    {
        return entity.AddComponent(type_name).IsValid();
    }

    bool ScriptComponent::SetEntityFloat(const ScriptEntity &entity, const String &type_name, const String &property, f32 value)
    {
        return entity.GetComponent(type_name).SetFloat(property, value);
    }

    bool ScriptComponent::SetEntityBool(const ScriptEntity &entity, const String &type_name, const String &property, bool value)
    {
        return entity.GetComponent(type_name).SetBool(property, value);
    }

    bool ScriptComponent::SetEntityVector3(const ScriptEntity &entity, const String &type_name, const String &property,
                                           const Vector3f &value)
    {
        return entity.GetComponent(type_name).SetVector3(property, value);
    }

    bool ScriptComponent::AddEntityBoxShape(const ScriptEntity &entity, const String &type_name, const Vector2f &size,
                                            bool is_trigger)
    {
        return entity.GetComponent(type_name).AddBoxShape(size, is_trigger);
    }

    bool ScriptTransform::IsValid() const
    {
        return ResolveTransform(*this) != nullptr;
    }
    Vector3f ScriptTransform::GetLocalPosition() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? transform->GetLocalPosition() : Vector3f::kZero;
    }
    void ScriptTransform::SetLocalPosition(const Vector3f &position) const
    {
        if (auto *transform = ResolveTransform(*this); transform != nullptr && transform->SetLocalPosition(position))
            _scene->MarkEdited();
    }
    Math::Quaternion ScriptTransform::GetLocalRotation() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? transform->GetLocalRotation() : Math::Quaternion::Identity();
    }
    void ScriptTransform::SetLocalRotation(const Math::Quaternion &rotation) const
    {
        if (auto *transform = ResolveTransform(*this); transform != nullptr && transform->SetLocalRotation(rotation))
            _scene->MarkEdited();
    }
    Vector3f ScriptTransform::GetLocalScale() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? transform->GetLocalScale() : Vector3f::kOne;
    }
    void ScriptTransform::SetLocalScale(const Vector3f &scale) const
    {
        if (auto *transform = ResolveTransform(*this); transform != nullptr && transform->SetLocalScale(scale))
            _scene->MarkEdited();
    }
    Vector3f ScriptTransform::GetPosition() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? GetWorldTransform(*transform)._position : Vector3f::kZero;
    }
    void ScriptTransform::SetPosition(const Vector3f &position) const
    {
        SetWorldTransform(*this, Transform(position, GetRotation(), GetScale()));
    }
    Math::Quaternion ScriptTransform::GetRotation() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? GetWorldTransform(*transform)._rotation : Math::Quaternion::Identity();
    }
    void ScriptTransform::SetRotation(const Math::Quaternion &rotation) const
    {
        SetWorldTransform(*this, Transform(GetPosition(), rotation, GetScale()));
    }
    Vector3f ScriptTransform::GetScale() const
    {
        const auto *transform = ResolveTransform(*this);
        return transform != nullptr ? GetWorldTransform(*transform)._scale : Vector3f::kOne;
    }
    void ScriptTransform::SetScale(const Vector3f &scale) const
    {
        SetWorldTransform(*this, Transform(GetPosition(), GetRotation(), scale));
    }
    Vector3f ScriptTransform::GetForward() const
    {
        return GetRotation() * Vector3f::kForward;
    }
    Vector3f ScriptTransform::GetRight() const
    {
        return GetRotation() * Vector3f::kRight;
    }
    Vector3f ScriptTransform::GetUp() const
    {
        return GetRotation() * Vector3f::kUp;
    }
    bool ScriptEntity::IsValid() const { return _scene != nullptr && _scene->IsValidEntity(_entity); }
    String ScriptEntity::GetName() const
    {
        if (!IsValid()) return {};
        const auto *tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(_entity);
        return tag != nullptr ? tag->_name : String{};
    }
    void ScriptEntity::SetName(const String &name) const
    {
        if (IsValid()) _scene->RenameEntity(_entity, name);
    }
    String ScriptEntity::GetGuid() const { return IsValid() ? _scene->GetEntityGuid(_entity).ToString() : String{}; }
    ScriptTransform ScriptEntity::GetTransform() const { return MakeScriptHandle<ScriptTransform>(_scene, _entity); }
    std::optional<ScriptRigidBody2D> ScriptEntity::GetRigidBody2D() const
    {
        return IsValid() && _scene->GetRegister().HasComponent<ECS::RigidBody2DComponent>(_entity) ?
                   std::optional<ScriptRigidBody2D>(MakeScriptHandle<ScriptRigidBody2D>(_scene, _entity)) : std::nullopt;
    }
    std::optional<ScriptCollider2D> ScriptEntity::GetCollider2D() const
    {
        return IsValid() && _scene->GetRegister().HasComponent<ECS::Collider2DComponent>(_entity) ?
                   std::optional<ScriptCollider2D>(ScriptCollider2D(_scene, _entity)) : std::nullopt;
    }
    std::optional<ScriptSpriteRenderer> ScriptEntity::GetSprite() const
    {
        return IsValid() && _scene->GetRegister().HasComponent<ECS::SpriteRendererComponent>(_entity) ?
                   std::optional<ScriptSpriteRenderer>(MakeScriptHandle<ScriptSpriteRenderer>(_scene, _entity)) : std::nullopt;
    }
    std::optional<ScriptVfx> ScriptEntity::GetVfx() const
    {
        const auto handle = ScriptVfx::FromEntity(*this);
        return handle.IsValid() ? std::optional<ScriptVfx>(handle) : std::nullopt;
    }
    std::optional<ScriptAnimator> ScriptEntity::GetAnimator() const
    {
        return IsValid() && _scene->GetRegister().HasComponent<ECS::AnimatorComponent>(_entity) ?
                   std::optional<ScriptAnimator>(ScriptAnimator(_scene, _entity)) : std::nullopt;
    }
    std::optional<ScriptAudioSource> ScriptEntity::GetAudio() const
    {
        return IsValid() && _scene->GetRegister().HasComponent<ECS::AudioSourceComponent>(_entity) ?
                   std::optional<ScriptAudioSource>(MakeScriptHandle<ScriptAudioSource>(_scene, _entity)) : std::nullopt;
    }
    void ScriptEntity::Destroy() const
    {
        if (IsValid()) _scene->RemoveObject(_entity);
    }

    bool ScriptEntity::HasComponent(const String &type_name) const
    {
        return IsValid() && _scene->GetRegister().HasComponentType(_entity, ECS::RegisterComponentType(type_name));
    }

    ScriptComponent ScriptEntity::AddComponent(const String &type_name) const
    {
        if (!IsValid() || HasComponent(type_name) || !AddComponentByName(*_scene, _entity, type_name)) return {};
        return MakeScriptComponent(_scene, _entity, type_name);
    }

    ScriptComponent ScriptEntity::GetComponent(const String &type_name) const
    {
        return HasComponent(type_name) ? MakeScriptComponent(_scene, _entity, type_name) : ScriptComponent{};
    }

    bool ScriptEntity::RemoveComponent(const String &type_name) const
    {
        return IsValid() && HasComponent(type_name) && RemoveComponentByName(*_scene, _entity, type_name);
    }

    ScriptAssetValue ScriptAssetValue::Sprite() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Sprite"); }
    ScriptAssetValue ScriptAssetValue::Texture2D() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Texture2D"); }
    ScriptAssetValue ScriptAssetValue::Material() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Material"); }
    ScriptAssetValue ScriptAssetValue::Mesh() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Mesh"); }
    ScriptAssetValue ScriptAssetValue::SkeletonMesh() { return MakeScriptAssetValue(Guid::EmptyGuid(), "SkeletonMesh"); }
    ScriptAssetValue ScriptAssetValue::AnimationClip() { return MakeScriptAssetValue(Guid::EmptyGuid(), "AnimationClip"); }
    ScriptAssetValue ScriptAssetValue::AudioClip() { return MakeScriptAssetValue(Guid::EmptyGuid(), "AudioClip"); }
    ScriptAssetValue ScriptAssetValue::Script() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Script"); }
    ScriptAssetValue ScriptAssetValue::Prefab() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Prefab"); }
    ScriptAssetValue ScriptAssetValue::Widget() { return MakeScriptAssetValue(Guid::EmptyGuid(), "Widget"); }
    ScriptAssetValue ScriptAssetValue::InputAction() { return MakeScriptAssetValue(Guid::EmptyGuid(), "InputAction"); }
    ScriptAssetValue ScriptAssetValue::VfxAsset() { return MakeScriptAssetValue(Guid::EmptyGuid(), "VfxAsset"); }

    const Type *ScriptAssetValue::ResolveType(const String &asset_type)
    {
        if (asset_type == "Sprite") return Render::Sprite::StaticType();
        if (asset_type == "Texture2D") return Render::Texture2D::StaticType();
        if (asset_type == "Material") return Render::Material::StaticType();
        if (asset_type == "Mesh") return Render::Mesh::StaticType();
        if (asset_type == "SkeletonMesh") return Render::SkeletonMesh::StaticType();
        if (asset_type == "AnimationClip") return AnimationClip::StaticType();
        if (asset_type == "AudioClip") return AudioClip::StaticType();
        if (asset_type == "Script" || asset_type == "ScriptAsset") return ScriptAsset::StaticType();
        if (asset_type == "Prefab" || asset_type == "PrefabAssetDocument") return PrefabAssetDocument::StaticType();
        if (asset_type == "Widget" || asset_type == "WidgetAsset") return WidgetAsset::StaticType();
        if (asset_type == "InputAction" || asset_type == "InputActionAsset") return InputActionAsset::StaticType();
        if (asset_type == "VfxAsset")
            return Ailu::VfxAsset::StaticType();
        return FindAssetType(asset_type);
    }

    bool ScriptAssetValue::IsTypeCompatible(const String &asset_type, const Type *actual_type)
    {
        const Type *expected_type = ResolveType(asset_type);
        if (expected_type == nullptr) return false;
        for (; actual_type != nullptr; actual_type = actual_type->BaseType())
            if (actual_type == expected_type) return true;
        return false;
    }

    ScriptAssetValue ScriptAssetValue::FromReference(const String &asset_type, const String &reference)
    {
        ScriptAssetValue value = MakeScriptAssetValue(Guid::EmptyGuid(), asset_type);
        const Type *expected_type = ResolveType(asset_type);
        if (expected_type == nullptr) throw std::invalid_argument("Unsupported script asset type: " + asset_type);
        if (reference.empty()) return value;
        auto *resources = AssetSystem::TryGet();
        if (resources == nullptr || reference.find('\0') != String::npos)
            throw std::invalid_argument("Script asset reference cannot be resolved: " + reference);

        if (reference.find("://") != String::npos)
        {
            String uri;
            if (AssetSystem::TryNormalizeAssetUri(reference, uri))
            {
                const auto record = resources->Database().Find(uri);
                if (record && IsTypeCompatible(asset_type, record->_type))
                    value._guid = record->_guid;
            }
        }
        else
        {
            const Guid guid(reference);
            const auto record = resources->Database().Find(guid);
            if (record && IsTypeCompatible(asset_type, record->_type))
                value._guid = guid;
        }
        if (value._guid.IsEmpty()) throw std::invalid_argument("Missing or incompatible " + asset_type + " reference: " + reference);
        return value;
    }

    bool ScriptAssetValue::IsValid() const
    {
        if (_guid.IsEmpty() || AssetSystem::TryGet() == nullptr) return false;
        try { return !FromReference(_asset_type, _guid.ToString())._guid.IsEmpty(); }
        catch (const std::invalid_argument &) { return false; }
    }
}
