import fs from 'node:fs/promises';
import {Call,Set,Yaw,Capture,evidence} from './common.mjs';
const inventory=JSON.parse(await fs.readFile(`${evidence}/inventory.json`,'utf8'));
const mats=JSON.parse(await fs.readFile(`${evidence}/materials.json`,'utf8'));
const entities=[];
const scene_state=await Call('editor.get_state');
if(!['Sunroom Stories','SunroomStories'].includes(scene_state.scene_name)) await Call('scene.open',{scene_path:'project://AI Content/SunroomStories/SunroomStories.almap'});
const existing=await Call('scene.query_entities',{limit:256});
const by_name=new Map(existing.items.map(x=>[x.name,x.entity_guid]));
const name_counts=new Map();
function Unique(name) {const n=(name_counts.get(name)||0)+1;name_counts.set(name,n);return n===1?name:`${name} #${n}`;}
async function Instantiate(args) {
    const document=JSON.parse(await fs.readFile(`F:/AiluEngine/AiluTestProj/Assets/${args.asset_path.slice('project://'.length)}`,'utf8'));
    const operations=[{operation:'scene.create_entity',temporary_id:'new',arguments:{name:args.name}},
        {operation:'scene.add_component',arguments:{entity_guid:'$new',component_type:'Ailu.ECS.StaticMeshComponent'}}];
    for(const [type,path,value] of [['TransformComponent','_local_transform._position',args.position],
        ['TransformComponent','_local_transform._rotation',args.rotation||[0,0,0,1]],['TransformComponent','_local_transform._scale',args.scale],
        ['StaticMeshComponent','_mesh_guid',document._header._guid],['StaticMeshComponent','_material_guids',document._materials]]) {
        operations.push({operation:'scene.set_property',arguments:{target:{entity_guid:'$new',component_type:`Ailu.ECS.${type}`},property_path:path,value}});
    }
    const result=await Call('editor.apply_transaction',{operations});
    return {entity_guid:result.temporary_ids.new};
}
async function Record(name,data,design) {
    const guid=data.root_entity_guid || data.entity_guid;
    if(!guid) throw Error(`Missing root GUID: ${JSON.stringify(data)}`);
    entities.push({name,guid,...design});
    await fs.writeFile(`${evidence}/entities.json`,JSON.stringify(entities,null,2));
    if(entities.length%8===0) await Call('scene.save');
    return guid;
}
async function Furniture(name,model,x,z,scale=0.24,yaw=0,bottom=0) {
    name=Unique(name);
    if(by_name.has(name)) return Record(name,{entity_guid:by_name.get(name)},{model,center:[x,z],bottom,scale,yaw});
    const item=inventory.find(x=>x.model===model), b=item.bounds;
    const scales=Array.isArray(scale)?scale:[scale,scale,scale];
    const angle=yaw*Math.PI/180;
    const cx=b.center[0]*scales[0],cz=b.center[2]*scales[2];
    const position=[x-cx*Math.cos(angle)-cz*Math.sin(angle),bottom-b.min[1]*scales[1],z+cx*Math.sin(angle)-cz*Math.cos(angle)];
    const data=await Instantiate({asset_path:item.asset_path,name,position,scale:scales,rotation:Yaw(yaw)});
    return Record(name,data,{model,center:[x,z],bottom,scale:scales,yaw});
}
async function Box(name,center,size,material) {
    name=Unique(name);
    if(by_name.has(name)) {
        const guid=by_name.get(name);
        await Set(guid,'StaticMeshComponent','_material_guids',[mats[material]]);
        return Record(name,{entity_guid:guid},{center,size,material});
    }
    const floor=inventory.find(x=>x.model==='floorFull');
    const scale=size.map((v,i)=>v/floor.bounds.size[i]);
    const position=center.map((v,i)=>v-floor.bounds.center[i]*scale[i]);
    const data=await Instantiate({asset_path:floor.asset_path,name,position,scale});
    const guid=await Record(name,data,{center,size,material});
    await Set(guid,'StaticMeshComponent','_material_guids',[mats[material]]);
    return guid;
}
async function Empty(name,type,properties={}) {
    name=Unique(name);
    let data;
    if(by_name.has(name)) data={entity_guid:by_name.get(name)};
    else {
        const result=await Call('editor.apply_transaction',{operations:[
            {operation:'scene.create_entity',temporary_id:'new',arguments:{name}},
            {operation:'scene.add_component',arguments:{entity_guid:'$new',component_type:`Ailu.ECS.${type}`}}
        ]});
        data={entity_guid:result.temporary_ids.new};
    }
    const guid=await Record(name,data,{type});
    for(const [path,value] of Object.entries(properties)) await Set(guid,type,path,value);
    return guid;
}
function Rotation(pitch,yaw) {
    const p=pitch*Math.PI/360,y=yaw*Math.PI/360;
    return [Math.sin(p)*Math.cos(y),Math.cos(p)*Math.sin(y),-Math.sin(p)*Math.sin(y),Math.cos(p)*Math.cos(y)];
}
// Architecture: a roofless corner room keeps all four functional zones readable.
await Box('01 | Floating oak foundation',[0,-0.19,0],[7.52,0.3,6.12],'ink');
for(let row=0;row<24;row++) await Box(`Oak floorboard ${String(row+1).padStart(2,'0')}`,[0,-0.022,-2.875+row*0.25],
    [7.2,0.044,0.246],['oak_light','oak_mid','oak_light','oak'][row%4]);
