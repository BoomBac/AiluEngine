import fs from 'node:fs/promises';
import {Call,Set,evidence} from './common.mjs';
for(const model of ['pottedPlant','sideTableDrawers','cabinetTelevisionDoors','wallWindow','wallWindowSlide']) {
    const existing=await Call('asset.query',{path_prefix:`project://AI Content/Kenney_Furniture_Kit/Combined/${model}.alasset`,limit:1});
    if(existing.items.length) continue;
    const result=await Call('asset.import',{source_path:`I:/Downloads/AiluEngine_Free_3D_Assets/Kenney_Furniture_Kit/Models/FBX format/${model}.fbx`,
        destination_dir:'project://AI Content/Kenney_Furniture_Kit/Combined',settings:{_is_combine_mesh:true}});
    console.log('combined',model,result.primary_asset);
}
const assets=await Call('asset.query',{path_prefix:'project://AI Content/Kenney_Furniture_Kit',limit:256});
await fs.writeFile(`${evidence}/assets.json`,JSON.stringify(assets,null,2));
const inventory=JSON.parse(await fs.readFile(`${evidence}/inventory.json`,'utf8'));
for(const row of inventory.filter(x=>!x.bounds)) {
    const asset=assets.items.find(x=>x.type==='Ailu.Render.Mesh' && x.path.includes('/Combined/') && x.name===row.model);
    if(asset) {row.asset_path=asset.path;row.bounds=await Call('asset.get_bounds',{asset_guid:asset.asset_guid});}
}
await fs.writeFile(`${evidence}/inventory.json`,JSON.stringify(inventory,null,2));
const state=await Call('editor.get_state');
const scene=await Call('scene.create',{scene_path:'project://AI Content/SunroomStories/SunroomStories.almap',name:'Sunroom Stories',
    expected_scene_revision:state.scene_edit_revision});
console.log('scene',scene);
const mats={};
const palette={plaster:[0.72,0.66,0.55,1],trim:[0.88,0.82,0.69,1],sage:[0.18,0.29,0.22,1],oak:[0.38,0.22,0.105,1],
    oak_light:[0.48,0.30,0.16,1],oak_mid:[0.43,0.26,0.13,1],ivory:[0.76,0.68,0.52,1],ink:[0.028,0.045,0.037,1],
    terracotta:[0.54,0.17,0.075,1],gold:[0.57,0.36,0.12,1],paper:[0.88,0.80,0.63,1],leaf:[0.10,0.22,0.11,1]};
for(const [name,color] of Object.entries(palette)) {
    const material=await Call('asset.create',{kind:'material',asset_path:`project://AI Content/SunroomStories/Materials/${name}.alasset`,
        shader_path:'engine://Shaders/hlsl/defered_standard_lit.alasset'});
    mats[name]=material.asset_guid;
    await Call('asset.set_property',{asset_guid:material.asset_guid,property_path:'_AlbedoValue',value:color});
    await Call('asset.set_property',{asset_guid:material.asset_guid,property_path:'_RoughnessValue',value:name==='gold'?0.3:0.76});
    if(name==='gold') await Call('asset.set_property',{asset_guid:material.asset_guid,property_path:'_MetallicValue',value:0.65});
    await Call('asset.save',{asset_guid:material.asset_guid});
}
await fs.writeFile(`${evidence}/materials.json`,JSON.stringify(mats,null,2));
for(const [model,part,color] of [['loungeSofa','carpet',[0.22,0.34,0.26,1]],['loungeChairRelax','carpet',[0.68,0.49,0.26,1]],
    ['loungeChair','carpet',[0.72,0.62,0.43,1]],['rugRectangle','carpet',[0.65,0.56,0.39,1]]]) {
    const mat=assets.items.find(x=>x.name===`${model}_MAT_${part}`);
    if(!mat) continue;
    await Call('asset.set_property',{asset_guid:mat.asset_guid,property_path:'_AlbedoValue',value:color});
    await Call('asset.set_property',{asset_guid:mat.asset_guid,property_path:'_RoughnessValue',value:0.9});
    await Call('asset.save',{asset_guid:mat.asset_guid});
}
console.log('setup complete');
