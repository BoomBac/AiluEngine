import {Call,evidence} from './common.mjs';
import fs from 'node:fs/promises';
await Call('editor.set_scene_camera',{position:[6.3,5.2,-8.4],pitch_degrees:24,yaw_degrees:-37,fov_degrees:42,aa_mode:2,reset_history:true});
await new Promise(resolve=>setTimeout(resolve,1500));
const start=await Call('render.capture_pass',{pass_name:'ToneMapping',resource_name:'ToneMappedColor',camera_ordinal:0,frame_count:2,
    file_prefix:'daylight_review',output_directory:`${evidence}/pass_sky_review`});
console.log('started',JSON.stringify(start));
let status;
for(let i=0;i<40;i++) {
    await new Promise(resolve=>setTimeout(resolve,500));
    status=await Call('render.capture_status');
    if(['completed','failed','cancelled'].includes(status.state || status.status))break;
}
await fs.writeFile(`${evidence}/pass_sky_review_status.json`,JSON.stringify(status,null,2));
console.log('status',JSON.stringify(status));
