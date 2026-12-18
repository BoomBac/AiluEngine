#pragma once
#ifndef __MATERIAL_H__
#define __MATERIAL_H__
#include "Render/BufferDataTypes.h"
#include "PipelineState.h"
#include "Assets/AssetHandle.h"
#include "Assets/AssetResidency.h"
#include "Assets/AssetRegistryLifetime.h"
#include "Framework/Common/Assert.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Delegate.h"
#include "Objects/Object.h"
#include "Render/CoreType.h"
#include "Framework/Common/CpuPayload.h"
#include "Framework/Math/Guid.h"
#include "Render/SamplerTypes.h"
#include "RenderConstants.h"
#include "MaterialDrawState.h"
#include "DrawSubmission.h"
#include "RenderingStates.h"
#include <atomic>
#include <map>
#include <set>
#include <limits>
#include <tuple>
#include <unordered_set>
#include "generated/Material.gen.h"

namespace Ailu
{
    class AssetSystem;
}

namespace Ailu::Render
{
    class FrameAllocator;
    class Texture;
    struct RTHandle;
    class GPUBuffer;
    struct ShaderGlobalResourceSnapshot;
    class VertexBuffer;
    struct FrameUploadAllocation;

    enum class ETextureUsage : u8
    {
        kAlbedo = 0,
        kNormal,
        kEmission,
        kRoughness,
        kMetallic,
        kSpecular,
        kAnisotropy,
        kNone
    };

    AENUM()
    enum class EMaterialID
    {
        kStandard,
        kSubsurface,
        kChecker
    };

    AENUM()
    enum class ESurfaceType
    {
        kOpaque,
        kTransparent,
        kAlphaTest
    };

    // Standard Lit 是 shader/property 约定，而不是独立的 Material C++ 类型。
    // 该结构集中描述标准 Lit 材质的属性命名与 sampler mask 位约定。
    struct StandardMaterialProperty
    {
        struct Info
        {
            String _group_name;
            String _tex_name;
            String _value_name;
            u16 _mask_flag;
            String _uv_name;
        };
        inline static const Info kAlbedo{"Albedo", "_AlbedoTex", "_AlbedoValue", 1, "_AlbedoTexUV"};
        inline static const Info kNormal{"Normal", "_NormalTex", "_NormalValue", 2, "_NormalTexUV"};
        inline static const Info kEmission{"Emission", "_EmissionTex", "_EmissionValue", 4, "_EmissionTexUV"};
        inline static const Info kRoughness{"Roughness", "_RoughnessTex", "_RoughnessValue", 8, "_RoughnessTexUV"};
        inline static const Info kMetallic{"Metallic", "_MetallicTex", "_MetallicValue", 64, "_MetallicTexUV"};
        inline static const Info kSpecular{"Specular", "_SpecularTex", "_SpecularValue", 16, "_SpecularTexUV"};
        inline static const Info kAnisotropy{"Anisotropy", "_AnisotropyTex", "_Anisotropy", 32, "_AnisotropyTexUV"};
        static const Info &GetInfoByUsage(ETextureUsage usage)
        {
            switch (usage)
            {
                case ETextureUsage::kAlbedo:
                    return kAlbedo;
                case ETextureUsage::kNormal:
                    return kNormal;
                case ETextureUsage::kEmission:
                    return kEmission;
                case ETextureUsage::kRoughness:
                    return kRoughness;
                case ETextureUsage::kMetallic:
                    return kMetallic;
                case ETextureUsage::kSpecular:
                    return kSpecular;
                case ETextureUsage::kAnisotropy:
                    return kAnisotropy;
                default:
                    break;
            }
            return kAlbedo;
        }
    };

    ACLASS()
    class AILU_API Material : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()
        friend class ::Ailu::AssetSystem;
        struct PassVariantInfo
        {
            struct MotionVariant
            {
                ShaderVariantHash _active_hash = 0u;
                ShaderVariantHash _hash = 0u;
                bool _valid = false;
            };
            String _pass_name;
            ShaderVariantHash _variant_hash;
            std::set<String> _keywords;
            // Recreated with pass metadata; rigid and CPU-deformed draws may share this material.
            mutable Array<MotionVariant, 2u> _motion_variants{};
        };

