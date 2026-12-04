import net from 'node:net';
import fs from 'node:fs/promises';
export const project = 'F:/AiluEngine/AiluTestProj';
export const evidence = process.env.AILU_SCENE_EVIDENCE_DIR || 'F:/AiluEngine/TestArtifacts/warm_living_room_20261203';
export async function Rpc(method, args = {}, retry = 0) {
    await fs.mkdir(evidence, {recursive: true});
    const session = JSON.parse(await fs.readFile(`${project}/.ailu/editor_session.json`, 'utf8'));
    const pipe_name = process.env.AILU_EDITOR_PIPE || session.pipe_name;
    const start = Date.now();
    await fs.appendFile(`${evidence}/requests.jsonl`,JSON.stringify({time:new Date().toISOString(),method,args,retry})+'\n');
    let result;
    try {
        result = await new Promise((resolve, reject) => {
        const socket = net.createConnection(pipe_name);
        let buffer = Buffer.alloc(0);
        socket.setTimeout(90000);
        socket.on('timeout', () => { socket.destroy(); reject(Error(`Timeout: ${method}`)); });
        socket.on('error', reject);
        socket.on('close', () => { if (buffer.length < 4 || buffer.length < 4 + buffer.readUInt32LE()) reject(Error(`Connection closed: ${method}`)); });
        socket.on('connect', () => {
            const body = Buffer.from(JSON.stringify({request_id: Date.now(), method, arguments: args,
                context: {caller: 'warm_living_room_authoring', interactive: false}}));
            const header = Buffer.alloc(4);
            header.writeUInt32LE(body.length);
            socket.write(Buffer.concat([header, body]));
        });
        socket.on('data', data => {
            buffer = Buffer.concat([buffer, data]);
            if (buffer.length >= 4 && buffer.length >= 4 + buffer.readUInt32LE()) {
                socket.end();
                resolve(JSON.parse(buffer.subarray(4, 4 + buffer.readUInt32LE()).toString()));
            }
        });
        });
    } catch (error) {
        if (['ENOENT','EBUSY'].includes(error.code) && retry < 5) {
            await new Promise(resolve => setTimeout(resolve, 300 * (retry + 1)));
            return Rpc(method, args, retry + 1);
        }
        await fs.appendFile(`${evidence}/transport_failures.jsonl`,JSON.stringify({time:new Date().toISOString(),method,args,error:String(error)})+'\n');
        throw error;
    }
    await fs.appendFile(`${evidence}/calls.jsonl`, JSON.stringify({time: new Date().toISOString(), method, args, elapsed_ms: Date.now()-start, result})+'\n');
    return result;
}
if (process.argv[1]?.endsWith('rpc.mjs')) {
    const result = await Rpc(process.argv[2] || 'editor.get_state', JSON.parse(process.argv[3] || '{}'));
    console.log(JSON.stringify(result, null, 2));
}
