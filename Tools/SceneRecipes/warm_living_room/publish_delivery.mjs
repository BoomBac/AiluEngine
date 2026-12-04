import fs from 'node:fs/promises';
import {evidence} from './rpc.mjs';
const metrics=JSON.parse(await fs.readFile(`${evidence}/metrics.json`,'utf8'));
const format=n=>n.toLocaleString('en-US');
const local=value=>new Intl.DateTimeFormat('zh-CN',{timeZone:'Asia/Hong_Kong',month:'2-digit',day:'2-digit',hour:'2-digit',minute:'2-digit',
    hourCycle:'h23'}).format(new Date(value));
const counts=['原场景 7 / 新场景 0','40 已保存检查点','40 主场景检查点','40 主场景检查点','98','125'];
const asset_counts=[137,149,149,149,149,152];
const rows=metrics.phases.map((x,i)=>`| ${x.name} | ${local(x.start_utc)}–${local(x.end_utc)} | ${x.elapsed_minutes.toFixed(2)} | `+
    `${x.rpc_responses} | ${x.host_tool_calls} | ${counts[i]} | ${asset_counts[i]} | ${format(x.recorded_total_token_delta)} |`).join('\n');
const usage=metrics.available_tokens.total_token_usage;
const total_minutes=metrics.phases.reduce((sum,x)=>sum+x.elapsed_minutes,0);
const section=`统计快照：${local(metrics.generated_utc)}，Asia/Hong_Kong；从首个预检 RPC 起约 ${total_minutes.toFixed(2)} 分钟。

| 阶段 | 本地时间 | 分钟 | RPC 响应 | 外层工具 | 主场景实体检查点 | 创作网格/材质资产 | 记录到的 Token 增量 |
| --- | --- | ---: | ---: | ---: | --- | ---: | ---: |
${rows}

总计 **${format(metrics.rpc.responses)} 个公开 RPC 响应**：成功 ${format(metrics.rpc.success)}、明确失败 ${metrics.rpc.failed}；
请求日志含重试共 ${format(metrics.rpc.attempts_including_retries)} 条，传输失败记录 ${metrics.rpc.transport_failures} 条。
成功事务中包含 ${metrics.rpc.transaction_operations} 个操作；外层工具调用快照为 ${metrics.host_tool_calls} 次。
正式成品为 125 实体、25 个不同网格、58 个不同材质；导入资产 137、自建材质 15，另有正式场景文件。

最近可获取的聊天计量（${local(metrics.available_tokens.time)}）：输入 ${format(usage.input_tokens)}，其中缓存输入 ${format(usage.cached_input_tokens)}；
输出 ${format(usage.output_tokens)}（其中 reasoning ${format(usage.reasoning_output_tokens)}，已包含在输出内）；累计 total ${format(usage.total_tokens)}。
未缓存输入差值为 ${format(usage.input_tokens-usage.cached_input_tokens)}。`;
const report_url=new URL('./README.md',import.meta.url);
let report=await fs.readFile(report_url,'utf8');
report=report.replace(/<!-- METRICS -->[\s\S]*?<!-- END_METRICS -->|<!-- METRICS -->/,
    `<!-- METRICS -->\n${section}\n<!-- END_METRICS -->`);
await fs.writeFile(report_url,report);
await fs.writeFile(`${evidence}/DELIVERY.md`,report);
await fs.mkdir(`${evidence}/Recipe`,{recursive:true});
for(const name of ['README.md','rpc.mjs','common.mjs','scene_recipe.json','replay.mjs','validate.mjs','verify_replay.mjs','layout_audit.mjs',
    'export_recipe.mjs','import.mjs','setup.mjs','build.mjs','iterate.mjs','polish.mjs','finish_and_capture.mjs','final_adjustments.mjs']) {
    await fs.copyFile(new URL(`./${name}`,import.meta.url),`${evidence}/Recipe/${name}`);
}
for(const name of ['01_first_complete.png','final_panorama.png','final_overhead.png','final_interior.png','final_reading_corner.png',
    'final_coffee_detail.png','reopen_result.json','replay_result.json','metrics.json','layout_audit.json']) {
    await fs.access(`${evidence}/${name}`);
}
console.log('Delivery report and Recipe copied; all required evidence files present.');
