#include "Common/Undo.h"
#include <map>
#include "Common/Selection.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetReferences.h"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"

namespace Ailu::Editor
{
    namespace
    {
        using namespace SceneManagement;
        using GuidSet = std::unordered_set<Guid, GuidHasher>;
        using Entity = ECS::Entity;
        constexpr Entity invalid = ECS::kInvalidEntity;
        EditorCommandResult Failed(String message) { return {false, "delete_entity_conflict", std::move(message)}; }
        bool Children(const Scene &scene, Entity parent, Vector<Guid> &order)
        {
            const auto &reg = scene.GetRegister();
            const auto *p = reg.GetComponent<ECS::CHierarchy>(parent);
            if (!p) return false;
            Entity previous = invalid;
            for (Entity e = p->_first_child; e != invalid;)
            {
                const auto *h = reg.GetComponent<ECS::CHierarchy>(e);
                const Guid &id = scene.GetEntityGuid(e);
                if (!h || h->_parent != parent || h->_prev_sibling != previous || id.IsEmpty() ||
                    scene.FindEntity(id) != e || order.size() >= reg.EntityNum()) return false;
                order.push_back(id);
                previous = e; e = h->_next_sibling;
            }
            return previous == p->_last_child && order.size() == p->_children_num;
        }
        bool Editable(Scene &s)
        {
            if (s.IsStreamingRuntime() || s.IsEditorStreaming() || s.IsEntityMutationActive() ||
                SceneMgr::Get().IsTemporaryPrefabScene()) return false;
            // FlushStreamingDeletions drains the whole pending queue. Never adopt someone else's edit.
            for (const auto e : s.GetRegister().EntityView<ECS::TagComponent>())
                if (s.IsEntityPendingDelete(e)) return false;
            return true;
        }

        // Explicitly count the components the document actually represents. New plugin components must
        // fail closed instead of silently disappearing after Undo. Tag and persistent identity are implicit.
        bool CompleteDocument(const SceneEntityDocument &d, const Scene &s, Entity e)
        {
            const size_t count = 2u + d._has_transform_component + d._has_script_component + d._has_static_mesh_component
                + d._has_light_component + d._has_hierarchy_component + d._has_camera_component + d._has_lightprobe_component
                + d._has_light_probe_group_component + d._has_ddgi_volume_component + d._has_surfel_gi_component
                + d._has_environment_component + d._has_wind_global_component + d._has_water_surface_component
                + d._has_character_controller_3d_component + d._has_rigidbody_component + d._has_collider_component
                + d._has_rigidbody_2d_component + d._has_collider_2d_component + d._has_skeleton_mesh_component
                + d._has_animator_component + d._has_vxgi_component + d._has_local_volumetric_cloud_component
                + d._has_local_fog_volume_component + d._has_postprocess_volume_component + d._has_sprite_renderer_component
                + d._has_vfx_component + d._has_terrain_component + d._has_foliage_component;
            return d._has_hierarchy_component && d._has_transform_component &&
                s.GetRegister().GetComponent<ECS::TagComponent>(e) &&
                s.GetRegister().GetEntityComponentTypes(e).size() == count;
        }
        // Keep exact asset versions plus editor properties not in the disk schema (e.g. mesh motion vectors).
        // Never store BVH bounds, cached matrices, pose handles or an ECS address.
        template <class C> struct MeshBinding
        {
            decltype(C::_p_mesh) mesh;
            decltype(C::_p_mats) materials;
            decltype(C::_mesh_guid) mesh_id;
            decltype(C::_material_guids) material_ids;
            decltype(C::_motion_vector_type) motion;
            explicit MeshBinding(const C &c) : mesh(c._p_mesh), materials(c._p_mats), mesh_id(c._mesh_guid),
                material_ids(c._material_guids), motion(c._motion_vector_type) {}
            void Restore(C &c) const { c._p_mesh=mesh; c._p_mats=materials; c._mesh_guid=mesh_id; c._material_guids=material_ids; c._motion_vector_type=motion; }
        };

