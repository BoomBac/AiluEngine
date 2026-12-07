import {Call} from './common.mjs';
console.log(await Call('scene.create',{scene_path:`project://AI Content/SunroomStories/Diagnostics/RugOnly_${Date.now()}.almap`}));
console.log(await Call('scene.instantiate_asset',{asset_path:'project://AI Content/Kenney_Furniture_Kit/rugRectangle.alasset',
    name:'Diagnostic rug only',position:[0,0,0],scale:[0.25,0.16,0.29]}));
await new Promise(resolve=>setTimeout(resolve,2500));
console.log(await Call('editor.get_state'));