await Box('Back wall | warm plaster',[0,1.6,3.06],[7.52,3.2,0.22],'plaster');
// A large real opening admits directional daylight; no opaque glass proxy in the opening.
await Box('Window wall | sill band',[-3.71,0.46,0],[0.22,0.92,6.12],'plaster');
await Box('Window wall | upper header',[-3.71,2.99,0],[0.22,0.42,6.12],'plaster');
await Box('Window wall | front pier',[-3.71,1.85,-2.58],[0.22,1.86,0.96],'plaster');
await Box('Window wall | back pier',[-3.71,1.85,2.53],[0.22,1.86,1.06],'plaster');
await Box('Deep oak window seat sill',[-3.54,0.96,-0.05],[0.52,0.12,4.18],'oak_light');
for(const z of [-2.10,-0.05,2.0]) await Box('Window | vertical mullion',[-3.66,1.88,z],[0.14,1.88,0.075],'trim');
for(const y of [1.0,1.98,2.8]) await Box('Window | horizontal rail',[-3.66,y,-0.05],[0.14,0.065,4.18],'trim');
await Box('Back skirting',[0,0.08,2.91],[7.2,0.16,0.08],'trim');
await Box('Window skirting',[-3.56,0.08,0],[0.08,0.16,5.86],'trim');
await Box('Back picture rail',[0,2.93,2.91],[7.2,0.055,0.055],'trim');
// Low sage wainscot gives the corner architectural weight.
await Box('Sage wainscot | back',[0,0.43,2.905],[7.2,0.65,0.035],'sage');
await Box('Wainscot cap',[0,0.78,2.87],[7.2,0.065,0.11],'oak_light');
// Main seating and reading: all placement uses each mesh's measured local bounds.
await Furniture('02 | Sage two-seat sofa','loungeSofa',-0.65,1.88,0.25);
await Furniture('Living rug | woven oat','rugRectangle',-0.45,0.48,[0.25,0.16,0.29],0,0.002);
await Furniture('Coffee table | solid oak','tableCoffee',-0.65,0.42,0.245,0,0.018);
await Furniture('Conversation armchair','loungeChair',1.47,-0.05,0.245,65);
await Furniture('03 | Window reading chair','loungeChairRelax',-2.61,-0.75,0.215,-65);
await Furniture('Reading ottoman','loungeSofaOttoman',-1.75,-1.36,0.16,-65);
await Furniture('Reading round rug','rugRound',-2.44,-1.02,[0.205,0.12,0.205],0,0.002);
await Furniture('Reading floor lamp','lampRoundFloor',-3.02,0.25,0.225,0);
await Furniture('Sofa side cabinet','sideTableDrawers',1.13,1.98,0.19,0);
await Furniture('Table lamp on cabinet','lampRoundTable',1.36,2.03,0.18,0,0.731);
await Furniture('04 | Oak record console','cabinetTelevisionDoors',2.38,2.45,0.22,0);
await Furniture('Record console | radio','radio',2.25,2.42,0.19,0,0.682);
await Furniture('Record console | succulent','plantSmall3',2.95,2.39,0.28,0,0.682);
await Furniture('Tall open bookcase','bookcaseOpen',-2.60,2.55,0.24,0);
await Furniture('Low open bookcase','bookcaseOpenLow',-1.67,2.55,0.20,0);
await Furniture('Corner statement plant','pottedPlant',-3.05,1.82,0.27,10);
await Furniture('Front right plant','pottedPlant',2.95,-2.02,0.25,-15);
await Furniture('Sill succulent A','plantSmall1',-3.49,-1.62,0.22,0,1.02);
await Furniture('Sill succulent B','plantSmall2',-3.49,1.46,0.27,20,1.02);
await Furniture('Sofa pillow | rust','pillow',-1.43,1.72,0.16,-8,0.575);
await Furniture('Sofa pillow | blue','pillowBlue',0.10,1.77,0.18,8,0.575);
await Furniture('Coffee table | three books','books',-0.91,0.42,0.18,15,0.5835);
await Furniture('Coffee table | small succulent','plantSmall2',-0.16,0.57,0.18,0,0.5835);
// Books and storage are deliberately sparse enough to read at a distance.
for(const [x,y,z,yaw] of [[-2.78,0.18,2.49,0],[-2.35,0.18,2.47,8],[-2.75,0.64,2.48,-4],[-2.37,1.10,2.49,7],[-2.72,1.58,2.48,0],
    [-1.83,0.12,2.47,0],[-1.52,0.12,2.47,12],[-1.7,0.47,2.47,0]]) await Furniture('Bookcase | collected books','books',x,z,0.20,yaw,y);
