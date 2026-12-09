#include "Assets/AssetDocument.h"

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"

#include <Ext/rapidjson/inc/filereadstream.h>
#include <Ext/rapidjson/inc/reader.h>
#include <limits>
#include <stdexcept>

namespace Ailu
{
    void AnimationEventDocument::Deserialize(FArchive &ar)
    {
        const String kTime = "_time";
        const String kEventId = "_event_id";
        const String kKind = "_kind";
        SerializerWrapper<f32>::Deserialize(&_time, ar, &kTime);
        SerializerWrapper<u32>::Deserialize(&_event_id, ar, &kEventId);
        auto *structured = dynamic_cast<FStructedArchive *>(&ar);
        if (structured != nullptr && structured->IsLoading() && !structured->HasField(kKind))
            return;
        if (auto *json = dynamic_cast<JsonArchive *>(&ar))
        {
            json->BeginObject(kKind);
            const bool object = json->IsCurrentNodeObject();
            const bool empty_object = object && json->GetCurrentObjectKeys().empty();
            json->EndObject();
            if (empty_object)
            {
                // Old unreflected enums saved {} and loaded the default. Their original event kind is unrecoverable.
                _kind = EAnimationEventKind::kCosmetic;
                LOG_WARNING("Legacy animation event {} has an empty kind object; retaining Cosmetic because the original kind is unavailable", _event_id);
                return;
            }
            if (object)
                throw std::runtime_error("AnimationEventDocument._kind only accepts canonical names or the legacy empty object");
        }
        String kind;
        SerializerWrapper<String>::Deserialize(&kind, ar, &kKind);
        if (kind == "kCosmetic")
            _kind = EAnimationEventKind::kCosmetic;
        else if (kind == "kGameplay")
            _kind = EAnimationEventKind::kGameplay;
        else
            throw std::runtime_error("AnimationEventDocument._kind is not a recognized event kind");
    }

    namespace
    {
        bool ParseDependencyType(StringView name, EAssetDependencyType &type)
        {
            if (name == "kRuntime" || name == "kHard" || name == "kSoft" || name == "kEditorOnly")
                type = EAssetDependencyType::kRuntime;
            else if (name == "kBuild")
                type = EAssetDependencyType::kBuild;
            else if (name == "kBuildAndRuntime")
                type = EAssetDependencyType::kBuildAndRuntime;
            else
                return false;
            return true;
        }

        class AssetDocumentHeaderHandler final : public rapidjson::BaseReaderHandler<rapidjson::UTF8<>, AssetDocumentHeaderHandler>
        {
        public:
            explicit AssetDocumentHeaderHandler(AssetDocumentHeader &header) : _header(header) {}

            bool StartObject()
            {
                ++_object_depth;
                if (_object_depth == 2u && _key == "_header")
                    _in_header = true;
                else if (_in_dependencies && _array_depth == 1u && _object_depth == 3u)
                {
                    _in_dependency = true;
                    _dependency = {};
                }
                return true;
            }

            bool EndObject(rapidjson::SizeType = 0u)
            {
                if (_in_dependency && _object_depth == 3u)
                {
                    if (!_dependency._guid.IsEmpty())
                        _header._dependencies.emplace_back(std::move(_dependency));
                    _in_dependency = false;
                }
                if (_in_header && _object_depth == 2u)
                {
                    _finished = true;
                    return false;
                }
                --_object_depth;
                return true;
            }

            bool StartArray()
            {
                ++_array_depth;
                if (_in_header && !_in_dependency && _key == "_dependencies")
                    _in_dependencies = true;
                return true;
            }

            bool EndArray(rapidjson::SizeType = 0u)
            {
                if (_in_dependencies && _array_depth == 1u)
                    _in_dependencies = false;
                --_array_depth;
                return true;
            }

            bool Key(const char *key, rapidjson::SizeType length, bool)
            {
                _key.assign(key, length);
                return true;
            }

            bool String(const char *value, rapidjson::SizeType length, bool)
            {
                const Ailu::String text(value, length);
                if (_in_dependency)
                {
                    if (_key == "_guid")
                        _dependency._guid = Guid(text);
                    else if (_key == "_type")
                        ParseDependencyType(text, _dependency._type);
                }
                else if (_in_header)
                {
                    if (_key == "_guid")
                        _header._guid = text;
                    else if (_key == "_asset_type")
                        _header._asset_type = text;
                    else if (_key == "_asset_name")
                        _header._asset_name = text;
                }
                return true;
            }

            bool Uint(unsigned value) { return SetFormatVersion(value); }
            bool Uint64(uint64_t value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Int(int value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Int64(int64_t value) { return SetFormatVersion(static_cast<unsigned>(value)); }
            bool Double(double) { return true; }
            bool Bool(bool) { return true; }
            bool Null() { return true; }

            bool Finished() const { return _finished; }

        private:
            bool SetFormatVersion(unsigned value)
            {
                if (_in_header && !_in_dependency && _key == "_format_version")
                    _header._format_version = value;
                return true;
            }

            AssetDocumentHeader &_header;
            AssetDependency _dependency;
            Ailu::String _key;
            u32 _object_depth = 0u;
            u32 _array_depth = 0u;
            bool _in_header = false;
            bool _in_dependencies = false;
            bool _in_dependency = false;
            bool _finished = false;
        };
    }

