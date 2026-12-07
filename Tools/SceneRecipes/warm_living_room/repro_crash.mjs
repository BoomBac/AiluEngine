import fs from 'node:fs/promises';
import {Call,evidence} from './common.mjs';
await Call('scene.open',{scene_path:'project://AI Content/SunroomStories/SunroomStories.almap'});
console.log('baseline',await Call('editor.get_state'));
await Call('scene.save_as',{scene_path:`project://AI Content/SunroomStories/Diagnostics/CrashRepro_${Date.now()}.almap`,switch_to_new:true});
for(let index=0;index<12;index++) {
    const args={name:`Diagnostic empty entity ${index+1}`};
    await fs.appendFile(`${evidence}/repro_attempts.jsonl`,JSON.stringify({time:new Date().toISOString(),method:'scene.create_entity',args})+'\n');
    console.log('creating diagnostic empty',index+1);
    console.log(await Call('scene.create_entity',args));
}
console.log('after_empty_control',await Call('editor.get_state'));
