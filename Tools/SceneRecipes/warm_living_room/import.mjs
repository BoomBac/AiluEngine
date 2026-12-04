import fs from 'node:fs/promises';
import {Rpc,evidence} from './rpc.mjs';
export const models = ['loungeSofa','loungeSofaLong','loungeChair','loungeChairRelax','loungeSofaOttoman','tableCoffee','tableCoffeeSquare',
    'sideTable','sideTableDrawers','bookcaseOpen','bookcaseOpenLow','bookcaseClosedWide','cabinetTelevisionDoors','books','pillow','pillowBlue',
    'pillowBlueLong','pottedPlant','plantSmall1','plantSmall2','plantSmall3','lampRoundFloor','lampRoundTable','rugRectangle','rugRound',
    'radio','televisionVintage','televisionModern','speakerSmall','cardboardBoxClosed','wallWindow','wallWindowSlide','wall','floorFull','doorwayOpen'];
const inventory=[];
for (const model of models) {
    const asset_path=`project://AI Content/Kenney_Furniture_Kit/${model}.alasset`;
    let existing=await Rpc('asset.query',{path_prefix:asset_path,limit:10});
    if (!existing.data?.items?.some(x=>x.path===asset_path)) {
        const imported=await Rpc('asset.import',{source_path:`I:/Downloads/AiluEngine_Free_3D_Assets/Kenney_Furniture_Kit/Models/FBX format/${model}.fbx`,
            destination_dir:'project://AI Content/Kenney_Furniture_Kit'});
        if(!imported.success) throw Error(JSON.stringify(imported));
    }
    const bounds=await Rpc('asset.get_bounds',{asset_path});
    inventory.push({model,asset_path,bounds:bounds.data});
    console.log(model,JSON.stringify(bounds.data));
    await fs.writeFile(`${evidence}/inventory.json`,JSON.stringify(inventory,null,2));
}
