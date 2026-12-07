import fs from 'node:fs/promises';
import {Call,evidence} from './common.mjs';
console.log('baseline',await Call('editor.get_state'));
for(let index=0;index<12;index++) {
    const args={actor_id:'basic.cube',name:`Diagnostic cube ${index+1}`,position:[20+index*2,0,0]};
    await fs.appendFile(`${evidence}/repro_attempts.jsonl`,JSON.stringify({time:new Date().toISOString(),method:'scene.spawn_actor',args})+'\n');
    console.log('creating diagnostic cube',index+1);
    console.log(await Call('scene.spawn_actor',args));
}
console.log('after_mesh_control',await Call('editor.get_state'));
