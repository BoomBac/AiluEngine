#include "pch.h"
#include <Ext/rapidjson/inc/document.h>
#include <fstream>
#include <functional>
#include <optional>
#include "Framework/Parser/GltfParser.h"
#include "Animation/Clip.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/StringUtils.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"

#include <array>
#include <memory>
#include <numeric>
#include <set>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
#define CGLTF_IMPLEMENTATION
#include "Ext/cgltf/cgltf.h"
#undef CGLTF_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(pop)
#endif

using namespace Ailu::Render;

namespace Ailu
{
    namespace
    {
        constexpr f32 kBoundsPadding = 0.01f;

        using Mat4 = std::array<f32, 16>;

        struct AlDeleter
        {
            void operator()(u8 *ptr) const noexcept
            {
                if (ptr != nullptr)
                    AL_FREE(ptr);
            }
        };

        struct CgltfDataDeleter
        {
            void operator()(cgltf_data *data) const noexcept
            {
                if (data != nullptr)
                    cgltf_free(data);
            }
        };

        // Keep the source container buffer alive until after cgltf_free() because GLB buffers point into it.
        struct ParsedGltfAsset
        {
            std::unique_ptr<u8, AlDeleter> _file_buffer;
            u64 _file_size = 0u;
            std::unique_ptr<cgltf_data, CgltfDataDeleter> _data;
        };

        struct NodeInstance
        {
            const cgltf_node *_node = nullptr;
            const cgltf_mesh *_mesh = nullptr;
            String _name;
            Mat4 _world_matrix = {1.0f, 0.0f, 0.0f, 0.0f,
                                  0.0f, 1.0f, 0.0f, 0.0f,
                                  0.0f, 0.0f, 1.0f, 0.0f,
                                  0.0f, 0.0f, 0.0f, 1.0f};
            bool _has_skin = false;
        };

        struct GltfPrimitiveBuildData
        {
            HeapVector<Vector3f, EMemoryTag::kResource> _positions;
            HeapVector<Vector3f, EMemoryTag::kResource> _normals;
            HeapVector<Vector2f, EMemoryTag::kResource> _uv0;
            HeapVector<u32, EMemoryTag::kResource> _indices;
            Mesh::ImportedMaterialInfo _material;
            AABB _bounds{};
            bool _has_normals = false;
            bool _has_uv0 = false;
        };

        bool IsDataUri(StringView uri)
        {
            return StringUtils::BeginWith(StringUtils::ToLower(String(uri)), "data:");
        }

        bool IsPathWithinBase(const Path &base_dir, const Path &candidate)
        {
            const Path normalized_base = fs::absolute(base_dir).lexically_normal();
            const Path normalized_candidate = fs::absolute(candidate).lexically_normal();
            const Path relative_to_base = normalized_candidate.lexically_relative(normalized_base);
            if (relative_to_base.empty())
                return false;
            for (const auto &component : relative_to_base)
            {
                if (component == L"..")
                    return false;
            }
            return true;
        }

        bool TryResolveDependencyPath(const WString &gltf_sys_path, const String &uri, WString &out_path)
        {
            out_path.clear();
            Path relative_path;
            if (uri.empty() || !PathUtils::TryPathFromUtf8(StringView(uri.data(), uri.size()), relative_path) ||
                relative_path.has_root_name() || relative_path.has_root_directory() || relative_path.has_root_path())
            {
                return false;
            }

            const Path base_dir = fs::absolute(Path(gltf_sys_path).parent_path()).lexically_normal();
            const Path resolved = (base_dir / relative_path).lexically_normal();
            if (!IsPathWithinBase(base_dir, resolved))
                return false;

            out_path = PathUtils::FormatFilePath(resolved.wstring());
            return true;
        }

        cgltf_result CgltfReadExternalFile(
                const struct cgltf_memory_options * /*memory_options*/,
                const struct cgltf_file_options *file_options,
                const char *path_utf8,
                cgltf_size *size,
                void **data)
        {
            if (file_options == nullptr || file_options->user_data == nullptr || path_utf8 == nullptr || data == nullptr)
                return cgltf_result_invalid_options;

            const Path &base_dir = *static_cast<const Path *>(file_options->user_data);
            Path resolved_path;
            if (!PathUtils::TryPathFromUtf8(StringView(path_utf8), resolved_path) || !IsPathWithinBase(base_dir, resolved_path))
                return cgltf_result_file_not_found;

            auto [file_data, file_size] = FileManager::ReadFile(resolved_path);
            if (file_data == nullptr)
                return cgltf_result_file_not_found;

            if (size != nullptr && *size > 0u && file_size < *size)
            {
                AL_FREE(file_data);
                return cgltf_result_data_too_short;
            }

            if (size != nullptr)
                *size = static_cast<cgltf_size>(file_size);
            *data = file_data;
            return cgltf_result_success;
        }

        void CgltfReleaseExternalFile(
                const struct cgltf_memory_options * /*memory_options*/,
                const struct cgltf_file_options * /*file_options*/,
                void *data)
        {
            if (data != nullptr)
                AL_FREE(data);
        }

        bool ParseGltfAsset(const WString &sys_path, bool load_buffers, ParsedGltfAsset &out_asset)
        {
            auto [raw_data, raw_size] = FileManager::ReadFile(sys_path);
            if (raw_data == nullptr)
            {
                LOG_ERROR(L"Failed to read glTF/GLB file {}", sys_path);
                return false;
            }

            out_asset._file_buffer.reset(raw_data);
            out_asset._file_size = raw_size;

            const Path base_dir = fs::absolute(Path(sys_path).parent_path()).lexically_normal();
            cgltf_options options{};
            options.file.read = &CgltfReadExternalFile;
            options.file.release = &CgltfReleaseExternalFile;
            options.file.user_data = const_cast<Path *>(&base_dir);

            cgltf_data *parsed_data = nullptr;
            const cgltf_result parse_result = cgltf_parse(&options, out_asset._file_buffer.get(), out_asset._file_size, &parsed_data);
            out_asset._data.reset(parsed_data);
            if (parse_result != cgltf_result_success || out_asset._data == nullptr)
            {
                LOG_ERROR(L"Failed to parse glTF/GLB file {} (cgltf result {})", sys_path, static_cast<i32>(parse_result));
                return false;
            }

            if (!load_buffers)
                return true;

            for (cgltf_size index = 0u; index < out_asset._data->buffers_count; ++index)
            {
                const char *uri = out_asset._data->buffers[index].uri;
                if (uri == nullptr || uri[0] == '\0' || IsDataUri(uri))
                    continue;

                WString dependency_path;
                if (!TryResolveDependencyPath(sys_path, uri, dependency_path))
                {
                    LOG_ERROR("glTF buffer URI escapes the import directory or is not valid UTF-8: {}", uri);
                    return false;
                }
            }

            const String utf8_path = PathUtils::ToUtf8(Path(sys_path));
            const cgltf_result buffer_result = cgltf_load_buffers(&options, out_asset._data.get(), utf8_path.c_str());
            if (buffer_result != cgltf_result_success)
            {
                LOG_ERROR(L"Failed to load glTF/GLB buffers for {} (cgltf result {})", sys_path, static_cast<i32>(buffer_result));
                return false;
            }

            return true;
        }

