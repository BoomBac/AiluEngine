#include "Render/ShaderBindingLayout.h"
#include "Render/Shader.h"
#include "Render/Material.h"
#pragma once

#include "Render/SceneDrawSubmission.h"
#include <fstream>
#include <stdexcept>

namespace Ailu::Tests
{
    inline void RequireSceneSubmission(bool passed, const char *message)
    {
        if (!passed)
            throw std::runtime_error(message);
    }

    inline bool ValidateMotionDrawCaches(const std::filesystem::path &directory, Render::Material &source,
                                        Render::VertexBuffer &rigid, Render::VertexBuffer &deform)
    {
        using namespace Render;
        try
        {
            const auto path = directory / "motion_pass_cache.hlsl";
            const auto write_shader = [&](bool motion)
            {
                std::ofstream file(path);
                file << "//info begin\n//pass begin::\n//name: " << (motion ? "MotionVector" : "Other")
                     << "\n//vert: VSMain\n//pixel: PSMain\n//ZTest: Always\n//pass end::\n//info end\n";
            };
            write_shader(false);
            auto shader = MakeRef<Shader>(path.wstring(), false);
            RequireSceneSubmission(shader->MotionVectorPassIndex() == -1 && shader->MotionVectorPassIndex() == -1,
                                   "Missing motion pass was not cached correctly");
            write_shader(true);
            RequireSceneSubmission(shader->PreProcessShader(), "Motion metadata reload failed");
            RequireSceneSubmission(shader->MotionVectorPassIndex() >= 0 &&
                                       shader->MotionVectorPassIndex() == shader->FindPass("MotionVector"),
                                   "Motion pass negative cache survived metadata rebuild");

            auto material = MakeRef<Material>(source);
            const auto pass = static_cast<u16>(material->GetActiveShader()->MotionVectorPassIndex());
            for (bool alpha : {false, true, false})
            {
                if (alpha)
                    material->EnableKeyword("ALPHA_TEST");
                else
                    material->DisableKeyword("ALPHA_TEST");
                for (bool deformed : {false, true, false, true})
                {
                    const auto *vertex_buffer = deformed ? &deform : &rigid;
                    auto keywords = material->ActiveKeywords(pass);
                    if (deformed)
                        keywords.insert("CPU_DEFORM");
                    else
                        keywords.erase("CPU_DEFORM");
                    const auto expected = material->GetActiveShader()->ConstructVariantHash(pass, keywords);
                    RequireSceneSubmission(material->GetMotionVectorVariantHash(pass, vertex_buffer) == expected &&
                                               material->GetMotionVectorVariantHash(pass, vertex_buffer) == expected,
                                           "Motion variant cache mixed keyword states or changed vertex layouts");
                }
                material->Construct(false);
                RequireSceneSubmission(material->GetMotionVectorVariantHash(pass, &rigid) ==
                                           source.GetActiveShader()->ConstructVariantHash(pass, material->ActiveKeywords(pass)),
                                       "Material rebuild retained an obsolete motion variant");
            }
            std::cout << "[SCENE-DRAW-CACHE] PASS reload/negative-cache/alpha/layout/rebuild\n" << std::flush;
            return true;
        }
        catch (const std::exception &error)
        {
            std::cerr << "[SCENE-DRAW-CACHE] FAIL " << error.what() << '\n';
            return false;
        }
    }

