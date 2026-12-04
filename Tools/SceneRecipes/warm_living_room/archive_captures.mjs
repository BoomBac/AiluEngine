import fs from 'node:fs/promises';
import path from 'node:path';
import readline from 'node:readline';
import {createReadStream} from 'node:fs';
import {evidence} from './rpc.mjs';
const source_root=path.resolve('F:/AiluEngine/AiluTestProj/Saved/Automation/ViewCapture');
const target_root=path.resolve(`${evidence}/capture_transport`);
const candidates=new Map();
for await(const line of readline.createInterface({input:createReadStream(`${evidence}/calls.jsonl`)})) {
    const row=JSON.parse(line),data=row.result?.data;
    if(row.method!=='render.capture_view_status' || data?.state!=='completed' || !data.output_directory) continue;
    const source=path.dirname(path.resolve(data.output_directory));
    const name=path.basename(source);
    if(path.dirname(source)!==source_root || !/^job_[a-f0-9-]+$/i.test(name)) throw Error(`Unexpected capture source: ${source}`);
    const target=path.resolve(target_root,name);
    if(path.dirname(target)!==target_root) throw Error('Unexpected archive target');
    candidates.set(source,{source,target});
}
await fs.mkdir(target_root,{recursive:true});
const mapping=[];
for(const row of candidates.values()) {
    try {
        await fs.access(row.source);
        await fs.rename(row.source,row.target);
        mapping.push({...row,status:'archived'});
    } catch(error) {
        if(error.code!=='ENOENT') throw error;
        await fs.access(row.target);
        mapping.push({...row,status:'already_archived'});
    }
}
await fs.writeFile(`${evidence}/capture_archive.json`,JSON.stringify(mapping,null,2));
console.log('Archived completed capture jobs:',mapping.length);