        Vector3f TransformPoint(const Mat4 &matrix, const Vector3f &value)
        {
            return Vector3f{
                    matrix[0] * value.x + matrix[4] * value.y + matrix[8] * value.z + matrix[12],
                    matrix[1] * value.x + matrix[5] * value.y + matrix[9] * value.z + matrix[13],
                    matrix[2] * value.x + matrix[6] * value.y + matrix[10] * value.z + matrix[14]};
        }

        Vector3f TransformDirection(const Mat4 &matrix, const Vector3f &value)
        {
            return Vector3f{
                    matrix[0] * value.x + matrix[4] * value.y + matrix[8] * value.z,
                    matrix[1] * value.x + matrix[5] * value.y + matrix[9] * value.z,
                    matrix[2] * value.x + matrix[6] * value.y + matrix[10] * value.z};
        }

        Vector3f TransformNormal(const Mat4 &matrix, const Vector3f &value)
        {
            const f32 a00 = matrix[0];
            const f32 a01 = matrix[4];
            const f32 a02 = matrix[8];
            const f32 a10 = matrix[1];
            const f32 a11 = matrix[5];
            const f32 a12 = matrix[9];
            const f32 a20 = matrix[2];
            const f32 a21 = matrix[6];
            const f32 a22 = matrix[10];

            const f32 c00 = a11 * a22 - a12 * a21;
            const f32 c01 = a12 * a20 - a10 * a22;
            const f32 c02 = a10 * a21 - a11 * a20;
            const f32 c10 = a02 * a21 - a01 * a22;
            const f32 c11 = a00 * a22 - a02 * a20;
            const f32 c12 = a01 * a20 - a00 * a21;
            const f32 c20 = a01 * a12 - a02 * a11;
            const f32 c21 = a02 * a10 - a00 * a12;
            const f32 c22 = a00 * a11 - a01 * a10;

            const f32 determinant = a00 * c00 + a01 * c01 + a02 * c02;
            if (std::abs(determinant) <= Math::kFloatEpsilon)
                return Normalize(TransformDirection(matrix, value));

            const f32 inv_det = 1.0f / determinant;
            return Normalize(Vector3f{
                    (c00 * value.x + c01 * value.y + c02 * value.z) * inv_det,
                    (c10 * value.x + c11 * value.y + c12 * value.z) * inv_det,
                    (c20 * value.x + c21 * value.y + c22 * value.z) * inv_det});
        }

        Vector3f ToEnginePosition(const Vector3f &value)
        {
            return Vector3f{value.x, value.y, -value.z};
        }

        Vector3f ToEngineDirection(const Vector3f &value)
        {
            return Normalize(Vector3f{value.x, value.y, -value.z});
        }

        bool ValidateBufferView(const cgltf_buffer_view *view, cgltf_size required_size)
        {
            if (view == nullptr || view->buffer == nullptr || view->buffer->data == nullptr)
                return false;
            if (view->offset > view->buffer->size || view->size > view->buffer->size - view->offset)
                return false;
            return required_size <= view->size;
        }

        bool ValidateAccessorRange(const cgltf_accessor *accessor, bool allow_sparse)
        {
            if (accessor == nullptr || accessor->count == 0u)
                return false;
            if (accessor->is_sparse && !allow_sparse)
                return false;

            const cgltf_size element_size = cgltf_calc_size(accessor->type, accessor->component_type);
            if (element_size == 0u)
                return false;

            if (accessor->buffer_view != nullptr)
            {
                const cgltf_size stride = accessor->stride == 0u ? element_size : accessor->stride;
                const cgltf_size span = stride * (accessor->count - 1u);
                if (accessor->offset > accessor->buffer_view->size || span > accessor->buffer_view->size - accessor->offset)
                    return false;
                const cgltf_size required_size = accessor->offset + span + element_size;
                if (!ValidateBufferView(accessor->buffer_view, required_size))
                    return false;
            }
            else if (!accessor->is_sparse)
            {
                return false;
            }

            if (accessor->is_sparse)
            {
                const cgltf_accessor_sparse &sparse = accessor->sparse;
                const cgltf_size index_size = cgltf_component_size(sparse.indices_component_type);
                if (index_size == 0u)
                    return false;
                const cgltf_size indices_req = sparse.indices_byte_offset + index_size * sparse.count;
                const cgltf_size values_req = sparse.values_byte_offset + element_size * sparse.count;
                if (!ValidateBufferView(sparse.indices_buffer_view, indices_req) ||
                    !ValidateBufferView(sparse.values_buffer_view, values_req))
                {
                    return false;
                }
            }

            return true;
        }

        template<size_t ComponentNum>
        bool ReadFloatAccessor(const cgltf_accessor *accessor, cgltf_type expected_type, Vector<f32> &out_values)
        {
            if (accessor == nullptr || accessor->type != expected_type)
                return false;
            if (!ValidateAccessorRange(accessor, true))
            {
                LOG_ERROR("glTF accessor range is out of bounds or unreadable");
                return false;
            }

            const cgltf_size total_floats = accessor->count * ComponentNum;
            out_values.resize(total_floats);
            const cgltf_size unpacked = cgltf_accessor_unpack_floats(accessor, out_values.data(), total_floats);
            if (unpacked != total_floats)
            {
                out_values.clear();
                return false;
            }
            return true;
        }