    public:
        struct DrawSubmissionStateIds
        {
            GraphicsPipelineStateId _pipeline_state_id = 0u;
            MaterialStateId _material_state_id = 0u;
            bool _cache_hit = false;
        };

        struct PropertyBlock
        {
            u8* _data = nullptr;
            u32 _size = 0u;
            AILU_API ~PropertyBlock();
        };
        struct PropertyBlockView
        {
            u8 *_data = nullptr;
            u32 _size = 0u;
            GpuResource *_upload_buffer = nullptr;// 帧上传缓冲区，用于烘焙进binding snapshot并做资源追踪
            u64 _gpu_handle = 0u;                  // GPU虚拟地址
            FrameUploadAllocation _upload;
            Ref<GpuResource> _upload_owner;        // Standalone uploads are retained by the command owner sidecar.
        };
        struct AssetSnapshot
        {
            Ref<Shader> _shader;
            Map<ShaderPropertyId, Ref<Texture>> _textures;
            u64 _shader_revision = 0u;
            Map<ShaderPropertyId, u64> _texture_revisions;
        };
        inline static std::weak_ptr<Material> s_standard_defered_lit;
        inline static std::weak_ptr<Material> s_standard_forward_lit;
        inline static std::weak_ptr<Material> s_checker;

        Material() = default;
        Material(Shader *shader, String name);
        Material(const Material &other);
        Material &operator=(const Material &other);
        Material &operator=(Material &&other) noexcept;
        Material(Material &&other);

