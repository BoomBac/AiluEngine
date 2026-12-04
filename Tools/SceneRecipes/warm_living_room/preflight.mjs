import fs from 'node:fs/promises';
import {Rpc, evidence} from './rpc.mjs';
const methods = await Rpc('automation.list_methods');
await fs.writeFile(`${evidence}/methods.json`, JSON.stringify(methods.data, null, 2));
for (const [method, args] of [
    ['editor.get_scene_camera', {}], ['scene.query_entities', {limit:128}],
    ['scene.list_actor_types', {}], ['reflection.list_component_types', {}],
    ['asset.import', {source_path:'I:/Downloads/AiluEngine_Free_3D_Assets/Kenney_Furniture_Kit/Models/FBX format',
        destination_dir:'project://AI Content/Kenney_Furniture_Kit',settings:{_import_flag:1,_is_combine_mesh:true}}]
]) {
    const result = await Rpc(method,args);
    await fs.writeFile(`${evidence}/${method.replaceAll('.','_')}.json`,JSON.stringify(result,null,2));
    console.log(method, JSON.stringify(result).slice(0, method==='asset.import'?1800:10000));
    if (!result.success) break;
}