        bool ReadIndexAccessor(const cgltf_accessor *accessor, HeapVector<u32, EMemoryTag::kResource> &out_indices)
        {
            if (accessor == nullptr || accessor->type != cgltf_type_scalar)
                return false;
            if (accessor->is_sparse)
            {
                LOG_WARNING("Sparse glTF index accessors are not supported yet");
                return false;
            }
            if (accessor->component_type != cgltf_component_type_r_8u &&
                accessor->component_type != cgltf_component_type_r_16u &&
                accessor->component_type != cgltf_component_type_r_32u)
            {
                LOG_WARNING("Unsupported glTF index component type {}", static_cast<u32>(accessor->component_type));
                return false;
            }
            if (!ValidateAccessorRange(accessor, false))
            {
                LOG_ERROR("glTF index accessor range is out of bounds");
                return false;
            }

            out_indices.resize(accessor->count);
            const cgltf_size unpacked = cgltf_accessor_unpack_indices(accessor, out_indices.data(), sizeof(u32), accessor->count);
            if (unpacked != accessor->count)
            {
                out_indices.clear();
                return false;
            }
            return true;
        }

        const cgltf_accessor *FindAttributeAccessor(const cgltf_primitive &primitive, cgltf_attribute_type type, cgltf_int index = 0)
        {
            for (cgltf_size attr_index = 0u; attr_index < primitive.attributes_count; ++attr_index)
            {
                const cgltf_attribute &attr = primitive.attributes[attr_index];
                if (attr.type == type && attr.index == index)
                    return attr.data;
            }
            return nullptr;
        }

        void CalculateNormals(
                const HeapVector<Vector3f, EMemoryTag::kResource> &positions,
                const Vector<HeapVector<u32, EMemoryTag::kResource>> &submesh_indices,
                HeapVector<Vector3f, EMemoryTag::kResource> &normals)
        {
            normals.assign(positions.size(), Vector3f::kZero);
            for (const auto &indices : submesh_indices)
            {
                for (size_t index = 0u; index + 2u < indices.size(); index += 3u)
                {
                    const u32 i0 = indices[index + 0u];
                    const u32 i1 = indices[index + 1u];
                    const u32 i2 = indices[index + 2u];
                    if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                        continue;

                    const Vector3f edge1 = positions[i1] - positions[i0];
                    const Vector3f edge2 = positions[i2] - positions[i0];
                    const Vector3f face_normal = Normalize(CrossProduct(edge1, edge2));
                    normals[i0] += face_normal;
                    normals[i1] += face_normal;
                    normals[i2] += face_normal;
                }
            }

            for (auto &normal : normals)
            {
                if (DotProduct(normal, normal) > Math::kFloatEpsilon)
                    normal = Normalize(normal);
                else
                    normal = Vector3f::kUp;
            }
        }

        String ResolveTexturePath(const cgltf_texture *texture, const WString &gltf_sys_path)
        {
            if (texture == nullptr || texture->image == nullptr)
                return {};

            const cgltf_image *image = texture->image;
            if (image->uri == nullptr || image->uri[0] == '\0')
            {
                if (image->buffer_view != nullptr)
                    LOG_WARNING("Embedded glTF image bufferViews are not exported as external texture assets yet");
                return {};
            }
            if (IsDataUri(image->uri))
            {
                LOG_WARNING("glTF data URI textures are not exported as external texture assets yet");
                return {};
            }

            WString resolved_path;
            if (!TryResolveDependencyPath(gltf_sys_path, image->uri, resolved_path))
            {
                LOG_ERROR("glTF external image URI escapes the import directory or is not valid UTF-8: {}", image->uri);
                return {};
            }
            return ToChar(resolved_path);
        }

        Mesh::ImportedMaterialInfo BuildMaterialInfo(
                const cgltf_primitive &primitive,
                u16 slot,
                const String &mesh_name,
                const WString &gltf_sys_path)
        {
            Mesh::ImportedMaterialInfo info(slot, std::format("{}_{}", mesh_name, slot));
            if (primitive.material == nullptr)
                return info;

            const cgltf_material *material = primitive.material;
            if (material->name != nullptr && material->name[0] != '\0')
                info._name = material->name;

            if (material->has_pbr_metallic_roughness)
            {
                const auto &pbr = material->pbr_metallic_roughness;
                info._diffuse = Color(
                        pbr.base_color_factor[0],
                        pbr.base_color_factor[1],
                        pbr.base_color_factor[2],
                        pbr.base_color_factor[3]);
                info._roughness = pbr.roughness_factor;
                info._textures[0] = ResolveTexturePath(pbr.base_color_texture.texture, gltf_sys_path);
            }
            info._textures[1] = ResolveTexturePath(material->normal_texture.texture, gltf_sys_path);
            return info;
        }

        void CollectNodeInstancesRecursive(const cgltf_node *node, Vector<NodeInstance> &out_instances)
        {
            if (node == nullptr)
                return;

            if (node->mesh != nullptr)
            {
                Mat4 world_matrix{};
                cgltf_node_transform_world(node, world_matrix.data());

                String name = node->name != nullptr ? node->name : "";
                if (name.empty() && node->mesh->name != nullptr)
                    name = node->mesh->name;

                out_instances.emplace_back(NodeInstance{node, node->mesh, std::move(name), world_matrix, node->skin != nullptr});
            }

            for (cgltf_size child_index = 0u; child_index < node->children_count; ++child_index)
                CollectNodeInstancesRecursive(node->children[child_index], out_instances);
        }
    }// namespace