    void AssetDependency::Deserialize(FArchive &archive)
    {
        const String guid_key = "_guid", type_key = "_type";
        SerializerWrapper<Guid>::Deserialize(&_guid, archive, &guid_key);
        auto *structured = dynamic_cast<FStructedArchive *>(&archive);
        if (structured != nullptr && !structured->HasField(type_key)) return;
        String name;
        SerializerWrapper<String>::Deserialize(&name, archive, &type_key);
        if (!ParseDependencyType(name, _type)) LOG_ERROR("Unknown asset dependency type: {}", name);
    }

    void SceneCameraComponentDocument::ApplyTo(ECS::CCamera &component) const
    {
        auto &camera = component._camera;
        if (!_type.empty())
            camera.Type(Render::CameraTypeFromString(_type));
        camera.Aspect(_aspect);
        camera.Far(_far_clip);
        camera.Near(_near_clip);
        camera.FovH(_fov_h);
        camera.PhysicalSettings(_physical_camera_settings);
        camera.Size(_size);
        camera.SetLocalViewAxes(_local_forward, _local_up);
        camera.ProjectionOffset(_projection_offset);
        camera.ReverseProjectionX(_reverse_projection_x);
        camera.LockAspect(_lock_aspect);
        camera.RenderScale(_render_scale);
        camera.UpsamplingFilter(static_cast<Render::EUpsamplingFilter>(_upsampling_filter));
        camera.SetAutoTextureMipBiasEnabled(_auto_texture_mip_bias);
        camera.MarkDirty();
        camera.RecalculateMatrix(true);
    }

    void ScenePostprocessVolumeComponentDocument::ApplyTo(ECS::PostprocessVolumeComponent &component) const
    {
        component._is_global = _is_global;
        component._priority = _priority;
        component._blend_weight = _blend_weight;
        component._blend_distance = _blend_distance;
        component._settings = _settings;
    }

    void SceneSkeletonMeshComponentDocument::ApplyTo(ECS::CSkeletonMesh &component, AssetSystem *resources) const
    {
        component._mesh_guid = _mesh_guid.empty() ? Guid::EmptyGuid() : Guid(_mesh_guid);
        component._p_mesh.reset();
        if (resources && !component._mesh_guid.IsEmpty())
        {
            resources->LoadSnapshot<Render::SkeletonMesh>(component._mesh_guid);
            component._p_mesh = resources->GetHandle<Render::SkeletonMesh>(component._mesh_guid).ResolveMutableSnapshot();
        }
        component._transformed_aabbs.resize(component._p_mesh ? component._p_mesh->SubmeshCount() + 1u : 0u);
        component._material_guids.clear();
        component._material_guids.reserve(_material_guids.size());
        component._p_mats.clear();
        component._p_mats.reserve(_material_guids.size());
        for (size_t slot = 0; slot < _material_guids.size(); ++slot)
        {
            const String &value = _material_guids[slot];
            const Guid guid = value.empty() ? Guid::EmptyGuid() : Guid(value);
            component._material_guids.emplace_back(guid);
            Ref<Render::Material> material;
            if (resources && !guid.IsEmpty())
            {
                resources->LoadSnapshot<Render::Material>(guid);
                material = resources->GetHandle<Render::Material>(guid).ResolveMutableSnapshot();
            }
            if (!material && resources && component._p_mesh && slot <= std::numeric_limits<u16>::max())
            {
                const auto &imported = component._p_mesh->GetCacheMaterials();
                const auto source = std::find_if(imported.begin(), imported.end(), [slot](const auto &entry) { return entry._slot == slot; });
                if (source != imported.end())
                {
                    const Guid child_guid(std::format("{}:EmbeddedMaterial:{}", component._mesh_guid.ToString(), Render::GetImportedMaterialLocalId(*source)));
                    material = resources->GetHandle<Render::Material>(child_guid).ResolveMutableSnapshot();
                }
            }
            if (!material && resources)
                LOG_WARNING("Load material slot {} failed for mesh {}", slot, component._p_mesh ? component._p_mesh->Name() : String("null"));
            component._p_mats.emplace_back(std::move(material));
        }
    }

    bool LoadAssetDocumentHeader(const WString &sys_path, AssetDocumentHeader &header)
    {
        FILE *file = nullptr;
        if (_wfopen_s(&file, sys_path.c_str(), L"rb") != 0 || file == nullptr)
        {
            LOG_ERROR(L"Load asset document header failed: cannot open file {}", sys_path);
            return false;
        }

        char *buffer = AL_ALLOC_TAG(EMemoryTag::kTemporary, char, 65536);
        rapidjson::FileReadStream stream(file, buffer, 65536);
        AssetDocumentHeader parsed_header;
        AssetDocumentHeaderHandler handler(parsed_header);
        rapidjson::Reader reader;
        reader.Parse(stream, handler);
        fclose(file);
        AL_FREE(buffer);

        if (!handler.Finished() || parsed_header._guid.empty() || parsed_header._asset_type.empty())
            return false;
        if (parsed_header._format_version != kSerializedAssetDocumentVersion)
        {
            LOG_ERROR(L"Unsupported asset document version {} in {}", parsed_header._format_version, sys_path);
            return false;
        }
        header = std::move(parsed_header);
        return true;
    }
}
