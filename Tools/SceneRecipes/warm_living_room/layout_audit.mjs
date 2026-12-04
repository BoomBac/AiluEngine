import fs from 'node:fs/promises';
import {evidence} from './rpc.mjs';
const snap=JSON.parse(await fs.readFile(`${evidence}/validation_after_reopen.json`,'utf8'));
const names=new Map(snap.entities.items.map(x=>[x.entity_guid,x.name]));
const bounds=new Map(snap.bounds.bounds.map(x=>[names.get(x.entity_guid),x]));
const table=bounds.get('Coffee table | solid oak'),sofa=bounds.get('02 | Sage two-seat sofa');
const chair=bounds.get('Conversation armchair'),side=bounds.get('Sofa side cabinet'),console_bounds=bounds.get('04 | Oak record console');
const foundation=bounds.get('01 | Floating oak foundation');
const floor_names=['02 | Sage two-seat sofa','Conversation armchair','03 | Window reading chair','Reading ottoman','Reading floor lamp',
    'Sofa side cabinet','04 | Oak record console','Tall open bookcase','Low open bookcase','Corner statement plant','Front right plant'];
const report={units:'metres',method:'Fresh CPU world bounds from the saved reopened scene; AABB clearances are conservative for rotated objects.',
    ground_contacts:floor_names.map(name=>({name,bottom:bounds.get(name).min[1]})),
    sofa_size:sofa.size,coffee_table_size:table.size,
    sofa_to_table_gap:sofa.min[2]-table.max[2],table_to_conversation_chair_gap:chair.min[0]-table.max[0],
    side_cabinet_to_console_gap:console_bounds.min[0]-side.max[0],
    chair_to_right_room_edge:3.6-chair.max[0],
    cabinet_to_right_room_edge:3.6-console_bounds.max[0],
    foundation_top:foundation.max[1],floor_top:0,floor_bottom:-0.044,
    tabletop_supports:['Coffee table | three books','Coffee table | small succulent','Tea tray | base']
        .map(name=>({name,bottom:bounds.get(name).min[1],support_top:table.max[1],gap:bounds.get(name).min[1]-table.max[1]})),
    all_mesh_bounds_valid:snap.bounds.bounds.every(x=>x.valid && !x.singular),
    unresolved_slots:snap.geometry.items.flatMap(x=>(x.mesh_data?.material_slots || []).filter(s=>!s.resolved || s.is_fallback))};
await fs.writeFile(`${evidence}/layout_audit.json`,JSON.stringify(report,null,2));
console.log(JSON.stringify(report,null,2));
