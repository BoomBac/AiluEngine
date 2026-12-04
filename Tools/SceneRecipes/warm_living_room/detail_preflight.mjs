import {Call,evidence} from './common.mjs';
import fs from 'node:fs/promises';
const all=await Call('scene.query_entities',{limit:256});
const shelf=all.items.find(x=>x.name==='Tall open bookcase');
const except=all.items.filter(x=>x.entity_guid!==shelf.entity_guid).map(x=>x.entity_guid);
for(const [method,args] of [['reflection.get_type_schema',{type:'Ailu.ECS.TagComponent'}],
    ['scene.raycast',{origin:[-2.6,2.5,2.48],direction:[0,-1,0],max_distance:4,exclude_entity_guids:except}],
    ['asset.query',{path_prefix:'project://AI Content/Kenney_Furniture_Kit/rugRound',limit:10}],
    ['asset.query',{type:'Ailu.Render.Shader',name:'unlit',limit:20}]]) {
    const result=await Call(method,args);console.log(method,JSON.stringify(result));
    await fs.writeFile(`${evidence}/detail_${method.replaceAll('.','_')}.json`,JSON.stringify(result,null,2));
}
