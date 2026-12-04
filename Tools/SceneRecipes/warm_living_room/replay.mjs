import fs from 'node:fs/promises';
import {Call,evidence} from './common.mjs';
const recipe=JSON.parse(await fs.readFile(new URL('./scene_recipe.json',import.meta.url),'utf8'));
const apply=process.argv.includes('--apply');
const target=process.argv.find(x=>x.startsWith('project://')) || `project://AI Content/SunroomStories/SunroomStories_Replay_${Date.now()}.almap`;
if(target===recipe.source_scene) throw Error('Replay requires a separate scene path');
const guid_map=new Map();
const schemas=new Map();
for(const type of new globalThis.Set(recipe.entities.flatMap(x=>x.components.map(c=>c.type)))) {
    const schema=await Call('reflection.get_type_schema',{type});
    schemas.set(type,new Map(schema.properties.map(x=>[x.path,x])));
}
for(const asset of recipe.assets) {
    const query=await Call('asset.query',{path_prefix:asset.path,limit:16});
    const resolved=query.items.find(x=>x.path===asset.path);
    if(!resolved) throw Error(`Missing prerequisite asset: ${asset.path}. Run the import/setup stages first.`);
    guid_map.set(asset.guid,resolved.asset_guid);
}
console.log('Resolved all',guid_map.size,'asset paths; Recipe entities:',recipe.entities.length);
if(!apply) {
    console.log('Read-only preflight passed. Use --apply [project://.../NewScene.almap] to create a separate scene.');
} else {
    const state=await Call('editor.get_state');
    await Call('scene.create',{scene_path:target,name:'Sunroom Stories Replay',expected_scene_revision:state.scene_edit_revision});
    const ids={};
    for(const entity of recipe.entities) {
        const operations=[{operation:'scene.create_entity',temporary_id:'new',arguments:{name:entity.name}}];
        for(const component of entity.components) {
            if(!['Ailu.ECS.TagComponent','Ailu.ECS.TransformComponent'].includes(component.type))
                operations.push({operation:'scene.add_component',arguments:{entity_guid:'$new',component_type:component.type}});
            for(const [path,original] of Object.entries(component.properties)) {
                if(!schemas.get(component.type).get(path)?.editable) continue;
                let value=original;
                if(path==='_mesh_guid') value=guid_map.get(original);
                if(path==='_material_guids') value=original.map(guid=>guid_map.get(guid));
                if(component.type==='Ailu.ECS.EnvironmentComponent' && path.startsWith('_procedural_sky.')) continue;
                operations.push({operation:'scene.set_property',arguments:{target:{entity_guid:'$new',component_type:component.type},property_path:path,value}});
            }
        }
        const result=await Call('editor.apply_transaction',{operations});
        ids[entity.source_guid]=result.temporary_ids.new;
    }
    await Call('scene.save');
    await fs.writeFile(`${evidence}/replay_entities.json`,JSON.stringify({scene_path:target,ids},null,2));
    console.log('Saved separate replay scene:',target);
}
