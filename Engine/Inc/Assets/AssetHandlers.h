#pragma once
#include "AssetCommon.h"

namespace Ailu
{
    class AILU_API TerrainAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context) final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API ScriptAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context) final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    // ============================================================
    // Asset Handlers
    // ============================================================

    class AILU_API SpriteAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API SpriteAtlasAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API ShaderAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API ComputeShaderAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API RayTracingShaderAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API TextureAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context) final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API MaterialAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API MeshAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context) final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API SkeletonAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API SkeletonMeshAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        Ref<AssetPreparedData> Prepare(const AssetPrepareContext &context) final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API SceneAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API PrefabAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API AnimationClipAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API AnimationControllerAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API BlendSpaceAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API InputActionAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API AudioClipAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API GraphAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API WidgetAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API VfxAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };

    class AILU_API StaticDiffuseProbeDataAssetHandler : public IAssetHandler
    {
        const Type *AssetType() const final;
        AssetLoadResult Load(const AssetLoadContext &context) final;
        AssetSaveResult Save(const AssetSaveContext &context) final;
    };
}
