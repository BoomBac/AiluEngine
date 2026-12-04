import fs from 'node:fs/promises';
import {isDeepStrictEqual} from 'node:util';
import {Call,Capture,evidence} from './common.mjs';
const scene_path='project://AI Content/SunroomStories/SunroomStories.almap';
const expected_guid='1f0b3088-8d4d-4055-b73e-d7b42c71e387';
function Stable(value) {
    if(typeof value==='number') return Math.round(value*100000)/100000;
    if(Array.isArray(value)) return value.map(Stable);
    if(value && typeof value==='object') return Object.fromEntries(Object.keys(value).sort().map(key=>[key,Stable(value[key])]));
    return value;
}
async function Snapshot(label) {
    const state=await Call('editor.get_state');
    if(state.scene_guid!==expected_guid) throw Error('Unexpected active scene');
    const query=await Call('scene.query_entities',{limit:256});
    if(query.has_more) throw Error('Incomplete entity query');
    const entities=await Call('scene.inspect_entities',{entity_guids:query.items.map(x=>x.entity_guid),include_components:true,include_properties:true});
    const meshes=entities.items.filter(x=>x.components.some(c=>c.type==='Ailu.ECS.StaticMeshComponent'));
    const geometry=await Call('scene.inspect_entities',{entity_guids:meshes.map(x=>x.entity_guid),include_mesh_summary:true});
    const bounds=await Call('scene.get_bounds',{entity_guids:meshes.map(x=>x.entity_guid),scene_guid:expected_guid});
    const mesh_guids=new globalThis.Set(),material_guids=new globalThis.Set();
    for(const entity of meshes) {
        const p=entity.components.find(c=>c.type==='Ailu.ECS.StaticMeshComponent').properties;
        mesh_guids.add(p._mesh_guid);for(const guid of p._material_guids) material_guids.add(guid);
    }
    const assets=[];
    for(const guid of [...mesh_guids,...material_guids].sort()) {
        assets.push(await Call('asset.inspect',{asset_guid:guid,include_details:true,include_dependencies:true}));
    }
    const snapshot={state,entities,geometry,bounds,assets,counts:{entities:entities.items.length,mesh_entities:meshes.length,
        unique_meshes:mesh_guids.size,unique_materials:material_guids.size}};
    await fs.writeFile(`${evidence}/validation_${label}.json`,JSON.stringify(snapshot,null,2));
    console.log(label,JSON.stringify(snapshot.counts));
    return snapshot;
}
await Call('scene.save');
const before=await Snapshot('before_reopen');
await Call('scene.open',{scene_path:'project://scene/empty.almap'});
await Call('scene.open',{scene_path});
await new Promise(resolve=>setTimeout(resolve,1800));
const after=await Snapshot('after_reopen');
const NormalizeEntities=items=>items.map(x=>({entity_guid:x.entity_guid,name:x.name,visible:x.visible,
    components:x.components.map(c=>({type:c.type,properties:c.properties})).sort((a,b)=>a.type.localeCompare(b.type))}))
    .sort((a,b)=>a.entity_guid.localeCompare(b.entity_guid));
const changed=[];
const before_entities=NormalizeEntities(before.entities.items),after_entities=NormalizeEntities(after.entities.items);
for(let i=0;i<before_entities.length;i++) {
    if(!isDeepStrictEqual(Stable(before_entities[i]),Stable(after_entities[i]))) changed.push(before_entities[i].name);
}
const result={scene_path,scene_guid:after.state.scene_guid,counts:after.counts,
    entity_count_equal:before_entities.length===after_entities.length,changed_entities:changed,
    asset_guids_equal:isDeepStrictEqual(before.assets.map(x=>x.asset_guid).sort(),after.assets.map(x=>x.asset_guid).sort()),
    completed_utc:new Date().toISOString()};
const MaterialValues=snapshot=>snapshot.assets.filter(x=>x.type==='Ailu.Render.Material')
    .map(x=>({guid:x.asset_guid,path:x.path,properties:x.properties})).sort((a,b)=>a.guid.localeCompare(b.guid));
result.material_values_equal=isDeepStrictEqual(Stable(MaterialValues(before)),Stable(MaterialValues(after)));
result.invalid_bounds=after.bounds.bounds.filter(x=>!x.valid || x.singular || x.availability!=='available').map(x=>x.entity_guid);
result.unresolved_material_slots=after.geometry.items.flatMap(x=>(x.mesh_data?.material_slots || [])
    .filter(slot=>!slot.resolved || slot.is_fallback).map(slot=>({name:x.name,slot:slot.slot_index})));
await fs.writeFile(`${evidence}/reopen_result.json`,JSON.stringify(result,null,2));
console.log('reopen_result',JSON.stringify(result));
if(!result.entity_count_equal || changed.length || !result.asset_guids_equal || !result.material_values_equal || result.invalid_bounds.length ||
    result.unresolved_material_slots.length) throw Error('Reopen validation failed; review snapshots');
const views=JSON.parse(await fs.readFile(`${evidence}/final_views.json`,'utf8'));
for(const view of views) await Capture(view.id,1920,1200,{view_kind:'camera',camera_guid:view.guid});
console.log('Final five screenshots captured from reopened saved scene');