    bool GltfParser::ReadJsonDocument(const WString &sys_path, String &out_json, String &error)
    {
        constexpr size_t kMaxJsonBytes = 16u * 1024u * 1024u;
        constexpr u64 kMaxGlbBytes = 64u * 1024u * 1024u;
        constexpr u32 kGlbMagic = 0x46546C67u;
        constexpr u32 kGlbChunkTypeJson = 0x4E4F534Au;
        const auto fail = [&](const char *message)
        {
            error = message;
            return false;
        };
        out_json.clear();
        error.clear();
        std::ifstream file(std::filesystem::path(sys_path), std::ios::binary | std::ios::ate);
        const auto length = file ? file.tellg() : std::streampos(-1);
        if (length <= 0)
            return fail("glTF JSON is missing or exceeds 16 MiB");
        const u64 file_size = static_cast<u64>(length);
        const auto read_u32 = [&](u32 &value)
        {
            std::array<u8, 4> bytes{};
            if (!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
                return false;
            value = static_cast<u32>(bytes[0]) | (static_cast<u32>(bytes[1]) << 8u) |
                    (static_cast<u32>(bytes[2]) << 16u) | (static_cast<u32>(bytes[3]) << 24u);
            return true;
        };
        file.seekg(0);
        u32 magic = 0u;
        if (!read_u32(magic))
            return fail("glTF JSON could not be read");
        if (magic != kGlbMagic)
        {
            if (file_size > kMaxJsonBytes)
                return fail("glTF JSON is missing or exceeds 16 MiB");
            out_json.resize(static_cast<size_t>(file_size), '\0');
            file.seekg(0);
            if (!file.read(out_json.data(), static_cast<std::streamsize>(out_json.size())))
                return fail("glTF JSON could not be read");
            if (out_json.find('\0') != String::npos)
                return fail("Invalid glTF JSON");
            return true;
        }
        if (file_size > kMaxGlbBytes)
            return fail("GLB exceeds 64 MiB");
        u32 version = 0u, total_length = 0u;
        if (!read_u32(version) || !read_u32(total_length))
            return fail("GLB header could not be read");
        if (version != 2u)
            return fail("Only glTF 2.0 is supported");
        if (static_cast<u64>(total_length) != file_size)
            return fail("GLB header length does not match the file size");
        u32 chunk_length = 0u, chunk_type = 0u;
        if (!read_u32(chunk_length) || !read_u32(chunk_type))
            return fail("GLB JSON chunk header is missing");
        if (file_size < 20u || chunk_type != kGlbChunkTypeJson || chunk_length == 0u ||
            chunk_length > kMaxJsonBytes || static_cast<u64>(chunk_length) > file_size - 20u)
            return fail("GLB JSON chunk is invalid or exceeds 16 MiB");
        out_json.resize(chunk_length, '\0');
        if (!file.read(out_json.data(), static_cast<std::streamsize>(out_json.size())))
            return fail("GLB JSON chunk could not be read");
        // GLB pads the JSON chunk with spaces; some exporters use NUL padding instead.
        while (!out_json.empty() && (out_json.back() == ' ' || out_json.back() == '\0'))
            out_json.pop_back();
        if (out_json.empty() || out_json.find('\0') != String::npos)
            return fail("GLB JSON chunk is invalid or exceeds 16 MiB");
        return true;
    }

    bool GltfParser::ValidateImportBudget(const WString &sys_path, String &error, String *out_json)
    {
        constexpr size_t kMaxNodes = 4096u, kMaxDepth = 64u, kMaxVisits = 4096u;
        constexpr size_t kMaxMeshes = 4096u, kMaxAccessors = 16384u, kMaxPrimitives = 16384u;
        // Counts every attribute and index element per primitive; match the 1M vertex / 333,333 triangle
        // mesh preparation ceiling (3 attribute streams plus at most 999,999 indices).
        constexpr u64 kMaxElements = 4000000u;
        const auto fail = [&](const char *message)
        {
            error = message;
            return false;
        };
        error.clear();
        String json;
        if (!ReadJsonDocument(sys_path, json, error))
            return false;
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag>(json.data(), json.size());
        if (document.HasParseError() || !document.IsObject())
            return fail("Invalid glTF JSON");
        const auto array = [&](const char *name, size_t limit) -> const rapidjson::Value *
        {
            if (!document.HasMember(name) || !document[name].IsArray() || document[name].Size() > limit)
                return nullptr;
            return &document[name];
        };
        const auto *nodes = array("nodes", kMaxNodes);
        const auto *meshes = array("meshes", kMaxMeshes);
        const auto *accessors = array("accessors", kMaxAccessors);
        if (!nodes || !meshes || !accessors || nodes->Empty() || meshes->Empty())
            return fail("glTF nodes, meshes or accessors exceed the import budget");
        const auto index_in = [](const rapidjson::Value &value, size_t count)
        {
            return value.IsInt() && value.GetInt() >= 0 && static_cast<size_t>(value.GetInt()) < count;
        };
        Vector<u64> counts;
        for (const auto &accessor : accessors->GetArray())
        {
            if (!accessor.IsObject() || !accessor.HasMember("count") || !accessor["count"].IsUint64())
                return fail("Invalid glTF accessor count");
            const u64 count = accessor["count"].GetUint64();
            if (!count || count > kMaxElements)
                return fail("glTF accessor element budget exceeded");
            counts.push_back(count);
        }
        Vector<u64> mesh_elements;
        Vector<size_t> mesh_primitives;
        size_t unique_primitives = 0u;
        for (const auto &mesh : meshes->GetArray())
        {
            if (!mesh.IsObject() || !mesh.HasMember("primitives") || !mesh["primitives"].IsArray())
                return fail("Invalid glTF mesh primitives");
            const auto &primitives = mesh["primitives"];
            if (primitives.Size() > kMaxPrimitives - unique_primitives)
                return fail("glTF primitive budget exceeded");
            unique_primitives += primitives.Size();
            u64 elements = 0u;
            for (const auto &primitive : primitives.GetArray())
            {
                if (!primitive.IsObject() || !primitive.HasMember("attributes") || !primitive["attributes"].IsObject() ||
                    !primitive["attributes"].HasMember("POSITION"))
                    return fail("Invalid glTF primitive attributes");
                const auto add = [&](const rapidjson::Value &index)
                {
                    if (!index_in(index, counts.size()))
                        return false;
                    const u64 count = counts[static_cast<size_t>(index.GetInt())];
                    if (count > kMaxElements - elements)
                        return false;
                    elements += count;
                    return true;
                };
                const auto &attributes = primitive["attributes"];
                for (const char *attribute : {"POSITION", "NORMAL", "TEXCOORD_0"})
                    if (attributes.HasMember(attribute) && !add(attributes[attribute]))
                        return fail("glTF vertex accessor index or budget is invalid");
                if (primitive.HasMember("indices") && !add(primitive["indices"]))
                    return fail("glTF index accessor index or budget is invalid");
            }
            mesh_elements.push_back(elements);
            mesh_primitives.push_back(primitives.Size());
        }
        struct Node
        {
            i32 _mesh = -1;
            Vector<i32> _children;
        };
        Vector<Node> graph(nodes->Size());
        Vector<bool> is_child(nodes->Size(), false);
        size_t edges = 0u;
        for (size_t index = 0u; index < nodes->Size(); ++index)
        {
            const auto &node = (*nodes)[static_cast<rapidjson::SizeType>(index)];
            if (!node.IsObject())
                return fail("Invalid glTF node");
            if (node.HasMember("mesh"))
            {
                if (!index_in(node["mesh"], meshes->Size()))
                    return fail("Invalid glTF node mesh index");
                graph[index]._mesh = node["mesh"].GetInt();
            }
            if (node.HasMember("children"))
            {
                if (!node["children"].IsArray() || node["children"].Size() > kMaxPrimitives - edges)
                    return fail("glTF node edge budget exceeded");
                edges += node["children"].Size();
                for (const auto &child : node["children"].GetArray())
                {
                    if (!index_in(child, nodes->Size()))
                        return fail("Invalid glTF child index");
                    graph[index]._children.push_back(child.GetInt());
                    is_child[static_cast<size_t>(child.GetInt())] = true;
                }
            }
        }
        // Reject cycles even in unused nodes. Expansion below separately bounds repeated shared nodes.
        Vector<u8> color(nodes->Size(), 0u);
        std::function<bool(size_t, size_t)> acyclic = [&](size_t index, size_t depth)
        {
            if (depth > kMaxDepth || color[index] == 1u)
                return false;
            if (color[index] == 2u)
                return true;
            color[index] = 1u;
            for (i32 child : graph[index]._children)
                if (!acyclic(static_cast<size_t>(child), depth + 1u))
                    return false;
            color[index] = 2u;
            return true;
        };
        for (size_t index = 0u; index < graph.size(); ++index)
            if (!acyclic(index, 1u))
                return fail("glTF node cycle or depth limit exceeded");
        Vector<i32> roots;
        if (document.HasMember("scenes"))
        {
            if (!document["scenes"].IsArray() || document["scenes"].Size() > kMaxNodes)
                return fail("Invalid glTF scenes");
            const auto &scenes = document["scenes"];
            if (!scenes.Empty())
            {
                size_t selected = 0u;
                if (document.HasMember("scene"))
                {
                    if (!index_in(document["scene"], scenes.Size()))
                        return fail("Invalid glTF default scene");
                    selected = static_cast<size_t>(document["scene"].GetInt());
                }
                for (const auto &scene : scenes.GetArray())
                {
                    if (!scene.IsObject() || (scene.HasMember("nodes") &&
                        (!scene["nodes"].IsArray() || scene["nodes"].Size() > kMaxVisits)))
                        return fail("Invalid or excessive glTF scene roots");
                    if (scene.HasMember("nodes"))
                        for (const auto &root : scene["nodes"].GetArray())
                            if (!index_in(root, nodes->Size()))
                                return fail("Invalid glTF scene root index");
                }
                const auto &scene = scenes[static_cast<rapidjson::SizeType>(selected)];
                if (scene.HasMember("nodes"))
                    for (const auto &root : scene["nodes"].GetArray())
                        roots.push_back(root.GetInt());
            }
        }
        if (!document.HasMember("scenes") || document["scenes"].Empty())
            for (size_t index = 0u; index < graph.size(); ++index)
                if (!is_child[index])
                    roots.push_back(static_cast<i32>(index));
        Vector<std::pair<i32, size_t>> visits;
        for (i32 root : roots)
        {
            if (visits.size() >= kMaxVisits)
                return fail("glTF node instance budget exceeded");
            visits.emplace_back(root, 1u);
        }
        u64 expanded_elements = 0u;
        size_t expanded_primitives = 0u;
        bool has_mesh = false;
        for (size_t cursor = 0u; cursor < visits.size(); ++cursor)
        {
            const auto [index, depth] = visits[cursor];
            if (depth > kMaxDepth)
                return fail("glTF node depth budget exceeded");
            const auto &node = graph[static_cast<size_t>(index)];
            if (node._mesh >= 0)
            {
                const size_t mesh = static_cast<size_t>(node._mesh);
                if (mesh_elements[mesh] > kMaxElements - expanded_elements ||
                    mesh_primitives[mesh] > kMaxPrimitives - expanded_primitives)
                    return fail("glTF expanded primitive or element budget exceeded");
                expanded_elements += mesh_elements[mesh];
                expanded_primitives += mesh_primitives[mesh];
                has_mesh = true;
            }
            for (i32 child : node._children)
            {
                if (visits.size() >= kMaxVisits)
                    return fail("glTF node instance budget exceeded");
                visits.emplace_back(child, depth + 1u);
            }
        }
        if (!has_mesh)
            return fail("glTF scene has no mesh instances");
        if (out_json != nullptr)
            *out_json = std::move(json);
        return true;
    }

    Vector<String> GltfParser::CollectExternalDependencyUris(const WString &sys_path)
    {
        ParsedGltfAsset asset;
        if (!ParseGltfAsset(sys_path, false, asset))
            return {};

        std::set<String> unique_uris;
        for (cgltf_size index = 0u; index < asset._data->buffers_count; ++index)
        {
            const char *uri = asset._data->buffers[index].uri;
            if (uri != nullptr && uri[0] != '\0' && !IsDataUri(uri))
                unique_uris.emplace(uri);
        }
        for (cgltf_size index = 0u; index < asset._data->images_count; ++index)
        {
            const char *uri = asset._data->images[index].uri;
            if (uri != nullptr && uri[0] != '\0' && !IsDataUri(uri))
                unique_uris.emplace(uri);
        }

        return Vector<String>(unique_uris.begin(), unique_uris.end());
    }

    bool GltfParser::TryResolveExternalDependencyPath(const WString &sys_path, StringView uri, Path &out_path)
    {
        out_path.clear();
        WString resolved_path;
        if (!TryResolveDependencyPath(sys_path, String(uri), resolved_path))
            return false;
        out_path = Path(resolved_path);
        return true;
    }

    void GltfParser::Parser(const WString &sys_path, const MeshImportSetting &import_setting)
    {
        std::unique_lock<std::mutex> lock(_parser_lock);
        _import_setting = import_setting;
        _cur_file_sys_path = sys_path;
        _loaded_meshes.clear();
        _loaded_anims.clear();
        ParserImpl(sys_path);
    }

    bool GltfParser::CalculateTangant(Mesh *mesh)
    {
        auto positions = mesh->GetVertices();
        auto uv0 = mesh->GetUVs(0);
        if (positions.empty() || uv0.empty())
            return false;

        HeapVector<Vector4f, EMemoryTag::kResource> tangents(mesh->GetVertexCount(), Vector4f{0.0f, 0.0f, 0.0f, 1.0f});
        HeapVector<Vector4f, EMemoryTag::kResource> bitangents(mesh->GetVertexCount(), Vector4f{0.0f, 0.0f, 0.0f, 1.0f});
        for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
        {
            auto indices = mesh->GetIndices(submesh_index);
            for (size_t index = 0u; index + 2u < indices.size(); index += 3u)
            {
                const u32 i0 = indices[index + 0u];
                const u32 i1 = indices[index + 1u];
                const u32 i2 = indices[index + 2u];
                const Vector3f &v0 = positions[i0];
                const Vector3f &v1 = positions[i1];
                const Vector3f &v2 = positions[i2];
                const Vector2f &t0 = uv0[i0];
                const Vector2f &t1 = uv0[i1];
                const Vector2f &t2 = uv0[i2];

                const Vector3f edge1 = v1 - v0;
                const Vector3f edge2 = v2 - v0;
                const Vector2f delta_uv1 = t1 - t0;
                const Vector2f delta_uv2 = t2 - t0;
                const f32 factor = 1.0f / ((delta_uv1.x * delta_uv2.y - delta_uv2.x * delta_uv1.y) + 0.0000001f);

                Vector4f tangent{};
                Vector4f bitangent{};
                tangent.x = factor * (delta_uv2.y * edge1.x - delta_uv1.y * edge2.x);
                tangent.y = factor * (delta_uv2.y * edge1.y - delta_uv1.y * edge2.y);
                tangent.z = factor * (delta_uv2.y * edge1.z - delta_uv1.y * edge2.z);
                bitangent.x = factor * (delta_uv1.x * edge2.x - delta_uv2.x * edge1.x);
                bitangent.y = factor * (delta_uv1.x * edge2.y - delta_uv2.x * edge1.y);
                bitangent.z = factor * (delta_uv1.x * edge2.z - delta_uv2.x * edge1.z);

                tangents[i0] = tangent;
                tangents[i1] = tangent;
                tangents[i2] = tangent;
                bitangents[i0] = bitangent;
                bitangents[i1] = bitangent;
                bitangents[i2] = bitangent;
            }
        }

        auto normals = mesh->GetNormals();
        for (size_t index = 0u; index < mesh->_vertex_count; ++index)
        {
            const Vector3f &normal = normals[index];
            const Vector3f &tangent = tangents[index].xyz;
            const Vector3f &bitangent = bitangents[index].xyz;
            tangents[index].xyz = Normalize(tangent - normal * DotProduct(normal, tangent));
            tangents[index].w = DotProduct(CrossProduct(normal, tangent), bitangent) < 0.0f ? -1.0f : 1.0f;
        }
        mesh->SetTangents({tangents.data(), tangents.size()});
        return true;
    }

    bool GltfParser::CombineLoadedMeshes()
    {
        if (!_import_setting._is_combine_mesh || _loaded_meshes.size() <= 1u)
            return false;

        Ref<Mesh> combined_mesh = MakeRef<Mesh>(ToChar(PathUtils::GetFileName(_cur_file_sys_path)));
        HeapVector<Vector3f, EMemoryTag::kResource> positions;
        HeapVector<Vector3f, EMemoryTag::kResource> normals;
        HeapVector<Vector2f, EMemoryTag::kResource> uv0s;

        u64 total_vertex_count = 0u;
        bool has_normals = false;
        bool has_uv0 = false;
        for (const auto &mesh : _loaded_meshes)
        {
            total_vertex_count += mesh->GetVertices().size();
            has_normals |= !mesh->GetNormals().empty();
            has_uv0 |= !mesh->GetUVs(0).empty();
        }

        positions.reserve(total_vertex_count);
        if (has_normals)
            normals.reserve(total_vertex_count);
        if (has_uv0)
            uv0s.reserve(total_vertex_count);

        u32 vertex_offset = 0u;
        bool has_bounds = false;
        Vector3f bounds_min{};
        Vector3f bounds_max{};
        combined_mesh->_bounds.clear();

        for (const auto &mesh : _loaded_meshes)
        {
            const auto mesh_positions = mesh->GetVertices();
            const auto mesh_normals = mesh->GetNormals();
            const auto mesh_uv0 = mesh->GetUVs(0);

            positions.insert(positions.end(), mesh_positions.begin(), mesh_positions.end());
            if (has_normals)
            {
                if (mesh_normals.size() == mesh_positions.size())
                    normals.insert(normals.end(), mesh_normals.begin(), mesh_normals.end());
                else
                    normals.resize(normals.size() + mesh_positions.size(), Vector3f::kZero);
            }
            if (has_uv0)
            {
                if (mesh_uv0.size() == mesh_positions.size())
                    uv0s.insert(uv0s.end(), mesh_uv0.begin(), mesh_uv0.end());
                else
                    uv0s.resize(uv0s.size() + mesh_positions.size(), Vector2f::kZero);
            }

            const auto &materials = mesh->GetCacheMaterials();
            for (u16 submesh_index = 0u; submesh_index < mesh->SubmeshCount(); ++submesh_index)
            {
                HeapVector<u32, EMemoryTag::kResource> combined_indices;
                const auto indices = mesh->GetIndices(submesh_index);
                combined_indices.reserve(indices.size());
                for (u32 index : indices)
                    combined_indices.emplace_back(index + vertex_offset);
                combined_mesh->AddSubmesh(combined_indices);

                if (submesh_index < materials.size())
                    combined_mesh->AddCacheMaterial(materials[submesh_index]);

                const AABB &submesh_bounds = mesh->GetBoundBox(submesh_index + 1u);
                combined_mesh->_bounds.emplace_back(submesh_bounds);
                if (!has_bounds)
                {
                    bounds_min = submesh_bounds._min;
                    bounds_max = submesh_bounds._max;
                    has_bounds = true;
                }
                else
                {
                    bounds_min = Min(bounds_min, submesh_bounds._min);
                    bounds_max = Max(bounds_max, submesh_bounds._max);
                }
            }

            vertex_offset += static_cast<u32>(mesh_positions.size());
        }

        combined_mesh->SetVertices(std::move(positions));
        if (has_normals)
            combined_mesh->SetNormals(std::move(normals));
        if (has_uv0)
            combined_mesh->SetUVs(std::move(uv0s), 0u);
        if (has_uv0)
            CalculateTangant(combined_mesh.get());

        if (!has_bounds && !combined_mesh->GetVertices().empty())
        {
            bounds_min = combined_mesh->GetVertices().front();
            bounds_max = combined_mesh->GetVertices().front();
            for (const auto &position : combined_mesh->GetVertices())
            {
                bounds_min = Min(bounds_min, position);
                bounds_max = Max(bounds_max, position);
            }
            has_bounds = true;
        }

        if (has_bounds)
        {
            AABB combined_bounds(bounds_min, bounds_max);
            combined_bounds._min -= kBoundsPadding;
            combined_bounds._max += kBoundsPadding;
            combined_mesh->_bounds.insert(combined_mesh->_bounds.begin(), combined_bounds);
        }

        _loaded_meshes.clear();
        _loaded_meshes.emplace_back(combined_mesh);
        LOG_INFO("Combine glTF meshes into a single mesh");
        return true;
    }

    void GltfParser::ParserImpl(const WString &sys_path)
    {
        ParsedGltfAsset asset;
        if (!ParseGltfAsset(sys_path, true, asset))
            return;

        const cgltf_data *data = asset._data.get();
        Vector<NodeInstance> node_instances;
        if (data->scenes_count > 0u)
        {
            const cgltf_scene *active_scene = data->scene != nullptr ? data->scene : &data->scenes[0];
            for (cgltf_size node_index = 0u; node_index < active_scene->nodes_count; ++node_index)
                CollectNodeInstancesRecursive(active_scene->nodes[node_index], node_instances);
        }
        else
        {
            bool found_root = false;
            for (cgltf_size node_index = 0u; node_index < data->nodes_count; ++node_index)
            {
                const cgltf_node *node = &data->nodes[node_index];
                if (node->parent == nullptr)
                {
                    CollectNodeInstancesRecursive(node, node_instances);
                    found_root = true;
                }
            }

            if (!found_root)
            {
                for (cgltf_size node_index = 0u; node_index < data->nodes_count; ++node_index)
                    CollectNodeInstancesRecursive(&data->nodes[node_index], node_instances);
            }
        }

        if (node_instances.empty())
        {
            LOG_WARNING(L"glTF file {} does not contain mesh nodes", sys_path);
            return;
        }

        const String file_name = ToChar(PathUtils::GetFileName(sys_path));
        for (size_t instance_index = 0u; instance_index < node_instances.size(); ++instance_index)
        {
            const auto &instance = node_instances[instance_index];
            const cgltf_mesh *mesh_def = instance._mesh;
            const String mesh_def_name = mesh_def->name != nullptr ? mesh_def->name : "";
            String mesh_name = instance._name;
            if (mesh_name.empty())
                mesh_name = mesh_def_name.empty() ? std::format("{}_{}", file_name, instance_index) : mesh_def_name;

            if (!_import_setting._mesh_name.empty() && !_import_setting._is_combine_mesh)
            {
                if (mesh_name != _import_setting._mesh_name && mesh_def_name != _import_setting._mesh_name)
                    continue;
            }

            if (instance._has_skin)
                LOG_WARNING("glTF skin data is currently loaded as static mesh: {}", mesh_name);

            Vector<GltfPrimitiveBuildData> primitive_data_list;
            primitive_data_list.reserve(mesh_def->primitives_count);
            for (cgltf_size primitive_index = 0u; primitive_index < mesh_def->primitives_count; ++primitive_index)
            {
                const cgltf_primitive &primitive = mesh_def->primitives[primitive_index];
                if (primitive.type != cgltf_primitive_type_triangles)
                {
                    LOG_WARNING("Skip unsupported glTF primitive mode {} in mesh {}", static_cast<u32>(primitive.type), mesh_name);
                    continue;
                }

                const cgltf_accessor *position_accessor = FindAttributeAccessor(primitive, cgltf_attribute_type_position);
                if (position_accessor == nullptr)
                    continue;

                Vector<f32> raw_positions;
                if (!ReadFloatAccessor<3>(position_accessor, cgltf_type_vec3, raw_positions))
                {
                    LOG_WARNING("Skip glTF primitive without readable POSITION accessor in mesh {}", mesh_name);
                    continue;
                }

                GltfPrimitiveBuildData primitive_data;
                primitive_data._material = BuildMaterialInfo(primitive, static_cast<u16>(primitive_index), mesh_name, sys_path);

                const size_t vertex_count = position_accessor->count;
                primitive_data._positions.resize(vertex_count);
                for (size_t index = 0u; index < vertex_count; ++index)
                {
                    const Vector3f position{
                            raw_positions[index * 3u + 0u],
                            raw_positions[index * 3u + 1u],
                            raw_positions[index * 3u + 2u]};
                    primitive_data._positions[index] = ToEnginePosition(TransformPoint(instance._world_matrix, position));
                }

                if (const cgltf_accessor *normal_accessor = FindAttributeAccessor(primitive, cgltf_attribute_type_normal))
                {
                    Vector<f32> raw_normals;
                    if (ReadFloatAccessor<3>(normal_accessor, cgltf_type_vec3, raw_normals) && normal_accessor->count == vertex_count)
                    {
                        primitive_data._has_normals = true;
                        primitive_data._normals.resize(vertex_count);
                        for (size_t index = 0u; index < vertex_count; ++index)
                        {
                            const Vector3f normal{
                                    raw_normals[index * 3u + 0u],
                                    raw_normals[index * 3u + 1u],
                                    raw_normals[index * 3u + 2u]};
                            primitive_data._normals[index] = ToEngineDirection(TransformNormal(instance._world_matrix, normal));
                        }
                    }
                }

                if (const cgltf_accessor *uv0_accessor = FindAttributeAccessor(primitive, cgltf_attribute_type_texcoord, 0))
                {
                    Vector<f32> raw_uv0;
                    if (ReadFloatAccessor<2>(uv0_accessor, cgltf_type_vec2, raw_uv0) && uv0_accessor->count == vertex_count)
                    {
                        primitive_data._has_uv0 = true;
                        primitive_data._uv0.resize(vertex_count);
                        for (size_t index = 0u; index < vertex_count; ++index)
                        {
                            primitive_data._uv0[index] = Vector2f{
                                    raw_uv0[index * 2u + 0u],
                                    raw_uv0[index * 2u + 1u]};
                        }
                    }
                }

                if (primitive.indices != nullptr)
                {
                    if (!ReadIndexAccessor(primitive.indices, primitive_data._indices))
                    {
                        LOG_WARNING("Skip glTF primitive with unreadable index accessor in mesh {}", mesh_name);
                        continue;
                    }
                }
                else
                {
                    primitive_data._indices.resize(primitive_data._positions.size());
                    std::iota(primitive_data._indices.begin(), primitive_data._indices.end(), 0u);
                }

                // Baking the node transform and flipping Z changes orientation by -det(world).
                // Keep geometric normals aligned with inverse-transpose transformed glTF normals;
                // a mirrored node already cancels the Z reflection and must not be flipped twice.
                const auto &world = instance._world_matrix;
                const f32 world_determinant = world[0] * (world[5] * world[10] - world[9] * world[6]) -
                                              world[4] * (world[1] * world[10] - world[9] * world[2]) +
                                              world[8] * (world[1] * world[6] - world[5] * world[2]);
                if (world_determinant >= 0.0f)
                {
                    for (size_t index = 0u; index + 2u < primitive_data._indices.size(); index += 3u)
                        std::swap(primitive_data._indices[index + 1u], primitive_data._indices[index + 2u]);
                }

                if (!primitive_data._positions.empty())
                {
                    Vector3f bounds_min = primitive_data._positions.front();
                    Vector3f bounds_max = primitive_data._positions.front();
                    for (u32 vertex_index : primitive_data._indices)
                    {
                        if (vertex_index >= primitive_data._positions.size())
                            continue;
                        bounds_min = Min(bounds_min, primitive_data._positions[vertex_index]);
                        bounds_max = Max(bounds_max, primitive_data._positions[vertex_index]);
                    }
                    primitive_data._bounds = AABB(bounds_min, bounds_max);
                    primitive_data._bounds._min -= kBoundsPadding;
                    primitive_data._bounds._max += kBoundsPadding;
                }

                primitive_data_list.emplace_back(std::move(primitive_data));
            }

            if (primitive_data_list.empty())
                continue;

            Ref<Mesh> mesh = MakeRef<Mesh>(mesh_name);
            HeapVector<Vector3f, EMemoryTag::kResource> positions;
            HeapVector<Vector3f, EMemoryTag::kResource> normals;
            HeapVector<Vector2f, EMemoryTag::kResource> uv0s;
            Vector<HeapVector<u32, EMemoryTag::kResource>> submesh_indices;
            bool has_uv0 = false;
            bool need_recalculate_normals = _import_setting._is_recalculate_normals;
            Vector3f bounds_min{};
            Vector3f bounds_max{};
            bool has_bounds = false;

            for (const auto &primitive_data : primitive_data_list)
            {
                positions.insert(positions.end(), primitive_data._positions.begin(), primitive_data._positions.end());
                if (!primitive_data._has_normals)
                    need_recalculate_normals = true;
                if (primitive_data._has_uv0)
                    has_uv0 = true;
            }

            u32 vertex_offset = 0u;
            for (const auto &primitive_data : primitive_data_list)
            {
                if (!need_recalculate_normals)
                    normals.insert(normals.end(), primitive_data._normals.begin(), primitive_data._normals.end());
                if (has_uv0)
                {
                    if (primitive_data._has_uv0)
                        uv0s.insert(uv0s.end(), primitive_data._uv0.begin(), primitive_data._uv0.end());
                    else
                        uv0s.resize(uv0s.size() + primitive_data._positions.size(), Vector2f::kZero);
                }

                HeapVector<u32, EMemoryTag::kResource> indices = primitive_data._indices;
                for (auto &index : indices)
                    index += vertex_offset;
                submesh_indices.emplace_back(indices);
                mesh->AddSubmesh(indices);
                mesh->AddCacheMaterial(primitive_data._material);
                mesh->_bounds.emplace_back(primitive_data._bounds);

                if (!has_bounds)
                {
                    bounds_min = primitive_data._bounds._min;
                    bounds_max = primitive_data._bounds._max;
                    has_bounds = true;
                }
                else
                {
                    bounds_min = Min(bounds_min, primitive_data._bounds._min);
                    bounds_max = Max(bounds_max, primitive_data._bounds._max);
                }

                vertex_offset += static_cast<u32>(primitive_data._positions.size());
            }

            if (need_recalculate_normals)
                CalculateNormals(positions, submesh_indices, normals);

            mesh->SetVertices(std::move(positions));
            mesh->SetNormals(std::move(normals));
            if (has_uv0)
                mesh->SetUVs(std::move(uv0s), 0u);

            if (has_bounds)
            {
                AABB mesh_bounds(bounds_min, bounds_max);
                mesh_bounds._min -= kBoundsPadding;
                mesh_bounds._max += kBoundsPadding;
                mesh->_bounds.insert(mesh->_bounds.begin(), mesh_bounds);
            }

            if (has_uv0)
                CalculateTangant(mesh.get());

            _loaded_meshes.emplace_back(mesh);
        }

        if (_import_setting._is_combine_mesh)
            CombineLoadedMeshes();

        if (_import_setting.ShouldImportAnimation())
            LOG_WARNING("glTF animation import is not implemented yet for {}", ToChar(sys_path));

        if (!_import_setting.ShouldImportMesh())
            _loaded_meshes.clear();

        LOG_INFO(L"glTF file {} parsed with {} mesh", sys_path, _loaded_meshes.size());
    }
}