        ~Material();
        // 创建不关联资产的运行时材质实例。
        Ref<Material> CreateInstance() const;
        // Owning-thread persistent parameters; referenced assets and shared frame/upload backing are separate domains.
        CpuPayloadUsage GetCpuPayloadUsage() const override;
        // 创建一个使用标准 Lit shader 的 Material，等价于旧的 StandardMaterial("name")
        static Ref<Material> CreateStandard(String name);
        bool IsStandardLit() const;
        void ChangeShader(Shader *shader);
        void SetActiveShader(Shader *shader);
        void SetFloat(const String &name, const float &f);
        void SetFloat(ShaderPropertyId property_id, const float &f);
        void SetInt(const String &name, i32 value);
        void SetInt(ShaderPropertyId property_id, i32 value);
        void SetVector(const String &name, const Vector4f &vector);
        void SetVector(ShaderPropertyId property_id, const Vector4f &vector);
        void SetVector(const String &name, const Vector4Int &vector);
        void SetVector(ShaderPropertyId property_id, const Vector4Int &vector);
        void SetMatrix(const String &name, const Matrix4x4f &matrix);
        void SetMatrix(ShaderPropertyId property_id, const Matrix4x4f &matrix);
        void SetBuffer(const String& name,GPUBuffer* buffer);
        void SetBuffer(ShaderPropertyId property_id, GPUBuffer *buffer);
        void SetTextureSamplingSettings(ShaderPropertyId property_id, const TextureSamplingSettings &settings);
        TextureSamplingSettings GetTextureSamplingSettings(ShaderPropertyId property_id) const;
        SamplerDesc GetTextureSamplerDesc(ShaderPropertyId property_id) const;
        u32 GetTextureSamplerIndex(ShaderPropertyId property_id) const;
        Vector4f GetTextureUVTransform(ETextureUsage usage) const;
        void SetSamplerOverride(ShaderPropertyId property_id, const SamplerDesc &desc);
        void ClearSamplerOverride(ShaderPropertyId property_id);
        const Map<ShaderPropertyId, Ref<Texture>> &BoundTextures() const { return _bind_textures_by_id; }
        const Map<ShaderPropertyId, GPUBuffer *> &BoundBuffers() const { return _bind_buffers_by_id; }
        float GetFloat(const String &name);
        float GetFloat(ShaderPropertyId property_id);
        Vector3f GetPathTracerSigmaA();
        void SetCullMode(ECullMode mode);
        [[nodiscard]] ECullMode GetCullMode() const;
        [[nodiscard]] ShaderVariantHash ActiveVariantHash(u16 pass_index) const;
        [[nodiscard]] std::set<String> ActiveKeywords(u16 pass_index) const;
        [[nodiscard]] u16 RenderQueue() const { return _render_queue; };
        void RenderQueue(u16 new_queue) { _render_queue = new_queue; };
        u32 GetUint(const String &name);
        u32 GetUint(ShaderPropertyId property_id);
        Vector4f GetVector(const String &name);
        Vector4f GetVector(ShaderPropertyId property_id);
        void RemoveTexture(const String &name);
        virtual void SetTexture(const String &name, Texture *texture);
        virtual void SetTexture(ShaderPropertyId property_id, Texture *texture);
        virtual void SetTexture(const String &name, const String &texture_path);
        virtual void SetTexture(const String &name, RTHandle texture);
        //标准材质纹理绑定，自动维护 _SamplerMask
        void SetTexture(ETextureUsage usage, Texture *tex);
        //开启一个关键字并关闭同组的其他关键字
        void EnableKeyword(const String &keyword);
        void DisableKeyword(const String &keyword);
        // CommandBuffer 预解析好的 command 级绑定：property -> slot 只解析一次，
        // CaptureDrawState 直接按 slot 合并，不再重复做 layout 查找。
        struct ResolvedCommandBinding
        {
            ShaderPropertyId _property_id = kInvalidShaderPropertyId;
            CommandResourceBinding _binding;
            i16 _bind_slot = -1;
            i32 _layout_type = 0;
            bool _is_cbuffer = false;
            bool _has_gpu_handle = false;
            bool _is_ok = false;
        };
        MaterialDrawState CaptureDrawState(u16 pass_index, u32 frame_slot, u64 frame_count, FrameAllocator &allocator,
                                           const ShaderGlobalResourceSnapshot &global_resources,
                                           const Vector<ResolvedCommandBinding> *command_resources = nullptr,
                                           CommandRenderingStatesData *statistics = nullptr,
                                           u32 variant_override_hash = UINT32_MAX, u64 slot_epoch = 0u, bool persistent_upload = false,
                                           const ResolvedCommandBinding *direct_per_obj_override = nullptr);
        [[nodiscard]] Shader *GetShader() const { return _p_shader; };
        [[nodiscard]] Shader *GetActiveShader() const { return _p_active_shader; };
        static ShaderPropertyId SurfacePropertyId();
        DECLARE_EVENT_ROUTER(on_property_changed, ShaderPropertyId);
        bool IsReadyForDraw(u16 pass_index = 0) const;
        [[nodiscard]] const Guid &ShaderGuid() const { return _shader_guid; }
        void SetShaderGuid(const Guid &guid)
        {
            if (_shader_guid != guid)
                ValidateAssetBinding(guid);
            _shader_guid = guid;
            UpdateShaderHandle();
        }
        void SetTextureGuid(const String &name, const Guid &guid);
        [[nodiscard]] AssetSnapshot CaptureAssetSnapshots() const;
        // Local edits and the registry publication epoch invalidate resolved asset bindings.
        [[nodiscard]] u32 AssetReferenceVersion() const
        {
            return _asset_reference_version.load(std::memory_order_relaxed) +
                   static_cast<u32>(_asset_registry_lifetime ? _asset_registry_lifetime->PublicationEpoch() : 0u);
        }
        // Draw 热路径入口：只在资产版本变化时才真正解析资产引用。
        void RefreshAssetReferences()
        {
            const u32 version = _asset_reference_version.load(std::memory_order_relaxed);
            const u64 epoch = _asset_registry_lifetime ? _asset_registry_lifetime->PublicationEpoch() : 0u;
            if (version == _resolved_asset_reference_version && epoch == _resolved_publication_epoch)
            {
                return;
            }
            RefreshAssetReferencesImpl(version, epoch);
        }
        [[nodiscard]] const Guid &TextureGuid(const String &name) const
        {
            auto iter = _texture_guids.find(name);
            return iter != _texture_guids.end() ? iter->second : Guid::EmptyGuid();
        }
        [[nodiscard]] const Map<String, Guid> &TextureGuids() const { return _texture_guids; }
        List<std::tuple<String, float>> GetAllFloatValue() const;
        List<std::tuple<String, Vector4f>> GetAllVectorValue() const;
        List<std::tuple<String, Vector4Int>> GetAllIntVectorValue() const;
        List<std::tuple<String, u32>> GetAllUintValue() const;
        Vector<ShaderPropertyInfo *> &GetShaderProperty() { return _prop_views; };
        const Vector<ShaderPropertyInfo *> &GetShaderProperty() const { return _prop_views; }
        ShaderPropertyInfo *GetShaderProperty(const String &name);
        ShaderPropertyInfo *GetShaderProperty(ShaderPropertyId property_id);
        //根据材质存储的关键字和传入shader的关键字，为每个Pass构建合法的关键字序列
        void ConstructKeywords(Shader *shader);
        /// 构造 drawcmd时调用，将当前状态推入队列,返回材质cbuf的绑定槽
        PropertyBlock* GetPropertyBlock(u16 block_index)
        {
            AL_ASSERT(block_index < _property_blocks.size());
            return &_property_blocks[block_index];
        }
        PropertyBlockView GetPropertyBlockForFrame(u16 pass_index, u32 frame_slot, u64 frame_count, FrameAllocator &allocator,
                                                   bool upload_to_gpu, CommandRenderingStatesData *statistics = nullptr,
                                                   u32 variant_override_hash = UINT32_MAX, u64 slot_epoch = 0u, bool persistent_upload = false);
        u32 PropertyVersion() const { return _property_data_version + _resource_binding_version; }
        u32 DrawStateVersion() const { return _draw_state_version; }
        DrawSubmissionStateIds GetDrawSubmissionStateIds(const DrawPipelineStateKey &pipeline_key,
                                                         const MaterialStateKey &material_key) const;
        ShaderVariantHash GetMotionVectorVariantHash(u16 pass_index, const VertexBuffer *vertex_buffer) const;
        ShaderVariantHash GetShadowVariantHash(u16 pass_index, bool point_shadow, bool force_alpha_test) const;
        std::set<String>& SavedKeyworkds() { return _all_keywords; }
        const std::set<String> &SavedKeyworkds() const { return _all_keywords; }
        virtual void Construct(bool first_time);
        ESurfaceType SurfaceType() const;
        void SurfaceType(ESurfaceType value);
        EMaterialID MaterialID() const;
        void MaterialID(EMaterialID value);
        const Texture *MainTex(ETextureUsage usage) const;
        const ShaderPropertyInfo *MainProperty(ETextureUsage usage) const;
        bool IsTextureUsed(ETextureUsage usage) const;
    protected:

    private:
        struct DrawSubmissionCacheEntry
        {
            DrawPipelineStateKey _pipeline_key{};
            MaterialStateKey _material_key{};
            GraphicsPipelineStateId _pipeline_state_id = 0u;
            MaterialStateId _material_state_id = 0u;
        };
        struct ShadowVariantCacheEntry
        {
            ObjectId _shader_id = 0u;
            u32 _draw_state_version = 0u;
            ShaderVariantHash _active_variant_hash = 0u;
            ShaderVariantHash _variant_hash = 0u;
            u16 _pass_index = 0u;
            bool _point_shadow = false;
            bool _force_alpha_test = false;
        };
        mutable Vector<DrawSubmissionCacheEntry> _draw_submission_cache;
        mutable Vector<ShadowVariantCacheEntry> _shadow_variant_cache;
        struct BindState
        {
            u16 _pass_index = 0;
            u16 _max_bind_slot = 0;
            i16 _cbuf_bind_slot = -1;
            bool _is_ready = false;
            ShaderVariantHash _variant_hash;
            Array<GpuResource*,32> _bind_res;
            Array<EBindResDescType,32u> _bind_res_type;
            Array<u16,32u> _bind_res_priority;
            // kConstBufferRaw 绑定（SetGlobalBuffer 直接给GPU地址）的附加信息，
            // 必须随绑定一起进snapshot，否则RHI层拿不到根CBV的GPU地址。
            Array<PipelineResource::AddiInfo,32u> _bind_addi_info;
        };
        struct ResolvedResourceBinding
        {
            ShaderPropertyId _property_id = kInvalidShaderPropertyId;
            u8 _bind_slot = 0u;
            EBindResDescType _resource_type = EBindResDescType::kUnknown;
        };
        struct BindingCacheEntry
        {
            u32 _resource_binding_version = 0u;
            u32 _layout_version = 0u;
            ShaderVariantHash _variant_hash = 0u;
            u64 _global_res_layout_version = 0u;
            u64 _global_res_binding_version = 0u;
            i16 _cbuf_bind_slot = -1;
            u64 _cached_raster_state_hash = 0u;
            u64 _cached_base_raster_hash = 0u;
            ObjectId _cached_raster_shader_id = kInvalidObjectId;
            ECullMode _cached_cull_mode = ECullMode::kBack;
            bool _valid = false;
            Vector<ResolvedResourceBinding> _global_res_bindings;
            // 该 state 只含材质/全局绑定，不含 command 级覆盖，命中后按副本合并本 draw 的 command_resources。
            BindState _state;
        };
        struct FramePropertyBlockCache
        {
            u32 _variant_hash = UINT32_MAX;
            u32 _layout_version = 0u;
            u32 _property_data_version = 0u;
            u64 _sampler_revision = 0u;
            // Sample indices only change with texture sampler state or material sampler settings; keep them
            // across frame-slot rebuilds instead of re-resolving the descriptor-manager cache every frame.
            u64 _sampler_indices_revision = static_cast<u64>(-1);
            u32 _sampler_indices_property_version = 0u;
            Array<u32, 6> _sampler_indices{};
            u32 _view_bias_mask = 0u;
            u64 _frame_count = static_cast<u64>(-1);
            u64 _slot_epoch = 0u;
            PropertyBlockView _block;
        };
        struct CachedPropertyValue
        {
            Vector<u8> _data;
        };
        // 每个 pass 一份 binding 缓存（同一 pass 同时只有一个 active variant）。
        mutable Vector<BindingCacheEntry> _binding_cache;
        Array<Vector<FramePropertyBlockCache>, RenderConstants::kFrameCount + 1u> _frame_property_block_cache;
        // 把已解析的绑定写入 state：优先级数字越小越优先（Global < Cmd < Local）。
        static void ApplyResolvedResource(BindState &state, const ResolvedResourceBinding &binding,
                                          GpuResource *resource, u16 priority);
        // 只用缓存的 property -> slot 映射刷新全局资源指针，不重新做 layout 查找。
        static void ApplyGlobalBindings(BindingCacheEntry &cache, const ShaderGlobalResourceSnapshot &global_resources);
    private:
        Material(Shader *shader, String name, bool acquire_residency);
        void ValidateAssetBinding(const Guid &guid, const Object *exact = nullptr) const;
        void UpdateShaderHandle(bool acquire_residency = true);
        void UpdateTextureHandle(ShaderPropertyId property_id, const Guid &guid, bool mark_changed = true);
        void UpdateBindTexture(u16 pass_index, ShaderVariantHash new_hash);
        void ResolveStandardMaterialLayout();
        void MarkTextureUsed(std::initializer_list<ETextureUsage> usages, bool used);
        void SyncPropertyValue(ShaderPropertyId property_id);
        void RebuildShaderState(bool first_time);
        void RefreshAssetReferencesImpl(u32 version, u64 epoch);
        void CaptureRegistryLifetime();
        void MarkAssetReferencesDirty() { _asset_reference_version.fetch_add(1u, std::memory_order_relaxed); }
    protected:
        void MarkPropertyDataDirty() { ++_property_data_version; ++_draw_state_version; }
        void MarkResourceBindingsDirty() { ++_resource_binding_version; ++_draw_state_version; }
        void MarkPropertiesDirty()
        {
            MarkPropertyDataDirty();
            MarkResourceBindingsDirty();
        }
    private:
        void ResetMaterialCaches();

