import {Call,Set,Capture,evidence} from './common.mjs';
import fs from 'node:fs/promises';
const query=await Call('scene.query_entities',{name:'Sunroom Stories | Hero Camera',name_match:'exact',limit:1});
const camera=query.items[0].entity_guid;
await Set(camera,'CCamera','_camera._type',1);
await Set(camera,'CCamera','_camera._anti_aliasing',2);
await Capture('04_clean_camera_review',1600,1000,{view_kind:'camera',camera_guid:camera});
await fs.writeFile(`${evidence}/hero_camera.json`,JSON.stringify({guid:camera},null,2));
