#include "Framework/Script/ScriptScene.h"

#include "Assets/PrefabAsset.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Application.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxSystem.h"
#include <cmath>
#include <stdexcept>
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"

namespace Ailu
{
    namespace
    {
        ScriptEntity MakeScriptEntity(SceneManagement::Scene *scene, ECS::Entity entity)
        {
            ScriptEntity result;
            result._scene = scene;
            result._entity = entity;
            return result;
        }
    }

    ScriptScene ScriptScene::CurrentScene()
    {
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        ScriptScene result;
        result._scene = scene;
        return result;
    }
    bool ScriptScene::IsValid() const { return _scene != nullptr; }
    ScriptEntity ScriptScene::FindEntity(const String &guid) const
    {
        return IsValid() ? MakeScriptEntity(_scene, _scene->FindEntity(Guid(guid))) : ScriptEntity{};
    }
    ScriptEntity ScriptScene::FindEntityByName(const String &name) const
    {
        if (!IsValid()) return {};
        u32 index = 0u;
        for (const auto &tag : _scene->GetRegister().View<ECS::TagComponent>())
        {
            const ECS::Entity entity = _scene->GetRegister().GetEntity<ECS::TagComponent>(index++);
            if (_scene->IsSceneRoot(entity))
                continue;
            if (tag._name == name) return MakeScriptEntity(_scene, entity);
        }
        return MakeScriptEntity(_scene, ECS::kInvalidEntity);
    }
    ScriptEntity ScriptScene::Find(const String &name) const { return FindEntityByName(name); }
    ScriptEntity ScriptScene::FindGuid(const String &guid) const { return FindEntity(guid); }
    ScriptEntity ScriptScene::CreateEntity(const String &name) const
    {
        return IsValid() ? MakeScriptEntity(_scene, _scene->AddObject(name)) : ScriptEntity{};
    }
    ScriptEntity ScriptScene::CreateEntity(const ScriptAssetValue &prefab) const
    {
        if (!IsValid() || prefab._guid.IsEmpty())
            return {};

        AssetSystem::Get().LoadSnapshot<PrefabAssetDocument>(prefab._guid);
        const Ref<PrefabAssetDocument> prefab_asset = AssetSystem::Get().GetHandle<PrefabAssetDocument>(prefab._guid).ResolveMutableSnapshot();
        if (prefab_asset == nullptr)
            return {};

        const SceneManagement::PrefabInstantiateResult result = SceneManagement::PrefabSystem::Instantiate(*_scene, *prefab_asset);
        return result._root == ECS::kInvalidEntity ? ScriptEntity{} : MakeScriptEntity(_scene, result._root);
    }
    bool ScriptScene::DestroyEntity(const ScriptEntity &entity) const
    {
        if (!IsValid() || entity._scene != _scene || !_scene->IsValidEntity(entity._entity))
            return false;
        _scene->RemoveObject(entity._entity);
        return true;
    }
    ScriptEntity ScriptScene::Spawn(const ScriptAssetValue &prefab) const { return CreateEntity(prefab); }
    ScriptEntity ScriptScene::SpawnVfx(const ScriptAssetValue &asset, const Vector3f &position) const
    {
        if ((Application::Instance() != nullptr && !Application::IsMainThread()) || !std::isfinite(position.x) ||
            !std::isfinite(position.y) || !std::isfinite(position.z) || AssetSystem::TryGet() == nullptr || asset._guid.IsEmpty() ||
            ScriptAssetValue::ResolveType(asset._asset_type) != VfxAsset::StaticType())
            return {};
        try
        {
            auto &scenes = SceneManagement::SceneMgr::Get();
            if (_scene == nullptr || scenes.ActiveScene() != _scene || !scenes.IsPlaying())
                return {};
        }
        catch (const std::logic_error &)
        {
            return {};
        }
        const auto metadata = AssetSystem::Get().Database().Find(asset._guid);
        if (!metadata || metadata->_type != VfxAsset::StaticType() || AssetSystem::Get().LoadSnapshot<VfxAsset>(asset._guid) == nullptr)
            return {};
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr)
            return {};
        const auto entity = CreateEntity("VfxOneShot");
        if (!entity.IsValid())
            return {};
        auto &component = _scene->GetRegister().AddComponent<ECS::VfxComponent>(entity._entity);
        component._asset_guid = asset._guid;
        component._play_on_awake = true;
        component._auto_destroy = true;
        auto *transform = _scene->GetRegister().GetComponent<ECS::TransformComponent>(entity._entity);
        transform->SetLocalPosition(position);
        String error;
        if (!system->Control(_scene->GetRegister(), entity._entity, ECS::EVfxPlaybackAction::kPlay, error))
        {
            _scene->GetRegister().RemoveComponent<ECS::VfxComponent>(entity._entity);
            (void) _scene->DiscardUnpublishedEntity(entity._entity);
            return {};
        }
        return entity;
    }
    ScriptCamera ScriptScene::GetMainCamera() const
    {
        if (!IsValid()) return {};
        u32 index = 0u;
        for (const auto &camera : _scene->GetRegister().View<ECS::CCamera>())
        {
            const ECS::Entity entity = _scene->GetRegister().GetEntity<ECS::CCamera>(index++);
            const auto *tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
            if (tag != nullptr && tag->_tag == "MainCamera" && _scene->IsEntityEnabled(entity) &&
                _scene->GetRegister().IsComponentEnabled<ECS::CCamera>(entity))
            {
                ScriptCamera result;
                result._scene = _scene;
                result._entity = entity;
                return result;
            }
        }
        return {};
    }
}
