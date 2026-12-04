import fs from 'node:fs/promises';
import {evidence} from './rpc.mjs';
const snapshot=JSON.parse(await fs.readFile(`${evidence}/validation_after_reopen.json`,'utf8'));
const included=new globalThis.Set(['Ailu.ECS.TagComponent','Ailu.ECS.TransformComponent','Ailu.ECS.StaticMeshComponent','Ailu.ECS.LightComponent',
    'Ailu.ECS.EnvironmentComponent','Ailu.ECS.PostprocessVolumeComponent','Ailu.ECS.CCamera']);
const recipe={format:'ailu-public-automation-recipe-v1',source_scene:'project://AI Content/SunroomStories/SunroomStories.almap',
    generated_utc:new Date().toISOString(),asset_precondition:'Import the supplied Kenney selection and keep its saved project materials before replay.',
    assets:snapshot.assets.map(x=>({guid:x.asset_guid,path:x.path,type:x.type})),
    entities:snapshot.entities.items.map(entity=>({name:entity.name,source_guid:entity.entity_guid,
        components:entity.components.filter(c=>included.has(c.type)).map(component=>({type:component.type,
            properties:Object.fromEntries(Object.entries(component.properties || {}).filter(([key])=>key!=='submesh_count' && key!=='_name')
                .map(([key,value])=>[key,value?.type==='color'?value.value:value]))}))})),
    material_values:snapshot.assets.filter(x=>x.type==='Ailu.Render.Material').map(x=>({guid:x.asset_guid,path:x.path,properties:x.properties}))};
await fs.writeFile(new URL('./scene_recipe.json',import.meta.url),JSON.stringify(recipe,null,2));
console.log('Exported public-command Recipe:',recipe.entities.length,'entities,',recipe.assets.length,'asset references');
