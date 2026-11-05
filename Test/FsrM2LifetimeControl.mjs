import {Rpc, Write, Delay} from './TaaEditorAcceptanceClient.mjs';

const camera = await Rpc('editor.get_scene_camera');
Write('original_camera.json', camera);
await Rpc('editor.set_scene_camera', {fsr_enabled: false});
await Delay(3000);
const active_camera = await Rpc('editor.get_scene_camera');
Write('off_camera.json', active_camera);
if (active_camera.fsr_enabled || active_camera.fsr_active) throw Error('The control process must never dispatch FSR');
Write('state.json', await Rpc('editor.get_state'));
Write('completed.json', {scope: 'FSR-off independent process shutdown/leak control'});
