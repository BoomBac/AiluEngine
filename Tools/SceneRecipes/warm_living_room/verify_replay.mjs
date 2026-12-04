import fs from 'node:fs/promises';
import {isDeepStrictEqual} from 'node:util';
import {Call,Capture,evidence} from './common.mjs';
const original=JSON.parse(await fs.readFile(`${evidence}/validation_after_reopen.json`,'utf8'));
const recipe_ids=JSON.parse(await fs.readFile(`${evidence}/replay_entities.json`,'utf8'));
const state=await Call('editor.get_state');
const query=await Call('scene.query_entities',{limit:256});
const snapshot=await Call('scene.inspect_entities',{entity_guids:query.items.map(x=>x.entity_guid),include_components:true,include_properties:true});
function Stable(value) {
    if(typeof value==='number') return Math.round(value*100000)/100000;
    if(Array.isArray(value)) return value.map(Stable);
    if(value && typeof value==='object') return Object.fromEntries(Object.keys(value).sort().map(key=>[key,Stable(value[key])]));
    return value;
}
function Normalize(entity) {
    return {name:entity.name,components:entity.components.filter(c=>c.type!=='Ailu.ECS.PersistentIdComponent')
        .map(c=>({type:c.type,properties:c.properties})).sort((a,b)=>a.type.localeCompare(b.type))};
}
const by_name=new Map(snapshot.items.map(x=>[x.name,x]));
const changed=original.entities.items.filter(x=>!by_name.has(x.name) ||
    !isDeepStrictEqual(Stable(Normalize(x)),Stable(Normalize(by_name.get(x.name))))).map(x=>x.name);
const result={scene_path:recipe_ids.scene_path,entity_count:state.entity_count,expected_entity_count:original.state.entity_count,
    changed_entities:changed,all_properties_equal_ignoring_new_persistent_guids:changed.length===0,utc:new Date().toISOString()};
await fs.writeFile(`${evidence}/replay_result.json`,JSON.stringify(result,null,2));
const views=JSON.parse(await fs.readFile(`${evidence}/final_views.json`,'utf8'));
await Capture('recipe_replay_panorama',1600,1000,{view_kind:'camera',camera_guid:recipe_ids.ids[views[0].guid]});
await Call('scene.open',{scene_path:'project://AI Content/SunroomStories/SunroomStories.almap'});
const restored=await Call('editor.get_state');
await fs.writeFile(`${evidence}/editor_final_state.json`,JSON.stringify(restored,null,2));
if(restored.scene_guid!==original.state.scene_guid || restored.entity_count!==original.state.entity_count) throw Error('Original scene restore failed');
await Call('editor.set_scene_camera',{position:[6.3,5.2,-8.4],pitch_degrees:24,yaw_degrees:-37,fov_degrees:42,aa_mode:2,reset_history:true});
await Capture('final_panorama',1920,1200,{view_kind:'camera',camera_guid:views[0].guid});
console.log(JSON.stringify(result));
if(changed.length || result.entity_count!==result.expected_entity_count) throw Error('Replay differs; original scene has been restored');