        class DeleteSelected final : public IEditorCommand
        {
            using OrderMap = std::map<Guid, Vector<Guid>>;
            std::weak_ptr<SceneLifetimeReference> _owner;
            Vector<Guid> _roots;
            GuidSet _all;
            OrderMap _orders; // complete BEFORE lists, keyed by surviving parent (includes scene root)
            SceneAssetDocument _snapshot;
            Ref<ResolvedAssetSet> _assets;
            std::map<Guid, MeshBinding<ECS::StaticMeshComponent>> _meshes;
            std::map<Guid, MeshBinding<ECS::CSkeletonMesh>> _skinned;
            String _before;
            bool _deleted = false;
            Scene *Target(const EditorCommandContext &c) const
            {
                auto life = _owner.lock(); return life && life->_scene && life->_scene == c._scene ? life->_scene : nullptr;
            }
            static String Encode(SceneAssetDocument &d) { JsonArchive a; d.Serialize(a); return a.SaveToString(); }
            bool CheckOrders(Scene &s, bool absent) const
            {
                for (const auto &[id,before] : _orders)
                {
                    Vector<Guid> expected, current;
                    for (const Guid &i : before) if (!absent || !_all.contains(i)) expected.push_back(i);
                    if (!Children(s,id.IsEmpty()?s.SceneRoot():s.FindEntity(id),current) || expected != current) return false;
                }
                return true;
            }
            bool CurrentSnapshotMatches(Scene &s) const
            {
                SceneAssetDocument now;
                now._scene_format_version=SceneAssetDocument::kCurrentSceneFormatVersion;
                // Resolve each parent chain once, including very wide outliner selections.
                std::unordered_set<Entity> scanned;
                HashMap<Guid, u32, GuidHasher> ordinals;
                for (const auto &old : _snapshot._entities)
                {
                    Entity e=s.FindEntity(old._entity_guid); if (e==invalid) return false;
                    const auto *h=s.GetRegister().GetComponent<ECS::CHierarchy>(e); if(!h) return false;
                    Vector<Guid> children;
                    if (!Children(s,e,children)) return false;
                    for (const auto &child:children) if (!_all.contains(child)) return false;
                    if (scanned.emplace(h->_parent).second)
                    {
                        Vector<Guid> order;
                        if (!Children(s,h->_parent,order)) return false;
                        for (u32 i=0;i<order.size();++i) ordinals.emplace(order[i],i);
                    }
                    const auto pos=ordinals.find(old._entity_guid);
                    if(pos==ordinals.end()) return false;
                    auto d=EntitySerializer::BuildEntityDocument(s,e,pos->second);
                    if (!CompleteDocument(d,s,e)) return false;
                    now._entities.push_back(std::move(d));
                }
                return Encode(now)==_before;
            }
            bool Protected(const Scene &s, const Guid &id) const
            {
                if (s.StreamingSettings().contains(id)) return true;
                for (const auto &g : s.StreamingGroups())
                    if (std::find(g._root_guids.begin(),g._root_guids.end(),id)!=g._root_guids.end()) return true;
                for (const auto &p : s.PrefabInstances()) if (p._root_entity==id) return true;
                const auto *tag=s.GetRegister().GetComponent<ECS::TagComponent>(s.FindEntity(id));
                return !tag || !tag->_prefab_entity.IsEmpty();
            }
        public:
            explicit DeleteSelected(Scene &s) : _owner(s.LifetimeReference()) {}
            EditorCommandResult Capture(Scene &s,const Vector<Entity> &requested)
            {
                if (requested.empty() || !Editable(s)) return Failed("Scene is busy, partially streamed, or editing a prefab");
                GuidSet selected;
                for (auto e:requested)
                {
                    const Guid &id=s.GetEntityGuid(e);
                    if (id.IsEmpty() || s.IsSceneRoot(e) || s.FindEntity(id)!=e) return Failed("Invalid entity or scene root");
                    if (selected.insert(id).second) _roots.push_back(id);
                }
                bool bad=false;
                std::erase_if(_roots,[&](const Guid &id){
                    Entity child=s.FindEntity(id); bool nested=false;
                    for(u32 n=0;!s.IsSceneRoot(child);++n)
                    {
                        const auto *h=s.GetRegister().GetComponent<ECS::CHierarchy>(child);
                        if(n>=s.GetRegister().EntityNum() || !h || h->_parent==invalid || Protected(s,s.GetEntityGuid(child))) {bad=true;break;}
                        child=h->_parent;
                        if(selected.contains(s.GetEntityGuid(child))) nested=true;
                    }
                    return nested;
                });
                if(bad) return Failed("Detached, prefab, streaming-owned or malformed hierarchy");
                Vector<std::pair<Guid,u32>> todo;
                for(const auto &id:_roots)
                {
                    const Entity p=s.GetRegister().GetComponent<ECS::CHierarchy>(s.FindEntity(id))->_parent;
                    const Guid pid=s.GetEntityGuid(p); if(!s.IsSceneRoot(p) && pid.IsEmpty()) return Failed("Missing parent identity");
                    auto [it,fresh]=_orders.try_emplace(pid);
                    if(fresh && !Children(s,p,it->second)) return Failed("Invalid sibling chain");
                    const auto pos=std::find(it->second.begin(),it->second.end(),id);
                    if(pos==it->second.end()) return Failed("Selected child not linked");
                    todo.emplace_back(id,static_cast<u32>(std::addressof(*pos)-it->second.data()));
                }
                _snapshot._scene_format_version=SceneAssetDocument::kCurrentSceneFormatVersion;
                while(!todo.empty())
                {
                    auto [id,ordinal]=todo.back(); todo.pop_back();
                    if(!_all.emplace(id).second || Protected(s,id)) return Failed("Subtree is protected or has duplicate identities");
                    const auto e=s.FindEntity(id); Vector<Guid> kids;
                    if(!Children(s,e,kids)) return Failed("Invalid subtree hierarchy");
                    auto d=EntitySerializer::BuildEntityDocument(s,e,ordinal);
                    if(!CompleteDocument(d,s,e)) return Failed("Entity has components not supported by scene persistence");
                    if(auto *m=s.GetRegister().GetComponent<ECS::StaticMeshComponent>(e)) _meshes.emplace(id,*m);
                    if(auto *m=s.GetRegister().GetComponent<ECS::CSkeletonMesh>(e)) _skinned.emplace(id,*m);
                    _snapshot._entities.push_back(std::move(d));
                    for(size_t i=kids.size();i>0;--i) todo.emplace_back(kids[i-1],static_cast<u32>(i-1));
                }
                String error;
                if(!EntitySerializer::ValidateDocuments(_snapshot._entities,_snapshot._scene_format_version,false,&error)) return Failed(error);
                _before=Encode(_snapshot); _assets=CreateResolvedAssetSet();
                if(!ExtractSceneAssetReferences(_snapshot).empty() && !SceneMgr::PrepareAssets(_snapshot,*_assets,error)) return Failed(error);
                return {true,{},{}};
            }
            u64 HistoryCostBytes() const override { return static_cast<u64>(_before.size()) * 2u; }
            StringView Name() const override {return "Delete entities";}
            EditorCommandResult Validate(EditorCommandContext &c) override
            {return Target(c) ? EditorCommandResult{true,{},{}} : Failed("Original scene is no longer active");}
            EditorCommandResult Execute(EditorCommandContext &c) override
            {
                Scene *s=Target(c);
                if(!s || _deleted || !Editable(*s) || !CheckOrders(*s,false) || !CurrentSnapshotMatches(*s))
                    return Failed("Entities or sibling order changed; deletion was not applied");
                for(const Guid &id:_all) if(Protected(*s,id)) return Failed("Prefab or streaming ownership changed");
                Vector<Entity> removed; for(const auto &id:_all) removed.push_back(s->FindEntity(id));
                if(!s->BeginEntityMutation()) return Failed("Scene is not at a safe mutation point");
                for(const auto &id:_roots) s->RemoveObject(s->FindEntity(id));
                s->FlushStreamingDeletions(); s->EndEntityMutation(true); _deleted=true;
                for(const auto e:removed) Selection::RemoveSlection(e);
                return {true,{},{}};
            }
            EditorCommandResult Undo(EditorCommandContext &c) override
            {
                Scene *s=Target(c);
                if(!s || !_deleted || !Editable(*s) || !CheckOrders(*s,true)) return Failed("Cannot restore into a different hierarchy");
                for(const auto &id:_all) if(s->HasEntityGuid(id)) return Failed("Restored entity GUID already in use");
                if(!s->BeginEntityMutation()) return Failed("Scene is not at a safe mutation point");
                Vector<Entity> created;
                struct Guard {Scene &s;Vector<Entity> &added;bool ok=false;~Guard(){if(!ok)s.RollbackCreatedEntities(added);s.EndEntityMutation(ok);}} guard{*s,created};
                EntityLoadContext ctx; ctx._asset_owner=_assets;ctx._assets=_assets.get();ctx._join_existing_mutation=true;
                String error;
                if(!EntitySerializer::InstantiateEntities(*s,_snapshot._entities,ctx,created,&error)) return Failed(error);
                for(const auto &[id,m]:_meshes) m.Restore(*s->GetRegister().GetComponent<ECS::StaticMeshComponent>(s->FindEntity(id)));
                for(const auto &[id,m]:_skinned) m.Restore(*s->GetRegister().GetComponent<ECS::CSkeletonMesh>(s->FindEntity(id)));
                for(const auto &[parent,order]:_orders)
                {
                    const auto p=parent.IsEmpty()?s->SceneRoot():s->FindEntity(parent); Entity previous=invalid;
                    for(const auto &id:order)
                    {
                        const Entity e=s->FindEntity(id);
                        if(_all.contains(id))
                        {
                            auto before=*s->GetRegister().GetComponent<ECS::CHierarchy>(e);
                            const auto *ph=s->GetRegister().GetComponent<ECS::CHierarchy>(previous==invalid?p:previous);
                            const Entity next=previous==invalid?ph->_first_child:ph->_next_sibling;
                            if(next!=e)
                            {
                                before._parent=p;before._prev_sibling=previous;before._next_sibling=next;
                                if(!s->RestoreHierarchy(e,before,nullptr)) return Failed("Could not restore exact sibling position");
                            }
                        }
                        previous=e;
                    }
                }
                if(!CheckOrders(*s,false)) return Failed("Sibling order did not round-trip");
                guard.ok=true;_deleted=false;
                return {true,{},{}};
            }
        };
    }
    bool DeleteEntitiesWithUndo(SceneManagement::Scene &scene,const Vector<ECS::Entity> &entities)
    {
        auto command=MakeScope<DeleteSelected>(scene);
        auto result=command->Capture(scene,entities);
        if(result._success) result=EditorCommandManager::Get().ExecuteCommand(std::move(command));
        if(!result._success) LOG_WARNING("Delete entities: {}",result._message);
        return result._success;
    }
}
