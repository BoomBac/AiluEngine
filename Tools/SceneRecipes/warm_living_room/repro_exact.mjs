import {Call} from './common.mjs';
const state=await Call('editor.get_state');
if(state.scene_name.startsWith('CrashRepro_') || state.scene_name.startsWith('Exact_')) await Call('scene.save');
await Call('scene.open',{scene_path:'project://AI Content/SunroomStories/SunroomStories.almap'});
await Call('scene.save_as',{scene_path:`project://AI Content/SunroomStories/Diagnostics/Exact_${Date.now()}.almap`,switch_to_new:true});
const calls=[
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/floorFull.alasset',name:'Sage wainscot | back',position:[-3.6,0.105,2.8875],scale:[0.72,1.3,0.0035]},
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/floorFull.alasset',name:'Wainscot cap',position:[-3.6,0.7475,2.815],scale:[0.72,0.13,0.011]},
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/loungeSofa.alasset',name:'02 | Sage two-seat sofa',position:[-1.8749999046325683,0,1.3675000119209288],scale:[0.25,0.25,0.25],rotation:[0,0,0,1]},
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/rugRectangle.alasset',name:'Living rug | woven oat',position:[-2.4124999761581423,0.002,-0.8539999723434448],scale:[0.25,0.16,0.29],rotation:[0,0,0,1]},
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/tableCoffee.alasset',name:'Coffee table | solid oak',position:[-0.3302797734737396,0.018,-0.06999999999999995],scale:[0.245,0.245,0.245],rotation:[0,0,0,1]},
    {asset_path:'project://AI Content/Kenney_Furniture_Kit/floorFull.alasset',name:'Coffee table | solid oak top',position:[-1.46,0.535,-0.07],scale:[0.162,0.1,0.098]}
];
for(const args of calls) {
    console.log('attempt',args.name);
    console.log(await Call('scene.instantiate_asset',args));
}
console.log('finished',await Call('editor.get_state'));
