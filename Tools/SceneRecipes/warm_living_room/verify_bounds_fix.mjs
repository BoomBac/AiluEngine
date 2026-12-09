import fs from 'node:fs/promises';
import {Call,Set,Capture,evidence} from './common.mjs';
const before=await Call('editor.get_state');
await fs.writeFile(`${evidence}/editor_before.json`,JSON.stringify(before,null,2));
const reimported=await Call('asset.reimport',{asset_guid:'6c4dc5b3-dbdb-438b-96f0-3691bb7704ab'});
console.log('reimport',reimported);
const scene_path=`project://AI Content/SunroomStories/Diagnostics/BoundsFixed_${Date.now()}.almap`;
await Call('scene.create',{scene_path});
const rug=await Call('scene.instantiate_asset',{asset_path:'project://AI Content/Kenney_Furniture_Kit/rugRectangle.alasset',
    name:'Bounds regression | original Kenney rug',position:[-1.9625,0,-1.334],scale:[0.25,0.16,0.29]});
await Call('scene.spawn_actor',{actor_id:'basic.plane',name:'Regression floor',position:[0,-0.025,0],scale:[6,1,6]});
const sun=await Call('scene.spawn_actor',{actor_id:'light.directional',name:'Regression sunlight'});
await Set(sun.entity_guid,'LightComponent','_light._intensity',2);
const pitch=35*Math.PI/360,yaw=35*Math.PI/360;
await Set(sun.entity_guid,'TransformComponent','_local_transform._rotation',
    [Math.sin(pitch)*Math.cos(yaw),Math.cos(pitch)*Math.sin(yaw),-Math.sin(pitch)*Math.sin(yaw),Math.cos(pitch)*Math.cos(yaw)]);
await Call('editor.set_scene_camera',{position:[4,4,-5.5],pitch_degrees:30,yaw_degrees:-36,fov_degrees:44,aa_mode:2,reset_history:true});
await new Promise(resolve=>setTimeout(resolve,2500));
await Capture('rug_fixed_before_reload',1280,800);
await Call('scene.save');
await Call('scene.open',{scene_path:'project://scene/empty.almap'});
await Call('scene.open',{scene_path});
await new Promise(resolve=>setTimeout(resolve,2000));
const state=await Call('editor.get_state');
const entity=await Call('scene.inspect_entity',{entity_guid:rug.entity_guid,include_components:true,include_properties:true,include_mesh_summary:true});
await fs.writeFile(`${evidence}/rug_after_reload.json`,JSON.stringify({state,entity},null,2));
await Capture('rug_fixed_after_reload',1280,800);
console.log('saved_reopened',JSON.stringify({scene_path,state,entity}).slice(0,9000));