    protected:
        inline static u32 s_total_material_num = 0u;
        inline const static String kCullModeKey = "_cull";
        inline const static String kSurfaceKey = "_surface";
        u16 _standard_pass_index = -1;
        u16 _render_queue = 2000;
        Vector<u16> _mat_cbuf_per_pass_size;
        // Retain the exact bound versions until material references have been removed.
        Ref<Shader> _shader_ref;
        Ref<Shader> _active_shader_ref;
        Shader *_p_shader = nullptr;
        Shader *_p_active_shader = nullptr;
        Guid _shader_guid = Guid::EmptyGuid();
        AssetHandle<Shader> _shader_handle;
        AssetResidencyPin _shader_pin;
        Guid _shader_pin_guid = Guid::EmptyGuid();
        Map<String, Guid> _texture_guids;
        Map<ShaderPropertyId, AssetHandle<Texture>> _texture_handles_by_id;
        Map<ShaderPropertyId, AssetResidencyPin> _texture_pins;
        Map<ShaderPropertyId, Guid> _texture_pin_guids;
        //运行时每个pass的关键字信息
        Vector<PassVariantInfo> _pass_variants;
        //跟随材质持久化的关键字
        std::set<String> _all_keywords;
        Map<ShaderPropertyId, CachedPropertyValue> _property_values;
        Map<String, ShaderPropertyInfo> _properties;
        Vector<ShaderPropertyInfo *> _prop_views;
        Vector<PropertyBlock> _property_blocks;
        u32 _property_data_version = 1u;
        u32 _resource_binding_version = 1u;
        u32 _draw_state_version = 1u;
        Map<ShaderPropertyId, Ref<Texture>> _bind_textures_by_id{};
        Map<ShaderPropertyId, TextureSamplingSettings> _texture_sampling;
        Map<ShaderPropertyId, GPUBuffer *> _bind_buffers_by_id{};
        //非shader使用的变量
        Map<String, u32> _common_uint_property;
        Map<String, f32> _common_float_property;
        Map<String, Vector4f> _common_vector_property;
        ECullMode _cull_mode = ECullMode::kBack;
    private:
        struct CachedCommonUintProperty
        {
            ShaderPropertyId _property_id = kInvalidShaderPropertyId;
            u32 _value = 0u;
        };
        mutable Vector<CachedCommonUintProperty> _common_uint_cache;
        mutable bool _common_uint_cache_dirty = true;
        ESurfaceType _surface = ESurfaceType::kOpaque;
        EMaterialID _material_id = EMaterialID::kStandard;
        u16 _sampler_mask_offset = 0u;
        u16 _material_id_offset = 0u;
        u32 _sampler_mask = 0u;
        bool _is_standard_lit = false;
        bool _has_standard_texture_bindings = false;
        // 资产发布版本：AssetRegistry 监听线程写，draw/录制线程只读。
        std::atomic<u32> _asset_reference_version{0u};
        // 已经解析进 _shader_handle / _bind_textures_by_id 的资产版本。
        u32 _resolved_asset_reference_version = static_cast<u32>(-1);
        // The shared epoch token carries no payload ownership and remains safe after registry shutdown.
        Ref<const AssetRegistryLifetime> _asset_registry_lifetime;
        u64 _resolved_publication_epoch = std::numeric_limits<u64>::max();
    };
}// namespace Ailu

#endif// !MATERIAL_H__
