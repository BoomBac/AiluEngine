import fs from 'node:fs/promises';
import {Call,Set,Capture,evidence} from './common.mjs';
const state=await Call('editor.get_state');
if(state.scene_guid!=='1f0b3088-8d4d-4055-b73e-d7b42c71e387') throw Error('Open the saved SunroomStories scene before finishing');
const query=await Call('scene.query_entities',{limit:256});
const by_name=new Map(query.items.map(row=>[row.name,row.entity_guid]));
const mats=JSON.parse(await fs.readFile(`${evidence}/materials.json`,'utf8'));
const added=[];
function Rotation(pitch,yaw) {const p=pitch*Math.PI/360,y=yaw*Math.PI/360;return [Math.sin(p)*Math.cos(y),Math.cos(p)*Math.sin(y),
    -Math.sin(p)*Math.sin(y),Math.cos(p)*Math.cos(y)];}
function Rotate(v,q) {const [x,y,z,w]=q,[a,b,c]=v;const tx=2*(y*c-z*b),ty=2*(z*a-x*c),tz=2*(x*b-y*a);
    return [a+w*tx+y*tz-z*ty,b+w*ty+z*tx-x*tz,c+w*tz+x*ty-y*tx];}
async function Transform(entity,position,rotation,scale) {
    const operations=Object.entries({_position:position,_rotation:rotation,_scale:scale}).map(([key,value])=>({operation:'scene.set_property',
        arguments:{target:{entity_guid:entity,component_type:'Ailu.ECS.TransformComponent'},property_path:`_local_transform.${key}`,value}}));
    await Call('editor.apply_transaction',{operations});
}
async function Cylinder(name,center,size,mat,rotation=[0,0,0,1]) {
    let entity=by_name.get(name);
    if(!entity){const row=await Call('scene.spawn_actor',{actor_id:'basic.cylinder',name});entity=row.entity_guid;by_name.set(name,entity);added.push({name,guid:entity});}
    await Transform(entity,[0,0,0],[0,0,0,1],[1,1,1]);
    const result=await Call('scene.get_bounds',{entity_guid:entity});const row=result.items?.[0] || result;const bounds=row.bounds || row;
    const scale=size.map((v,i)=>v/bounds.size[i]), offset=Rotate(bounds.center.map((v,i)=>v*scale[i]),rotation);
    await Transform(entity,center.map((v,i)=>v-offset[i]),rotation,scale);
    const inspected=await Call('scene.inspect_entity',{entity_guid:entity,include_components:true,include_properties:true});
    const count=inspected.components.find(x=>x.type==='Ailu.ECS.StaticMeshComponent').properties.submesh_count;
    await Set(entity,'StaticMeshComponent','_material_guids',Array(count).fill(mat));
}
const linen_path='project://AI Content/SunroomStories/Materials/linen.alasset';
const existing=await Call('asset.query',{path_prefix:linen_path,limit:1});
const linen=existing.items[0] || await Call('asset.create',{kind:'material',asset_path:linen_path,shader_path:'engine://Shaders/hlsl/defered_standard_lit.alasset'});
await Call('asset.set_property',{asset_guid:linen.asset_guid,property_path:'_AlbedoValue',value:[0.55,0.46,0.33,1]});
await Call('asset.set_property',{asset_guid:linen.asset_guid,property_path:'_RoughnessValue',value:1});
await Call('asset.save',{asset_guid:linen.asset_guid});
for(const start of [-2.08,1.61]) for(let fold=0;fold<7;fold++) {
    await Cylinder(`Linen curtains | ${start} | fold ${fold+1}`,[-3.44+(fold%2)*0.022,1.96,start+fold*0.068],[0.078,1.82,0.078],linen.asset_guid);
}
await Cylinder('Window | bronze curtain rod',[-3.44,2.92,-0.05],[0.035,4.4,0.035],mats.gold,[Math.SQRT1_2,0,0,Math.SQRT1_2]);
for(const [path,color] of [['loungeSofaOttoman_MAT_carpet',[0.42,0.24,0.13,1]],['pillow_MAT_carpet',[0.47,0.21,0.09,1]]]) {
    const query=await Call('asset.query',{path_prefix:`project://AI Content/Kenney_Furniture_Kit/${path}.alasset`,limit:1});
    if(query.items.length){const asset_guid=query.items[0].asset_guid;await Call('asset.set_property',{asset_guid,property_path:'_AlbedoValue',value:color});
        await Call('asset.save',{asset_guid});}
}
const hero=by_name.get('Sunroom Stories | Hero Camera');
await Set(by_name.get('05 | Late afternoon sunlight'),'LightComponent','_shadow._constant_bias',0.1);
await Set(by_name.get('05 | Late afternoon sunlight'),'LightComponent','_shadow._slope_bias',0.2);
for(const name of ['Window | soft daylight fill','Reading lamp glow','Side lamp glow'])
    await Set(by_name.get(name),'LightComponent','_shadow._is_cast_shadow',false);
const views=[
    {id:'final_panorama',name:'Sunroom Stories | Hero Camera',guid:hero,position:[6.3,5.2,-8.4],pitch:24,yaw:-37,fov:42},
    {id:'final_overhead',name:'Sunroom Stories | Overhead Camera',position:[0,12,-0.2],pitch:88.7,yaw:0,fov:42},
    {id:'final_interior',name:'Sunroom Stories | Interior Camera',position:[0.1,2.3,-3.7],pitch:16.2,yaw:-6,fov:60},
    {id:'final_reading_corner',name:'Sunroom Stories | Reading Camera',position:[0,2.2,-3.2],pitch:19.3,yaw:-43.3,fov:49},
    {id:'final_coffee_detail',name:'Sunroom Stories | Detail Camera',position:[-0.12,1.45,-1.5],pitch:23.3,yaw:-16.4,fov:42}
];
for(const view of views) {
    view.guid=view.guid || by_name.get(view.name);
    if(!view.guid) {
        const result=await Call('editor.apply_transaction',{operations:[{operation:'scene.create_entity',temporary_id:'camera',arguments:{name:view.name}},
            {operation:'scene.add_component',arguments:{entity_guid:'$camera',component_type:'Ailu.ECS.CCamera'}}]});
        view.guid=result.temporary_ids.camera;added.push({name:view.name,guid:view.guid});
    }
    await Transform(view.guid,view.position,Rotation(view.pitch,view.yaw),[1,1,1]);
    for(const [key,value] of Object.entries({'_camera._type':1,'_camera._near_clip':0.05,'_camera._far_clip':100,'_camera._fov_h':view.fov,
        '_camera._anti_aliasing':2,'physical_settings.exposure_mode':'kLegacyManual'})) await Set(view.guid,'CCamera',key,value);
}
await fs.writeFile(`${evidence}/final_views.json`,JSON.stringify(views,null,2));
await fs.writeFile(`${evidence}/finishing_entities.json`,JSON.stringify(added,null,2));
await Call('scene.save');
for(const view of views) {await Capture(view.id,1920,1200,{view_kind:'camera',camera_guid:view.guid});}
console.log('finished captures',views.length,'added',added.length);
