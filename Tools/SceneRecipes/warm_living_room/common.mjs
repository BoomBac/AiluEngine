import fs from 'node:fs/promises';
import {Rpc,evidence} from './rpc.mjs';
export {evidence};
export async function Call(method,args={}) {
    const result=await Rpc(method,args);
    if(!result.success) throw Error(`${method}: ${JSON.stringify(result.error)}`);
    return result.data;
}
export const Yaw=degrees=>[0,Math.sin(degrees*Math.PI/360),0,Math.cos(degrees*Math.PI/360)];
export async function Set(entity_guid,type,property_path,value) {
    return Call('scene.set_property',{target:{entity_guid,component_type:`Ailu.ECS.${type}`},property_path,value});
}
export async function Capture(name,width=1600,height=1000,view_options={}) {
    const queued=await Call('render.capture_view',{view_kind:'scene',width,height,include_ui:false,run_id:name,...view_options});
    console.log('capture queued',JSON.stringify(queued));
    let status;
    for(let attempt=0;attempt<40;attempt++) {
        await new Promise(resolve=>setTimeout(resolve,500));
        status=await Call('render.capture_view_status',{capture_id:queued.capture_id});
        if(['completed','failed','cancelled'].includes(status.status || status.state)) break;
    }
    await fs.writeFile(`${evidence}/${name}_status.json`,JSON.stringify(status,null,2));
    console.log('capture status',JSON.stringify(status));
    if((status.status || status.state)!=='completed') throw Error('Capture incomplete');
    const result=await Call('render.capture_view_read',{capture_id:queued.capture_id,max_bytes:8388608});
    const data=result.image_base64 || result.base64 || result.png_base64;
    if(data) await fs.writeFile(`${evidence}/${name}.png`,Buffer.from(data,'base64'));
    else { await fs.writeFile(`${evidence}/${name}_read.json`,JSON.stringify(result)); console.log('read keys',Object.keys(result)); }
    return result;
}
