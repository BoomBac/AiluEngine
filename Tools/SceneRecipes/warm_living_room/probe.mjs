import fs from 'node:fs/promises';
import {Rpc,evidence} from './rpc.mjs';
const specs = process.argv[2] === 'import' ? [
    ['asset.import',{source_path:'I:/Downloads/AiluEngine_Free_3D_Assets/Kenney_Furniture_Kit/Models/FBX format/loungeSofa.fbx',
        destination_dir:'project://AI Content/Kenney_Furniture_Kit'}]
] : [
    ['editor.get_state',{}],
    ...['TransformComponent','StaticMeshComponent','LightComponent','EnvironmentComponent','PostprocessVolumeComponent','CCamera']
        .map(type=>['reflection.get_type_schema',{type:`Ailu.ECS.${type}`}])
];
for (const [method,args] of specs) {
    const result=await Rpc(method,args);
    const name=args.type?.split('.').pop() || method.replaceAll('.','_');
    await fs.writeFile(`${evidence}/${name}.json`,JSON.stringify(result,null,2));
    console.log(name,JSON.stringify(result).slice(0,10000));
}
