import {Call} from './common.mjs';
const imported=await Call('asset.import',{source_path:'I:/Downloads/AiluEngine_Free_3D_Assets/Kenney_Furniture_Kit/Models/FBX format/rugRectangle.fbx',
    destination_dir:`project://AI Content/SunroomStories/Diagnostics/FreshRug_${Date.now()}`});
console.log('imported',imported.primary_asset);
console.log(await Call('scene.create',{scene_path:`project://AI Content/SunroomStories/Diagnostics/FreshRugScene_${Date.now()}.almap`}));
console.log(await Call('scene.instantiate_asset',{asset_guid:imported.primary_asset.asset_guid,name:'Diagnostic freshly imported rug'}));
await new Promise(resolve=>setTimeout(resolve,2500));
console.log(await Call('editor.get_state'));
