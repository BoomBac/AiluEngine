import fs from 'node:fs/promises';
import {Call,Set,Yaw,Capture,evidence} from './common.mjs';
const inventory=JSON.parse(await fs.readFile(`${evidence}/inventory.json`,'utf8'));
const materials=JSON.parse(await fs.readFile(`${evidence}/materials.json`,'utf8'));
const entities=JSON.parse(await fs.readFile(`${evidence}/entities.json`,'utf8'));
const query=await Call('scene.query_entities',{limit:256});
const by_name=new Map(query.items.map(row=>[row.name,row.entity_guid]));
const guid=name=>{const value=by_name.get(name);if(!value)throw Error(`Missing ${name}`);return value;};
const added=[];
function Rotate(v,q) {
    const [x,y,z,w]=q,[a,b,c]=v;
    const tx=2*(y*c-z*b),ty=2*(z*a-x*c),tz=2*(x*b-y*a);
    return [a+w*tx+y*tz-z*ty,b+w*ty+z*tx-x*tz,c+w*tz+x*ty-y*tx];
}
async function Transform(entity,position,rotation,scale) {
    const operations=Object.entries({'_position':position,'_rotation':rotation,'_scale':scale}).map(([field,value])=>({
        operation:'scene.set_property',arguments:{target:{entity_guid:entity,component_type:'Ailu.ECS.TransformComponent'},
            property_path:`_local_transform.${field}`,value}}));
    await Call('editor.apply_transaction',{operations});
}
async function Place(name,model,x,z,bottom,scale,rotation=Yaw(0)) {
    const item=inventory.find(row=>row.model===model),b=item.bounds;
    const scales=Array.isArray(scale)?scale:[scale,scale,scale];
    const center=Rotate(b.center.map((v,i)=>v*scales[i]),rotation);
    let minimum=Infinity;
    for(const xx of [b.min[0],b.max[0]]) for(const yy of [b.min[1],b.max[1]]) for(const zz of [b.min[2],b.max[2]]) {
        minimum=Math.min(minimum,Rotate([xx*scales[0],yy*scales[1],zz*scales[2]],rotation)[1]);
    }
    await Transform(guid(name),[x-center[0],bottom-minimum,z-center[2]],rotation,scales);
}
async function Material(name,color,roughness=0.75) {
    const path=`project://AI Content/SunroomStories/Materials/${name}.alasset`;
    const existing=await Call('asset.query',{path_prefix:path,limit:1});
    const asset=existing.items[0] || await Call('asset.create',{kind:'material',asset_path:path,
        shader_path:'engine://Shaders/hlsl/defered_standard_lit.alasset'});
    await Call('asset.set_property',{asset_guid:asset.asset_guid,property_path:'_AlbedoValue',value:color});
    await Call('asset.set_property',{asset_guid:asset.asset_guid,property_path:'_RoughnessValue',value:roughness});
    await Call('asset.save',{asset_guid:asset.asset_guid});
    return asset.asset_guid;
}
async function Recolor(path,color,roughness=0.8) {
    const asset=await Call('asset.inspect',{asset_path:`project://AI Content/Kenney_Furniture_Kit/${path}.alasset`});
    await Call('asset.set_property',{asset_guid:asset.asset_guid,property_path:'_AlbedoValue',value:color});
    await Call('asset.set_property',{asset_guid:asset.asset_guid,property_path:'_RoughnessValue',value:roughness});
    await Call('asset.save',{asset_guid:asset.asset_guid});
}
async function Box(name,center,size,mat) {
    let entity=by_name.get(name);
    const item=inventory.find(row=>row.model==='floorFull'), b=item.bounds;
    const scale=size.map((value,i)=>value/b.size[i]);
    const position=center.map((value,i)=>value-b.center[i]*scale[i]);
    if(!entity) {
        const result=await Call('scene.instantiate_asset',{asset_path:item.asset_path,name,position,scale});
        entity=result.entity_guid;by_name.set(name,entity);added.push({name,guid:entity});
    }
    await Transform(entity,position,Yaw(0),scale);
    await Set(entity,'StaticMeshComponent','_material_guids',[mat]);
    return entity;
}
async function Actor(name,actor_id,center,size,mat,rotation=Yaw(0)) {
    let entity=by_name.get(name);
    if(!entity) {
        const result=await Call('scene.spawn_actor',{actor_id,name});
        entity=result.entity_guid;by_name.set(name,entity);added.push({name,guid:entity});
    }
    await Transform(entity,[0,0,0],Yaw(0),[1,1,1]);
    const result=await Call('scene.get_bounds',{entity_guid:entity});
    const row=result.items?.[0] || result.results?.[0] || result;
    const b=row.bounds || row;
    if(!b.size || !b.center) throw Error(`Unexpected actor bounds: ${JSON.stringify(result)}`);
    const scale=size.map((value,i)=>value/b.size[i]);
    const offset=Rotate(b.center.map((value,i)=>value*scale[i]),rotation);
    await Transform(entity,center.map((value,i)=>value-offset[i]),rotation,scale);
    const inspected=await Call('scene.inspect_entity',{entity_guid:entity,include_properties:true,include_components:true});
    const count=inspected.components.find(x=>x.type==='Ailu.ECS.StaticMeshComponent').properties.submesh_count;
    await Set(entity,'StaticMeshComponent','_material_guids',Array(count).fill(mat));
}
// A coherent, quieter palette after reviewing the first complete render.
await Recolor('rugRectangle_MAT_carpetDarker',[0.19,0.28,0.22,1]);
await Recolor('rugRound_MAT_carpet',[0.48,0.39,0.26,1]);
await Recolor('rugRound_MAT_carpetDarker',[0.24,0.31,0.22,1]);
for(const name of ['tableCoffee','bookcaseOpen','bookcaseOpenLow','loungeSofa','loungeChairRelax'])
    await Recolor(`${name}_MAT_wood`,[0.34,0.20,0.095,1]);
