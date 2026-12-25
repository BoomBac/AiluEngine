#ifndef __RENDER_ENVIRONMENT_H__
#define __RENDER_ENVIRONMENT_H__

#include "Assets/AssetRef.h"
#include "Framework/Common/NonCopyable.h"
#include "Render/CoreType.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include "Render/SphericalHarmonicsProjector.h"
#include "Scene/CloudCoveragePaint.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Core/Containers/Map.h"
#include "Scene/WindField.h"

namespace Ailu::SceneManagement
{
    class Scene;
    struct SceneLifetimeReference;
}

namespace Ailu::Render
{
    struct RenderPassContext;
    class CubeMapGenPass;
    class Material;
    class Texture;
    class Texture2D;
    class RenderTexture;
    class ComputeShader;

    using Math::Vector2Int;
    using Math::Vector3f;

    // Source masks must be linear CPU-readable RGBA8; a null/invalid source is clear.
    AILU_API bool CanUseCloudCoverageBase(const Texture2D *base);
    AILU_API Ref<Texture2D> BakeCloudCoverage(const Texture2D *base, const String &paint,
                                             ECS::CloudCoveragePaint::SourceRemap remap = {});
    // Fixed world-space RG=retain/add affine coefficients; neutral (255,0) without paint.
    AILU_API Ref<Texture2D> BakeCloudCoveragePaint(const String &paint);

    class AILU_API EnvironmentSystem : public NonCopyable
    {
    public:
        EnvironmentSystem();
        ~EnvironmentSystem();

        void Update(const SceneManagement::Scene &scene, u64 frame_index);
        void RecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data);

        const EnvironmentRuntimeData &Runtime() const { return _runtime; }

    private:
        Ref<Texture> ResolveTexture(const Guid &guid, u64 &revision);
        void SetFallbackRuntime();
        void UpdateCloudCoverage(const ECS::EnvironmentComponent &component, const String &authored_paint);
        void UpdateLocalVolumetricCloud(const SceneManagement::Scene &scene);
        void UpdateCloudStructure(const ECS::EnvironmentComponent &component);
        void UpdateAerosolWeather(const ECS::EnvironmentComponent &component);
        void BindDiffuseSH();
        bool HasProceduralSettingsChanged(const ECS::ProceduralSkySettings &settings) const;

        EnvironmentRuntimeData _runtime;
        Ref<Texture> _source_ref;
        AssetRef<Texture3D> _hero_density_ref;
        Guid _hero_requested_guid = Guid::EmptyGuid();
        struct HeroWindEntry
        {
            Weak<SceneManagement::SceneLifetimeReference> _scene;
            Guid _entity = Guid::EmptyGuid();
            CloudWindFollowState _follow;
        };
        HashMap<ObjectId, HeroWindEntry> _hero_wind;
        // Prevent a ready map from one Environment being shown in another while its upload is pending.
        ObjectId _coverage_scene = 0u;
        Guid _coverage_entity = Guid::EmptyGuid();
        Guid _aerosol_weather_guid = Guid::EmptyGuid();
        Ref<Texture2D> _aerosol_weather_source;
        u64 _aerosol_weather_revision = 0u;
        bool _aerosol_weather_nonzero = false;
        Ref<Texture2D> _coverage_source;
        Ref<Texture2D> _coverage_baked;
        Ref<Texture2D> _coverage_paint_baked;
        Ref<Texture2D> _structure_source;
        Vector<u8> _structure_atlas_bytes;
        Guid _structure_guid = Guid::EmptyGuid();
        u64 _structure_revision = 0u;
        std::array<String, ECS::EnvironmentCloudSettings::kMaxRegions> _structure_curve_keys;
        std::array<Vector<u8>, ECS::EnvironmentCloudSettings::kMaxRegions> _structure_curve_bytes;
        Ref<Texture3D> _structure_pending;
        u32 _structure_pending_mask = 0u;
        u32 _structure_pending_slices = 1u;
        Guid _coverage_source_guid = Guid::EmptyGuid();
        u64 _coverage_source_revision = 0;
        ECS::CloudCoveragePaint::SourceRemap _coverage_remap;
        String _coverage_paint;
        bool _coverage_advected = false;
        Ref<RenderTexture> _fallback_cubemap;
        Ref<CubeMapGenPass> _cube_map_pass;
        SphericalHarmonicsProjector _diffuse_projector;
        Ref<Material> _procedural_material;
        Ref<Material> _debug_material;
        AssetRef<ComputeShader> _lut_generator;
        ComputeShaderKernelId _transmittance_lut_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _mult_scatter_lut_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _sky_lut_kernel = kInvalidComputeShaderKernelId;
        Ref<RenderTexture> _transmittance_lut;
        Ref<RenderTexture> _mult_scatter_lut;
        Ref<RenderTexture> _sky_view_lut;
        Vector2Int _sky_lut_size = Vector2Int(192, 192);
        Vector2Int _transmittance_lut_size = Vector2Int(256, 64);
        Vector2Int _mult_scatter_lut_size = Vector2Int(32, 32);
        ECS::EEnvironmentSource _source = ECS::EEnvironmentSource::kProceduralSky;
        ECS::ProceduralSkySettings _procedural_sky;
        Vector3f _mainlight_direction = Vector3f::kZero;
        // 上一次真正重烘环境 cubemap 时使用的主光方向。ProceduralSky 的 cubemap 会把太阳烘进去，
        // 但每帧重烘一遍 cubemap + radiance + prefilter + SH 会造成巨大的逐帧 GPU 尖峰，
        // 所以只在主光转过一定角度后才标记重烘；SkyViewLUT 仍然每次变化都更新，太阳位置保持精确。
        Vector3f _baked_mainlight_direction = Vector3f::kZero;
        Vector3f _baked_mainlight_radiometric_color = Vector3f::kZero;
        Guid _texture_guid = Guid::EmptyGuid();
        u64 _source_revision = 0u;
        bool _resources_dirty = true;
        struct AtmosphereLutState;
        Scope<AtmosphereLutState> _atmosphere_luts;
        bool _sky_lut_dirty = true;
        bool _initialized = false;
        bool _has_environment = false;
        bool _has_mainlight = false;
    };
}

#endif // __RENDER_ENVIRONMENT_H__
