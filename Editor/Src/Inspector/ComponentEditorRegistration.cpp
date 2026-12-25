#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditCommand.h"
#include "Scene/Components/LocalVolumetricCloudComponent.h"
#include "Render/Texture.h"
#include "UI/ObjectAssetDropdown.h"
#include <algorithm>
#include <cmath>
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditors/TerrainComponentEditor.h"
#include "Inspector/ComponentEditors/TransformComponentEditor.h"
#include "Inspector/ComponentEditors/LightComponentEditor.h"
#include "Inspector/ComponentEditors/ScriptComponentEditor.h"
#include "Inspector/ComponentEditors/StaticMeshComponentEditor.h"
#include "Inspector/ComponentEditors/CameraComponentEditor.h"
#include "Inspector/ComponentEditors/SpriteRendererComponentEditor.h"
#include "Inspector/ComponentEditors/LightProbeComponentEditor.h"
#include "Inspector/ComponentEditors/LightProbeGroupComponentEditor.h"
#include "Inspector/ComponentEditors/DDGIVolumeComponentEditor.h"
#include "Inspector/ComponentEditors/SurfelGIComponentEditor.h"
#include "Inspector/ComponentEditors/EnvironmentComponentEditor.h"
#include "Inspector/MultiComponentEditor.h"
#include "Inspector/ComponentEditors/PersistentIdComponentEditor.h"
#include "Inspector/ComponentEditors/RigidBody2DComponentEditor.h"
#include "Inspector/ComponentEditors/Collider2DComponentEditor.h"
#include "Inspector/ComponentEditors/AnimatorComponentEditor.h"
#include "Inspector/ComponentEditors/VfxComponentEditor.h"
#include "Inspector/ComponentEditors/TagComponentEditor.h"
#include "Inspector/ComponentEditors/PostprocessVolumeComponentEditor.h"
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
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/WaterComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            class LocalVolumetricCloudComponentEditor final : public IComponentEditor
            {
            public:
                void Build(ComponentEditorContext &context) override
                {
                    using Component = ECS::LocalVolumetricCloudComponent;
                    const auto *component = context.GetComponent<Component>();
                    if (!component || !context._content)
                        return;
                    _session.Begin(context);
                    auto *asset = AddObjectAssetDropdownRow(context._content, "Density Volume",
                        Render::Texture3D::StaticType(), component->_density_texture);
                    asset->_on_object_asset_selected += [this, context](const Guid &guid, const Ref<Object> &)
                    {
                        EditComponentMember<Component>(_session, context, "_density_texture", "Density Volume", false,
                            &Component::_density_texture, [guid](Guid &field) { field = guid; });
                    };
                    AddFloatInputRow(context._content, "Density Multiplier", std::to_string(component->_density_multiplier),
                        [this, context](f32 value)
                        {
                            if (std::isfinite(value))
                                EditComponentMember<Component>(_session, context, "_density_multiplier", "Density Multiplier", true,
                                    &Component::_density_multiplier, [value](f32 &field) { field = std::clamp(value, 0.0f, 16.0f); });
                        });
                    auto *follow = AddCheckBoxRow(context._content, "Follow Global Wind", component->_follow_global_wind);
                    follow->_on_click += [this, context](bool enabled)
                    {
                        EditComponentMember<Component>(_session, context, "_follow_global_wind", "Follow Global Wind", false,
                            &Component::_follow_global_wind, [enabled](bool &field) { field = enabled; });
                    };
                    _session.BindContent(context._content);
                }

            private:
                ComponentEditSession _session;
            };
        }

        void RegisterComponentEditors()
        {
            auto &registry = ComponentEditorRegistry::Get();

            registry.RegisterCustom<ECS::TransformComponent, TransformComponentEditor>("Transform", "Core", 0, false, false, false);

            registry.RegisterCustom<ECS::ScriptComponent, ScriptComponentEditor>("Script", "Scripting", 100);

            registry.RegisterCustom<ECS::LightComponent, LightComponentEditor>("Light", "Rendering", 200);

            registry.RegisterCustom<ECS::StaticMeshComponent, StaticMeshComponentEditor>("Static Mesh", "Rendering", 210);
            registry.RegisterCustom<ECS::TerrainComponent, TerrainComponentEditor>("Terrain", "Rendering", 215);
            registry.Register<ECS::WaterSurfaceComponent>("Water Surface", "Rendering", 216);

            registry.RegisterCustom<ECS::CLightProbe, LightProbeComponentEditor>("Light Probe", "Rendering", 220);

            registry.RegisterCustom<ECS::CLightProbeGroup, LightProbeGroupComponentEditor>(
                "Light Probe Group", "Rendering", 221);

            registry.RegisterCustom<ECS::DDGIVolumeComponent, DDGIVolumeComponentEditor>(
                "DDGI Volume", "Rendering", 222);

            registry.RegisterCustom<ECS::SurfelGIComponent, SurfelGIComponentEditor>(
                "Surfel GI", "Rendering", 223);

            registry.RegisterCustom<ECS::EnvironmentComponent, EnvironmentComponentEditor>("Environment", "Rendering", 225);
            registry.Register<ECS::WindGlobalComponent>("Wind Global", "Rendering", 226);
            registry.RegisterCustom<ECS::LocalVolumetricCloudComponent, LocalVolumetricCloudComponentEditor>(
                "Local Volumetric Cloud", "Rendering", 227);

            registry.RegisterCustom<ECS::CCamera, CameraComponentEditor>("Camera", "Rendering", 230);

            registry.RegisterCustom<ECS::PostprocessVolumeComponent, PostprocessVolumeComponentEditor>(
                "Postprocess Volume", "Rendering", 235);

            registry.RegisterCustom<ECS::SpriteRendererComponent, SpriteRendererComponentEditor>("Sprite Renderer", "Rendering", 240);

            registry.RegisterCustom<ECS::AnimatorComponent, AnimatorComponentEditor>("Animator", "Animation", 245);

            registry.RegisterCustom<ECS::CSkeletonMesh, StaticMeshComponentEditor>("Skeleton Mesh", "Rendering", 250);

            registry.RegisterCustom<ECS::CRigidBody, MultiComponentEditor>("Rigid Body", "Physics", 300);

            registry.RegisterCustom<ECS::CCollider, MultiComponentEditor>("Collider", "Physics", 310);
            registry.RegisterCustom<ECS::CCharacterController3D, MultiComponentEditor>("Character Controller 3D", "Physics", 315);
            registry.RegisterCustom<ECS::RigidBody2DComponent, RigidBody2DComponentEditor>("Rigid Body 2D", "Physics", 320);
            registry.RegisterCustom<ECS::Collider2DComponent, Collider2DComponentEditor>("Collider 2D", "Physics", 330);

            registry.Register<ECS::LocalFogVolumeComponent>("Local Fog Volume", "Rendering", 236);
            registry.RegisterCustom<ECS::VfxComponent, VfxComponentEditor>("VFX", "Rendering", 237);

            registry.Register<ECS::CVXGI>("VXGI", "Rendering", 260);

            registry.Register<ECS::AudioSourceComponent>("Audio Source", "Audio", 400);

            registry.Register<ECS::AudioListenerComponent>("Audio Listener", "Audio", 410);

            registry.RegisterCustom<ECS::TagComponent, TagComponentEditor>("Tag", "Core", 10, false, false, false);

            registry.RegisterCustom<ECS::PersistentIdComponent, PersistentIdComponentEditor>("Persistent ID", "Core", 20, false, false, false);

            registry.Register<ECS::CHierarchy>("Hierarchy", "Core", 30, false, false, false);
        }
    }// namespace Editor
}// namespace Ailu