await Furniture('Low shelf | woven box','cardboardBoxClosed',-1.75,2.52,0.14,0,0.44);
await Furniture('Side cabinet | evening reading','books',0.94,1.98,0.14,-10,0.731);
// Gallery wall: physical frames and a restrained geometric triptych, all existing geometry.
for(const [x,w,h] of [[-1.10,0.80,1.10],[-0.15,0.60,0.82],[0.57,0.54,0.72]]) {
    await Box('Gallery | oak frame',[x,2.05,2.875],[w,h,0.065],'oak');
    await Box('Gallery | ivory mount',[x,2.05,2.835],[w-0.065,h-0.065,0.022],'paper');
    await Box('Gallery | sage shape',[x-0.06,2.08,2.817],[(w-0.15)*0.55,h*0.53,0.012],'sage');
    await Box('Gallery | terracotta horizon',[x+0.06,1.83,2.807],[w-0.17,0.105,0.012],'terracotta');
}
await Box('Console gallery frame',[2.35,1.80,2.88],[1.22,0.83,0.06],'oak');
await Box('Console gallery mount',[2.35,1.80,2.84],[1.15,0.76,0.025],'paper');
await Box('Console gallery landscape',[2.35,1.66,2.819],[0.98,0.25,0.015],'sage');
await Box('Console gallery ochre strip',[2.35,1.87,2.816],[0.98,0.09,0.012],'gold');
// Light and persistent scene settings.
const sun=await Empty('05 | Late afternoon sunlight','LightComponent',{'_type':'kDirectional','_light._intensity_unit':'kUnitlessLegacy',
    '_light._intensity':2.6,'_light._light_color':[1,0.87,0.69,1],'_shadow._is_cast_shadow':true,'_light._angular_radius':1.5});
await Set(sun,'TransformComponent','_local_transform._rotation',Rotation(36,65));
const fill=await Empty('Window | soft daylight fill','LightComponent',{'_type':'kArea','_light._intensity_unit':'kUnitlessLegacy',
    '_light._intensity':9,'_light._light_color':[0.77,0.86,1,1],'_light._area_width':3.5,'_light._area_height':2.0,'_light._is_two_side':true});
await Set(fill,'TransformComponent','_local_transform._position',[-3.4,2.15,-0.1]);
await Set(fill,'TransformComponent','_local_transform._rotation',Rotation(0,90));
for(const [name,position,power] of [['Reading lamp glow',[-3.02,1.63,0.25],0.8],['Side lamp glow',[1.36,1.20,2.03],0.35]]) {
    const light=await Empty(name,'LightComponent',{'_type':'kPoint','_light._intensity_unit':'kUnitlessLegacy','_light._intensity':power,
        '_light._light_color':[1,0.65,0.32,1],'_light._range':3.5,'_light._source_radius':0.1,'_shadow._is_cast_shadow':true});
    await Set(light,'TransformComponent','_local_transform._position',position);
}
await Empty('Sky | procedural daylight','EnvironmentComponent',{'_source':'kProceduralSky','_intensity':0.22,'_enable_ibl':true,'_render_sky':true});
await Empty('06 | Warm editorial finish','PostprocessVolumeComponent',{'_is_global':true,'_priority':10,
    '_settings._tone_mapping._mode':'kAgx','_settings._tone_mapping._exposure':1.05,'_settings._tone_mapping._gamma':2.2,
    '_settings._depth_of_field._enabled':false});
const camera=await Empty('Sunroom Stories | Hero Camera','CCamera',{'_camera._anti_aliasing':2,'_camera._fov_h':42,
    'physical_settings.focus_distance_m':9,'physical_settings.exposure_mode':'kLegacyManual'});
await Set(camera,'TransformComponent','_local_transform._position',[6.3,5.2,-8.4]);
await Set(camera,'TransformComponent','_local_transform._rotation',Rotation(24,-37));
await Set(camera,'TagComponent','_tag','MainCamera');
await Call('editor.set_scene_camera',{position:[6.3,5.2,-8.4],pitch_degrees:24,yaw_degrees:-37,fov_degrees:42,aa_mode:2,reset_history:true});
await Call('scene.save');
await Capture('01_first_complete');
console.log('build complete',entities.length);