    inline bool ValidateSceneDrawBatches(const Render::RenderableObjectData &object)
    {
        using namespace Render;
        try
        {
            CommandBuffer command("Scene submission validation");
            command.Clear();
            const auto record = [&](std::initializer_list<u32> primitives, u32 variant = UINT32_MAX)
            {
                Vector<QueuedDrawItem> items;
                for (const u32 primitive : primitives)
                {
                    auto item = MakeQueuedDrawItem(Shader::kRenderQueueOpaque, object, object._material, 0u, false, variant, 0u);
                    item._primitive_draw_data._primitive_base = primitive;
                    items.push_back(item);
                }
                EmitQueuedDraws(&command, items);
            };
            const auto draws = [&]
            {
                Vector<const CommandDraw *> result;
                for (const auto *packet : command.GetCommands())
                {
                    if (packet->_type == EGpuCommandType::kDraw)
                        result.push_back(static_cast<const CommandDraw *>(packet));
                }
                return result;
            };
            record({3u, 11u, 7u});
            auto packets = draws();
            RequireSceneSubmission(packets.size() == 1u && packets[0]->_instance_count == 3u &&
                                       (packets[0]->_primitive_draw_data._flags & kPrimitiveDrawUseInstanceIndex) != 0u,
                                   "Non-contiguous primitive batch did not produce one indexed instanced draw");
            BufferDataVersion first_version{};
            const auto *layout = object._material->GetActiveShader()->GetBindingLayout(0u, object._material->ActiveVariantHash(0u));
            const auto *index_binding = layout != nullptr ? layout->Find(Shader::PropertyID("g_instance_primitive_indices")) : nullptr;
            RequireSceneSubmission(index_binding != nullptr, "Primitive index binding reflection is unavailable");
            const auto &bindings = packets[0]->_material_draw_state._bindings;
            for (u16 index = 0u; index < bindings._entry_count; ++index)
            {
                const auto &entry = bindings._entries[index];
                if (entry._slot == index_binding->_bind_slot)
                    first_version = entry._data_version;
            }
            RequireSceneSubmission(first_version.IsValid() && first_version._size >= 3u * sizeof(u32),
                                   "Instanced packet did not capture the uploaded primitive index version");
            Array<u32, 3u> first_indices{};
            std::memcpy(first_indices.data(), first_version._upload._cpu_ptr, sizeof(first_indices));
            auto sorted = first_indices;
            std::sort(sorted.begin(), sorted.end());
            RequireSceneSubmission(sorted == Array<u32, 3u>{3u, 7u, 11u}, "Primitive ID remapping lost or duplicated an instance");
            record({13u, 9u});
            RequireSceneSubmission(draws().size() == 2u &&
                                       std::memcmp(first_indices.data(), first_version._upload._cpu_ptr, sizeof(first_indices)) == 0,
                                   "Later pass index upload mutated the first packet's captured data");
            command.Clear();
            auto alternate_material = MakeRef<Material>(*object._material);
            Vector<QueuedDrawItem> ordered;
            const Array<u32, 5u> ordered_ids{3u, 11u, 7u, 13u, 9u};
            for (u32 index = 0u; index < ordered_ids.size(); ++index)
            {
                auto item = MakeQueuedDrawItem(Shader::kRenderQueueOpaque, object,
                    index == 2u ? alternate_material.get() : object._material, 0u, false, UINT32_MAX, 0u);
                item._primitive_draw_data._primitive_base = ordered_ids[index];
                ordered.push_back(item);
            }
            EmitQueuedDraws(&command, ordered, EDrawSortPolicy::kSubmissionOrder);
            packets = draws();
            RequireSceneSubmission(packets.size() == 3u && packets[0]->_instance_count == 2u && packets[1]->_instance_count == 1u &&
                                       packets[2]->_instance_count == 2u && packets[1]->_primitive_draw_data._primitive_base == 7u,
                                   "Ordered batches crossed a material boundary or reordered draws");
            Vector<u32> emitted_ids;
            for (const auto *packet : packets)
            {
                const auto &data = packet->_primitive_draw_data;
                if ((data._flags & kPrimitiveDrawUseInstanceIndex) == 0u)
                {
                    for (u32 instance = 0u; instance < packet->_instance_count; ++instance)
                        emitted_ids.push_back(data._primitive_base + instance);
                    continue;
                }
                const auto &snapshot = packet->_material_draw_state._bindings;
                const u32 *indices = nullptr;
                for (u16 index = 0u; index < snapshot._entry_count; ++index)
                {
                    if (snapshot._entries[index]._slot == index_binding->_bind_slot)
                        indices = static_cast<const u32 *>(snapshot._entries[index]._data_version._upload._cpu_ptr);
                }
                RequireSceneSubmission(indices != nullptr, "Ordered batch lost its instance index upload");
                for (u32 instance = 0u; instance < packet->_instance_count; ++instance)
                    emitted_ids.push_back(indices[data._instance_index_offset + instance]);
            }
            RequireSceneSubmission(emitted_ids == Vector<u32>(ordered_ids.begin(), ordered_ids.end()),
                                   "Ordered batch changed primitive submission order");
            command.Clear();
            ordered.clear();
            for (u32 primitive : {3u, 11u})
            {
                auto item = MakeQueuedDrawItem(Shader::kRenderQueueTransparent, object, object._material, 0u);
                item._primitive_draw_data._primitive_base = primitive;
                ordered.push_back(item);
            }
            EmitQueuedDraws(&command, ordered, EDrawSortPolicy::kSubmissionOrder);
            packets = draws();
            RequireSceneSubmission(packets.size() == 2u && packets[0]->_instance_count == 1u && packets[1]->_instance_count == 1u,
                                   "Order-preserving transparent commands were instanced");
            std::cout << "[SCENE-DRAW-BATCH] PASS noncontiguous IDs/version isolation/ordered material runs/transparent isolation\n" << std::flush;
            return true;
        }
        catch (const std::exception &error)
        {
            std::cerr << "[SCENE-DRAW-BATCH] FAIL " << error.what() << '\n';
            return false;
        }
    }
}