await Recolor('Combined/cabinetTelevisionDoors_MAT_wood',[0.34,0.20,0.095,1]);
await Recolor('Combined/pottedPlant_MAT_plant',[0.10,0.24,0.14,1]);
await Recolor('Combined/pottedPlant_MAT_wood',[0.48,0.24,0.12,1]);
await Recolor('Combined/pottedPlant_MAT_woodDark',[0.21,0.115,0.06,1]);
// Reading-side storage is visible and accessible instead of being hidden behind the sofa.
await Place('Low open bookcase','bookcaseOpenLow',-3.28,-2.1,0,0.20,Yaw(-90));
await Place('Bookcase | collected books #6','books',-3.20,-2.26,0.12,0.20,Yaw(-90));
await Place('Bookcase | collected books #7','books',-3.20,-1.95,0.12,0.20,Yaw(-78));
await Place('Bookcase | collected books #8','books',-3.20,-2.13,0.47,0.20,Yaw(-90));
await Place('Low shelf | woven box','cardboardBoxClosed',-3.23,-2.35,0.12,0.09,Yaw(-90));
// Read real horizontal shelf surfaces, excluding every unrelated scene entity.
const support_report=[];
for(const [shelf_name,point,book_names] of [
    ['Tall open bookcase',[-2.6,2.48],['Bookcase | collected books','Bookcase | collected books #2','Bookcase | collected books #3',
        'Bookcase | collected books #4','Bookcase | collected books #5']],
    ['Low open bookcase',[-3.2,-2.1],['Bookcase | collected books #6','Bookcase | collected books #7','Bookcase | collected books #8']]
]) {
    const except=[...by_name.values()].filter(value=>value!==guid(shelf_name));
    let height=2.6;const levels=[];
    for(let step=0;step<16;step++) {
        const hit=await Call('scene.raycast',{origin:[point[0],height,point[1]],direction:[0,-1,0],max_distance:4,exclude_entity_guids:except});
        if(!hit.hit) break;
        if(hit.geometric_normal?.[1]>0.9) levels.push(hit.position[1]);
        height=hit.position[1]-0.003;
    }
    for(const name of book_names) {
        const old=entities.find(row=>row.name===name);
        const is_low=shelf_name==='Low open bookcase';
        const desired=old.bottom;
        const level=levels.reduce((best,value)=>Math.abs(value-desired)<Math.abs(best-desired)?value:best,levels[0]);
        if(!Number.isFinite(level)) throw Error('No shelf support surfaces');
        const low_positions={'Bookcase | collected books #6':[-3.20,-2.26,-90],'Bookcase | collected books #7':[-3.20,-1.95,-78],
            'Bookcase | collected books #8':[-3.20,-2.13,-90]};
        const [x,z,yaw]=is_low?low_positions[name]:[old.center[0],old.center[1],old.yaw];
        await Place(name,'books',x,z,level+0.001,0.20,Yaw(yaw));
        support_report.push({name,shelf_name,levels,bottom:level+0.001});
    }
}
await fs.writeFile(`${evidence}/shelf_supports.json`,JSON.stringify(support_report,null,2));
// A flat reading stack, tray and a ceramic mug use measured support heights.
await Place('Coffee table | three books','books',-1.04,0.42,0.584,[0.19,0.19,0.07],[Math.SQRT1_2,0,0,Math.SQRT1_2]);
const ceramic=await Material('ceramic_cream',[0.78,0.72,0.58,1],0.3);
const coffee=await Material('coffee',[0.032,0.012,0.005,1],0.2);
await Box('Tea tray | base',[-0.35,0.596,0.10],[0.44,0.024,0.29],materials.oak);
for(const z of [-0.04,0.24]) await Box('Tea tray | long rim '+z,[-0.35,0.616,z],[0.44,0.016,0.012],materials.oak_light);
for(const x of [-0.565,-0.135]) await Box('Tea tray | short rim '+x,[x,0.616,0.10],[0.012,0.016,0.27],materials.oak_light);
await Actor('Morning coffee | ceramic cup','basic.cylinder',[-0.38,0.670,0.10],[0.11,0.12,0.11],ceramic);
await Actor('Morning coffee | surface','basic.cylinder',[-0.38,0.731,0.10],[0.085,0.002,0.085],coffee);
await Actor('Morning coffee | handle','basic.torus',[-0.31,0.674,0.10],[0.08,0.022,0.08],ceramic,[Math.SQRT1_2,0,0,Math.SQRT1_2]);
await fs.writeFile(`${evidence}/decor_entities.json`,JSON.stringify(added,null,2));
const camera=guid('Sunroom Stories | Hero Camera');
await Set(camera,'CCamera','_camera._near_clip',0.08);
await Set(camera,'CCamera','_camera._far_clip',100);
await Call('scene.save');
await new Promise(resolve=>setTimeout(resolve,1500));
await Capture('05_polished_camera',1920,1200,{view_kind:'camera',camera_guid:camera});
console.log('polish complete',added.length);
