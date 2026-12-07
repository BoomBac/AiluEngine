import fs from 'node:fs';
import readline from 'node:readline';
import {evidence} from './rpc.mjs';
const session='C:/Users/BoomBac/.codex/sessions/2026/12/03/rollout-2026-12-03T22-24-51-01a23c4b-354d-7db3-a6c3-989436921b16.jsonl';
const roots=[evidence,'F:/AiluEngine/TestArtifacts/fbx_submesh_bounds_20261203/render_validation'];
async function Lines(path,consume) {
    if(!fs.existsSync(path)) return;
    for await(const line of readline.createInterface({input:fs.createReadStream(path)})) {
        if(line.trim()) consume(JSON.parse(line));
    }
}
const calls=[],requests=[],transport_failures=[],token_events=[],host_calls=[];
for(const root of roots) {
    await Lines(`${root}/calls.jsonl`,x=>calls.push({...x,log_root:root}));
    await Lines(`${root}/requests.jsonl`,x=>requests.push({...x,log_root:root}));
    await Lines(`${root}/transport_failures.jsonl`,x=>transport_failures.push({...x,log_root:root}));
}
await Lines(session,x=>{
    if(x.type==='event_msg' && x.payload?.type==='token_count' && x.payload.info) token_events.push({time:x.timestamp,...x.payload.info});
    if(x.type==='response_item' && ['function_call','custom_tool_call'].includes(x.payload?.type))
        host_calls.push({time:x.timestamp,name:x.payload.name,type:x.payload.type});
});
const end=new Date().toISOString();
const phases=[['预检与素材导入','2026-12-03T14:27:24.671Z','2026-12-03T14:36:50.819Z'],
    ['首次结构搭建','2026-12-03T14:36:50.819Z','2026-12-03T14:49:23.574Z'],
    ['用户要求的崩溃诊断','2026-12-03T14:49:23.574Z','2026-12-03T15:06:30.975Z'],
    ['用户授权的索引包围盒修复与验证','2026-12-03T15:06:30.975Z','2026-12-03T15:27:39.572Z'],
    ['恢复至首次完整搭建','2026-12-03T15:27:39.572Z','2026-12-03T15:29:45.000Z'],
    ['美术迭代、重开验收与交付','2026-12-03T15:29:45.000Z',end]];
const methods={};
for(const call of calls) {
    const row=methods[call.method] ||= {responses:0,failed:0,total_ms:0};
    row.responses++;row.failed+=Number(!call.result.success);row.total_ms+=call.elapsed_ms;
}
function UsageAt(time) {
    return token_events.filter(x=>x.time<=time).at(-1)?.total_token_usage?.total_tokens || 0;
}
const result={generated_utc:end,scope:'Public RPC logs from living-room authoring and the separate requested FBX regression; host calls from this chat log.',
    phases:phases.map(([name,start,finish])=>({name,start_utc:start,end_utc:finish,elapsed_minutes:(Date.parse(finish)-Date.parse(start))/60000,
        rpc_responses:calls.filter(x=>x.time>=start && x.time<finish).length,
        host_tool_calls:host_calls.filter(x=>x.time>=start && x.time<finish).length,
        recorded_total_token_delta:UsageAt(finish)-UsageAt(start)})),
    rpc:{responses:calls.length,success:calls.filter(x=>x.result.success).length,failed:calls.filter(x=>!x.result.success).length,
        attempts_including_retries:requests.length,transport_failures:transport_failures.length,
        transaction_operations:calls.filter(x=>x.method==='editor.apply_transaction' && x.result.success)
            .reduce((sum,x)=>sum+(x.args.operations?.length || 0),0),methods},
    failures:calls.filter(x=>!x.result.success).map(x=>({time:x.time,method:x.method,error:x.result.error})),transport_failures,
    host_tool_calls:host_calls.length,available_tokens:token_events.at(-1) || null,
    scene:JSON.parse(fs.readFileSync(`${evidence}/reopen_result.json`,'utf8')),
    notes:['Elapsed times include user pauses, approval recovery, inspection and tool latency; they are not CPU execution times.',
        'Token counters are cumulative chat telemetry, include cached repeated input, and are not a billing estimate. Phase deltas use nearest preceding records.',
        'Host tool-call totals count outer tool invocations; script RPCs and transaction operations are separate counts.']};
fs.writeFileSync(`${evidence}/metrics.json`,JSON.stringify(result,null,2));
console.log(JSON.stringify({phases:result.phases,rpc:result.rpc,host_tool_calls:result.host_tool_calls,available_tokens:result.available_tokens},null,2));
