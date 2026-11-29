// Original deterministic sample content. Run from repository root with Node.js.
// Only writes the first-person and rendering-showcase template directories.
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const root = path.resolve(__dirname, '../../Engine/Res/ProjTemplate');
const cube = 'd137d2a7-0d2b-40bc-9c76-6d2708923869';
const sphere = '2ff30e48-6661-479b-a90c-863e606734f6';
const shader = '60fb44b6-864f-4c6a-b49b-f4b26829b57d';
const clone = value => JSON.parse(JSON.stringify(value));
function Guid(name) {
    const h = crypto.createHash('sha256').update('S5Quality/3d/' + name).digest('hex');
    return `${h.slice(0,8)}-${h.slice(8,12)}-5${h.slice(13,16)}-a${h.slice(17,20)}-${h.slice(20,32)}`;
}
function Write(file, value) {
    fs.mkdirSync(path.dirname(file), {recursive:true});
    fs.writeFileSync(file, JSON.stringify(value, null, 2) + '\n');
}
function Build(name) {
    const dir = path.join(root, name);
    const scene = JSON.parse(fs.readFileSync(path.join(dir, 'Assets/Scenes/Main.almap')));
    const original = clone(scene._entities);
    const base = original.find(e => e._static_mesh_component && e._static_mesh_component._mesh_guid === cube);
    scene._entities = original.filter(e => !e._static_mesh_component && !e._environment_component &&
        (!e._light_component || e._light_component._type === 'kDirectional'));
    const materials = {};
    const mat_template = JSON.parse(fs.readFileSync(path.join(root, 'rendering-showcase/Assets/Materials/Gold.alasset')));
    function Material(label, color, metallic = 0, roughness = .5, emission = [0,0,0,1]) {
        const doc = clone(mat_template), guid = Guid(name + '/material/' + label);
        doc._header._guid = guid; doc._header._asset_name = label;
        doc._float_properties.find(v=>v._name==='_MetallicValue')._value=metallic;
        doc._float_properties.find(v=>v._name==='_RoughnessValue')._value=roughness;
        doc._vector_properties.find(v=>v._name==='_AlbedoValue')._value=[...color,1];
        doc._vector_properties.find(v=>v._name==='_EmissionValue')._value=emission;
        Write(path.join(dir, 'Assets/Materials', label+'.alasset'), doc);
        materials[label] = guid; return guid;
    }
    function Texture(label, source, srgb) {
        const guid=Guid(name+'/texture/'+label);
        Write(path.join(dir,'Assets/Textures',label+'.alasset'),{_header:{_format_version:1,_guid:guid,
            _asset_type:'Ailu::Render::Texture2D',_asset_name:label,_dependencies:[]},_file:source,
            _import_setting:{_content:'kColor',_is_srgb:srgb,_generate_mipmap:true,_is_readable:false,
                _max_size:source.endsWith('.hdr')?'k2048x2048':'k1024x1024',_compression:'kAuto',_compression_quality:'kNormal'}});
        return guid;
    }
    function Textured(label, prefix) {
        const file=path.join(dir,'Assets/Materials',label+'.alasset'),doc=JSON.parse(fs.readFileSync(file));
        const slots=[['_AlbedoTex','Diffuse',true],['_NormalTex','Normal',false],['_RoughnessTex','Roughness',false]];
        for(const [slot,suffix,srgb] of slots) {
            const guid=Texture(prefix+suffix,prefix+suffix+'.png',srgb);
            doc._texture_properties.find(p=>p._name===slot)._texture_guid=guid;
            doc._header._dependencies.push({_guid:guid,_type:'kSoft'});
        }
        doc._uint_properties.find(v=>v._name==='_SamplerMask')._value=11;
        doc._float_properties.find(v=>v._name==='_SamplerMask')._value=11;
        Write(file,doc);
    }
    function Palette(label, prefix) {
        const material=Material(label,[1,1,1],.15,.42);
        const file=path.join(dir,'Assets/Materials',label+'.alasset'),doc=JSON.parse(fs.readFileSync(file));
        const texture=Texture(prefix,prefix+'.png',true);
        doc._texture_properties.find(v=>v._name==='_AlbedoTex')._texture_guid=texture;
        doc._header._dependencies.push({_guid:texture,_type:'kSoft'});
        doc._uint_properties.find(v=>v._name==='_SamplerMask')._value=1;
        doc._float_properties.find(v=>v._name==='_SamplerMask')._value=1;
        Write(file,doc);return material;
    }
    function Imported(label, source, position, scale, material, solid=false, yaw=0) {
        const document=JSON.parse(fs.readFileSync(path.join(dir,'Assets/Meshes',source+'.gltf')));
        const slots=document.meshes.reduce((count,mesh)=>count+mesh.primitives.length,0);
        const entity=Box(label,position,scale,material,solid,yaw,Guid(name+'/mesh/'+source));
        entity._static_mesh_component._material_guids=Array(slots).fill(material);
        return entity;
    }
    function TiledFloor(label, material, width, depth, z) {
        // One original glTF quad carries meter-scaled repeat UVs; no extra floor entities.
        const arrays=[new Float32Array([-width/2,0,-depth/2,width/2,0,-depth/2,width/2,0,depth/2,-width/2,0,depth/2]),
            new Float32Array([0,1,0,0,1,0,0,1,0,0,1,0]),new Float32Array([0,0,width/2,0,width/2,depth/2,0,depth/2]),
            new Uint32Array([0,2,1,0,3,2])];
        const bytes=Buffer.concat(arrays.map(a=>Buffer.from(a.buffer)));
        const counts=[4,4,4,6],types=['VEC3','VEC3','VEC2','SCALAR'];let offset=0;
        const views=arrays.map(a=>{const v={buffer:0,byteOffset:offset,byteLength:a.byteLength};offset+=a.byteLength;return v;});
        const accessors=views.map((v,i)=>({bufferView:i,componentType:i===3?5125:5126,count:counts[i],type:types[i]}));
        accessors[0].min=[-width/2,0,-depth/2];accessors[0].max=[width/2,0,depth/2];
        const mesh=Guid(name+'/mesh/'+label);
        Write(path.join(dir,'Assets/Meshes',label+'.gltf'),{asset:{version:'2.0',generator:'Ailu original sample authoring'},
            buffers:[{byteLength:bytes.length,uri:'data:application/octet-stream;base64,'+bytes.toString('base64')}],
            bufferViews:views,accessors,meshes:[{name:label,primitives:[{attributes:{POSITION:0,NORMAL:1,TEXCOORD_0:2},indices:3}]}],
            nodes:[{name:label,mesh:0}],scenes:[{nodes:[0]}],scene:0});
        Write(path.join(dir,'Assets/Meshes',label+'.alasset'),{_header:{_format_version:1,_guid:mesh,_asset_type:'Ailu::Render::Mesh',
            _asset_name:label,_dependencies:[]},_file:label+'.gltf',_inner_file_name:label,
            _import_setting:{_is_recalculate_normals:false,_import_flag:1,_is_combine_mesh:false,_mesh_name:'',_animation_stack_index:0}});
        return Box(label,[0,.015,z],[1,1,1],material,false,0,mesh);
    }
    function Box(label, position, scale, material, solid = false, yaw = 0, mesh = cube) {
        const e = clone(base);
        e._entity_guid=Guid(name + '/entity/' + label);
        e._tag_component._name=label; e._tag_component._tag='S5Quality';
        e._transform_component={_position:position,_scale:scale,_rotation:[0,Math.sin(yaw*Math.PI/360),0,Math.cos(yaw*Math.PI/360)]};
        e._static_mesh_component={_mesh_guid:mesh,_material_guids:[material]};
        e._hierarchy_component._sibling_index=scene._entities.length;
        delete e._collider_component;
        if(solid) e._collider_component={_physics_schema_version:1,_type:'kBox',_is_trigger:false,_center:[0,0,0],
            _param:[.5,.5,.5],_friction:.7,_restitution:0,_layer:0,_mask:4294967295};
        scene._entities.push(e); return e;
    }
    function Ball(label, position, scale, material) {return Box(label,position,scale,material,false,0,sphere);}
    function Light(label, position, color, intensity, range) {
        const e=clone(original.find(e=>e._light_component));
        e._entity_guid=Guid(name+'/light/'+label); e._tag_component._name=label;
        e._transform_component._position=position;
        const l=e._light_component; l._type='kPoint'; l._light._light_color=[...color,intensity];
        l._light._intensity=intensity; l._light._intensity_unit='kLumen'; l._light._range=range;
        l._light._light_param=[range,0,0,0]; l._shadow._is_cast_shadow=false;
        scene._entities.push(e);
    }
    function Area(label,position,width,height,lumens,rotation) {
        const e=clone(original.find(e=>e._light_component));
        e._entity_guid=Guid(name+'/light/'+label);e._tag_component._name=label;
        e._transform_component={_position:position,_rotation:rotation,_scale:[1,1,1]};
        const l=e._light_component;l._type='kArea';l._light._light_color=[1,.96,.89,lumens];
        l._light._intensity=lumens;l._light._intensity_unit='kLumen';l._light._range=28;
        l._light._area_width=width;l._light._area_height=height;l._light._area_shape='kRectangle';
        l._light._is_two_side=true;l._shadow._is_cast_shadow=false;
        scene._entities.push(e);return e;
    }
    function Lathe(label,profile,position,material) {
        const segments=48,positions=[],normals=[],uvs=[],indices=[];
        for(let j=0;j<profile.length;j++) {
            const [radius,y]=profile[j],a=profile[Math.max(0,j-1)],b=profile[Math.min(profile.length-1,j+1)];
            const dr=b[0]-a[0],dy=b[1]-a[1],length=Math.hypot(dr,dy)||1;
            for(let i=0;i<=segments;i++) {
                const angle=i/segments*Math.PI*2,c=Math.cos(angle),s=Math.sin(angle);
                positions.push(radius*c,y,radius*s);normals.push(c*dy/length,-dr/length,s*dy/length);uvs.push(i/segments,y*.65);
                if(j<profile.length-1&&i<segments) {
                    const n=j*(segments+1)+i,u=n+segments+1;
                    indices.push(n,u+1,n+1,n,u,u+1);
                }
            }
        }
        const arrays=[new Float32Array(positions),new Float32Array(normals),new Float32Array(uvs),new Uint32Array(indices)];
        const bytes=Buffer.concat(arrays.map(a=>Buffer.from(a.buffer)));let offset=0;
        const views=arrays.map(a=>{const view={buffer:0,byteOffset:offset,byteLength:a.byteLength};offset+=a.byteLength;return view;});
        const accessors=arrays.map((a,i)=>({bufferView:i,componentType:i===3?5125:5126,
            count:a.length/(i<2?3:i===2?2:1),type:i<2?'VEC3':i===2?'VEC2':'SCALAR'}));
        accessors[0].min=[-.66,0,-.66];accessors[0].max=[.66,1.82,.66];
        Write(path.join(dir,'Assets/Meshes',label+'.gltf'),{asset:{version:'2.0',generator:'Ailu original turned vessel'},
            buffers:[{byteLength:bytes.length,uri:'data:application/octet-stream;base64,'+bytes.toString('base64')}],
            bufferViews:views,accessors,meshes:[{name:label,primitives:[{attributes:{POSITION:0,NORMAL:1,TEXCOORD_0:2},indices:3}]}],
            nodes:[{name:label,mesh:0}],scenes:[{nodes:[0]}],scene:0});
        Write(path.join(dir,'Assets/Meshes',label+'.alasset'),{_header:{_format_version:1,_guid:Guid(name+'/mesh/'+label),
            _asset_type:'Ailu::Render::Mesh',_asset_name:label,_dependencies:[]},_file:label+'.gltf',_inner_file_name:label,
            _import_setting:{_is_recalculate_normals:false,_import_flag:1,_is_combine_mesh:false,_mesh_name:'',_animation_stack_index:0}});
        return Box(label,position,[1,1,1],material,false,0,Guid(name+'/mesh/'+label));
    }
    function Environment() {
        const e=clone(base);delete e._static_mesh_component;delete e._collider_component;
        e._entity_guid=Guid(name+'/environment');e._tag_component._name='Architectural sky';
        e._environment_component={_source:'kProceduralSky',_texture_guid:'',_background_texture_guid:'',
            _sky_color:[.38,.46,.56,1],_ground_color:[.24,.22,.18,1],_intensity:3,_rotation:0,_render_sky:true,_enable_ibl:true};
        scene._entities.push(e);
        const sun=scene._entities.find(e=>e._light_component);
        sun._transform_component._rotation=[.38,-.22,.09,.894];
        sun._light_component._light._intensity=10000;
        sun._light_component._light._light_color=[1,.94,.83,10000];
        const camera=scene._entities.find(e=>e._camera_component)._camera_component;
        Object.assign(camera._physical_camera_settings,{_exposure_mode:1,_aperture_f_number:8,_shutter_seconds:.008,_iso:100,
            _exposure_compensation_ev:1});
    }
    function Input(actions) {
        const file=path.join(dir,'Assets/Input/SampleInput.alasset');
        const doc=JSON.parse(fs.readFileSync(file));
        const map=doc._action_maps[0];
        for(const [label,controls] of Object.entries(actions)) {
            map._actions=map._actions.filter(a=>a._name!==label);
            const a=clone(map._actions[0]);a._name=label;a._id=map._actions.length+1;
            a._action_type=0;a._value_type=0;
            a._bindings=controls.map(control=>({_name:'Binding',_control_path:control,_groups:'',_processors:[],_interactions:[],
                _is_composite:false,_is_part_of_composite:false,_composite_part_name:''}));
            a._composite_type='';a._composite_bindings=[];
            map._actions.push(a);
        }
        Write(file,doc);
    }
    function Hud(rows,panels=[[22,16,1236,104],[22,605,1236,100]]) {
        const file=path.join(dir,'Assets/UI/SampleHUD.alasset');
        const doc=JSON.parse(fs.readFileSync(file));const text=doc._root._children.find(x=>x._type_name==='Ailu::UI::Text');
        doc._root._children=panels.map(([x,y,w,h],i)=>({_has_value:true,_type_name:'Ailu::UI::Border',_name:'HudPanel'+i,
            _guid:Guid(name+'/hud/panel'+i),_visibility:'kVisible',_is_hit_test_visible:false,
            _slot_obj:{_has_value:true,_type_name:'Ailu::UI::CanvasSlot',_position:[x,y],_size:[w,h],_size_to_content:false},_children:[],
            _style_override:{_override_mask:57,_background:{_type:'kColor',_tint:[.025,.045,.06,.95]},
                _border_width:[0,0,0,0],_corner_radius:[8,8,8,8],_border_color:[0,0,0,0]}}));
        doc._root._children.push(...rows.map(([label,content,x,y,w,h,size,color])=> {
            const e=clone(text);e._name=label;e._guid=Guid(name+'/hud/'+label);e._text=content;e._font_size=size;
            e._color=color||[.88,.94,1,1];e._slot_obj._position=[x,y];e._slot_obj._size=[w,h];
            e._style_override={_override_mask:260,_font_size:size,_content_color:e._color};
            if(label.startsWith('RoughLabel')||label.startsWith('MetalLabel')) {
                e._style_override._override_mask=261;
                e._style_override._background={_type:'kColor',_tint:[.02,.035,.04,.95]};
                e._horizontal_align='kCenter';
            }
            e._slot_obj._name=label+'Slot';return e;
        }));Write(file,doc);
    }
    function Finish() {
        Write(path.join(dir,'Assets/Scenes/Main.almap'),scene);
        const assets=[];
        function Scan(folder) { for(const f of fs.readdirSync(folder,{withFileTypes:true})) {
            const file=path.join(folder,f.name);if(f.isDirectory()){Scan(file);continue;}
            if(!/\.(alasset|almap)$/.test(f.name))continue;
            const d=JSON.parse(fs.readFileSync(file));if(d._header)assets.push({guid:d._header._guid,
                path:'project://'+path.relative(path.join(dir,'Assets'),file).replaceAll('\\','/'),type:d._header._asset_type});
        }}Scan(path.join(dir,'Assets'));
        Write(path.join(dir,'Config/TemplateAssetDatabase.json'),{assets});
        const file=path.join(dir,'Config/BuildProfiles.json');const profiles=JSON.parse(fs.readFileSync(file));
        profiles.profiles.windows_development.additionalAssets=[...new Set([...profiles.profiles.windows_development.additionalAssets.filter(p=>!p.startsWith('project://')),
            ...assets.filter(a=>!a.path.endsWith('.almap')).map(a=>a.path)])].sort();Write(file,profiles);
        console.log(name+': '+scene._entities.length+' entities, '+assets.length+' registered assets');
    }
    return {dir,scene,original,Material,Texture,Textured,Palette,Imported,TiledFloor,Box,Ball,Light,Area,Lathe,Environment,Input,Hud,Finish};
}

function Arena() {
    const b=Build('first-person');const {Box,Ball,Material,Light}=b;
    const concrete=Material('Concrete',[.18,.22,.25],0,.82),dark=Material('Gunmetal',[.047,.065,.085],.65,.31);
    const ivory=Material('Ivory',[.62,.68,.70],.25,.42),orange=Material('SafetyOrange',[.95,.23,.035],.4,.37);
    const cyan=Material('ReactorCyan',[.02,.42,.55],.3,.24,[.02,2.5,4,1]);
    const red=Material('DroneRed',[.6,.055,.035],.55,.32),core=Material('DroneCore',[1,.22,.06],.2,.22,[4,.22,.02,1]);
    const white=Material('StripLight',[.9,.97,1],0,.35,[2.5,3.5,4,1]);
    const blaster=b.Palette('KenneyBlaster','KenneyBlasterPalette'),station=b.Palette('KenneyStation','KenneyStationPalette');
    const route=Material('UpperRoute',[.045,.26,.28],.25,.55);
    b.scene._entities.find(e=>e._tag_component._name==='Player')._rigidbody_component._gravity_scale=1;
    const floor=Box('Floor',[0,-.1,5],[20,.2,26],concrete,true);
    b.Textured('Concrete','PaintedConcrete');
    b.TiledFloor('ArenaSurface',concrete,20,26,5);
    // Retain the original contact / E-raycast fixture, now an armored reactor console.
    const wall=Box('Interaction Wall',[0,.77,0],[2.6,1.54,.65],dark,true);wall._collider_component._layer=1;
    Ball('Indicator',[-2,1,-.7],[.5,.5,.5],cyan);
    Box('Indicator stand',[-2,.4,-.7],[.2,.8,.2],dark);
    Box('Console face',[0,.77,-.35],[2.25,1.25,.12],ivory);
    Box('Console display',[0,1.05,-.43],[1.65,.5,.10],dark);
    for(let i=0;i<5;i++)Box('Console signal '+i,[-.6+i*.3,1.05,-.50],[.15,.22,.04],cyan);
    for(const x of [-1.35,1.35]) {Box('Console edge '+x,[x,.77,0],[.12,1.6,.8],orange);}
    Box('Console cap',[0,1.6,0],[2.8,.12,.9],orange);
    // Wide navigable side routes flank the central switch; no invisible geometry.
    for(const x of [-10,10])Box('Arena side '+x,[x,2.3,5],[.45,4.6,26],dark,true);
    for(const z of [-8,18])Box('Arena end '+z,[0,2.3,z],[20,4.6,.45],dark,true);
    for(const x of [-9.7,9.7])for(let i=0;i<5;i++) {
        const z=-6+i*5.4;Box('Wall rib '+x+' '+i,[x,2.3,z],[.28,4.7,.2],ivory);
        Box('Wall inset '+x+' '+i,[x*.995,1.65,z+1.5],[.30,1.2,2.2],concrete);
    }
    for(let i=0;i<8;i++) {
        const z=-6+i*3.2;
        Box('Floor seam '+i,[0,.014,z],[19.5,.018,.045],dark);
        for(const x of [-6.4,6.4])Box('Lane marker '+i+' '+x,[x,.025,z],[.14,.03,1.2],orange);
    }
    for(const x of [-8.3,8.3]) {
        Box('Upper gallery '+x,[x,2.06,11],[2.6,.28,12],route,true);
        for(const y of [2.53,3.06])Box('Gallery rail '+x+' '+y,[x*.86,y,11],[.065,.065,12],orange,true);
        for(let i=0;i<7;i++)Box('Gallery rail post '+x+' '+i,[x*.86,2.68,5+i*2],[.065,.85,.065],dark,true);
        for(let i=0;i<3;i++)Box('Gallery support '+x+' '+i,[x,1,i*5+6],[.3,2,.4],dark);
        Box('Ceiling raceway '+x,[x,5.1,5],[.45,.35,26],orange);
        Box('Ceiling lamp '+x,[x,4.9,5],[.18,.05,25],white);
    }
    for(let i=0;i<3;i++)Box('Roof truss '+i,[0,5.35,-6+i*11.2],[20,.3,.32],dark);
    const rise=2.2,run=10,length=Math.sqrt(rise*rise+run*run),pitch=-Math.atan2(rise,run);
    const ramp=Box('East flanking ramp',[8.3,rise/2-.14*Math.cos(pitch),0],[2.6,.28,length],route,true);
    ramp._transform_component._rotation=[Math.sin(pitch/2),0,0,Math.cos(pitch/2)];
    for(const x of [7.06,9.54]) {
        const edge=Box('Ramp safety edge '+x,[x,rise/2+.07,0],[.10,.15,length],orange);
        edge._transform_component._rotation=[Math.sin(pitch/2),0,0,Math.cos(pitch/2)];
    }
    Box('Rear high crossing',[0,2.06,17],[16.6,.28,1.4],route,true);
    for(const y of [2.53,3.06])Box('High crossing rear rail '+y,[0,y,17.64],[16.6,.065,.065],orange,true);
    for(let i=0;i<9;i++)Box('Crossing rail post '+i,[-8+i*2,2.68,17.64],[.065,.85,.065],dark,true);
    for(let i=0;i<4;i++)Box('Ramp approach marker '+i,[8.3,.03,-6.4+i*.35],[1.5,.035,.12],cyan);
    for(const [i,x,z,w] of [[0,-4,4,2.5],[1,4,7,2.5],[2,-3,11,3.4],[3,3,14,2.4]]) {
        Box('Cover '+i,[x,.62,z],[w,1.25,1.5],ivory,true);
        Box('Cover lid '+i,[x,1.3,z],[w+.08,.13,1.6],dark);
        Box('Cover stripe '+i,[x,.8,z-.77],[w*.75,.18,.035],orange);
        for(const sx of [-1,1])Box('Cover foot '+i+sx,[x+sx*w*.4,.15,z],[.15,.3,1.7],dark);
    }
    b.Imported('Entry terminal','KenneyTerminal',[-2.1,.4,-.1],[1.5,1.5,1.5],station);
    b.Imported('West station console','KenneyTerminal',[-8.1,.2,9],[2,2,2],station,false,90);
    b.Imported('East station console','KenneyTerminal',[8.1,.2,12],[2,2,2],station,false,-90);
    b.Imported('Storage container west','KenneyContainer',[-8,.1,14],[1.6,1.6,1.6],station);
    b.Imported('Storage container east','KenneyContainer',[5.6,.1,1.8],[1.6,1.6,1.6],station);
    Box('Reactor plinth',[0,.4,15.6],[3.8,.8,3],dark,true);
    Ball('Reactor heart',[0,2,15.6],[1.5,1.5,1.5],cyan);
    for(let i=0;i<12;i++) {
        const a=i*Math.PI/6;
        Box('Reactor ring '+i,[Math.sin(a)*1.25,2+Math.cos(a)*1.25,15.6],[.17,.3,.2],orange,false,i*30);
    }
    Light('Reactor glow',[0,2.7,14.8],[.05,.65,1],22000,9);
    Light('Amber entry',[0,3.5,-4],[1,.65,.35],18000,9);
    Light('Cross light',[-5,4,8],[.3,.6,1],20000,13);
    Light('Weapon worklight',[0,-30,0],[.58,.78,1],3500,2.4);
    const starts=[[-5,2,5],[5,2,9],[-5,2,14],[4,2.3,15],[-1,2.8,10],[2,2.8,6]];
    starts.forEach(([x,y,z],i)=>{
        const id=i+1;b.Imported('Drone'+id,'KenneySentry',[x,y,z],[1,1,1],station);
        Box('DroneEye'+id,[x,y,z-.43],[.48,.14,.12],core);
        Box('DroneWingL'+id,[x-.65,y,z],[.6,.09,.3],dark,false,-18);
        Box('DroneWingR'+id,[x+.65,y,z],[.6,.09,.3],dark,false,18);
        Ball('DroneBolt'+id,[0,-30,0],[.13,.13,.13],core);
    });
    b.Imported('WeaponCarbine','KenneyCarbine',[0,-30,0],[.65,.65,.65],blaster);
    b.Imported('WeaponScatter','KenneyScatter',[0,-30,0],[.7,.7,.7],blaster);
    Ball('MuzzleFlash',[0,-30,0],[.13,.13,.23],core);
    Ball('ImpactSpark',[0,-30,0],[.12,.12,.12],white);
    for(let i=0;i<3;i++) {
        const x=i===0?-7:i===1?7:0,z=i===2?10:4;
        Box('MedKit'+(i+1),[x,.35,z],[.5,.5,.5],ivory);
        Box('MedCross'+(i+1),[x,.62,z],[.35,.08,.15],cyan);
    }
    b.Environment();
    // AudioSystem uses the active scene camera as listener when no explicit listener is present.
    delete b.scene._entities.find(e=>e._camera_component)._audio_listener_component;
    b.Input({Fire:['<Mouse>/left_button','<Keyboard>/space'],WeaponOne:['<Keyboard>/1'],WeaponTwo:['<Keyboard>/2'],
        Reload:['<Keyboard>/f'],Sprint:['<Keyboard>/left_shift']});
    b.Hud([
        ['TitleText','REACTOR / 07',34,22,600,36,27,[.55,.85,1,1]],
        ['ObjectiveText','ACTIVATE CONSOLE [E] / TEAL RAMP = HIGH ROUTE',34,61,630,28,16],
        ['StatusText','WASD / Shift move  LMB fire  1/2 weapon  F reload  R retry  Esc pause',34,665,710,24,14],
        ['StatsText','100  SHIELD     24 / 24  PULSE CARBINE',34,626,710,33,23],
        ['CrosshairText','+',629,337,40,44,30,[.5,1,1,1]],
        ['FeedbackText','',490,390,700,45,24,[1,.6,.28,1]],
        ['ResultText','',335,245,900,80,42,[.7,1,.95,1]]
    ],[[22,16,670,84],[22,619,760,80]]);
    // Original synthesized PCM effects, no downloaded recordings or middleware.
    for(const [label,duration,freq,slide,noise] of [['Pulse',.16,760,-500,.28],['Scatter',.28,140,-90,.8],
        ['Hit',.12,1400,-700,.1],['Damage',.25,120,-55,.25],['Switch',.7,330,660,.02],['Victory',1.1,440,440,.02]]) {
        const rate=22050,n=Math.floor(duration*rate),pcm=Buffer.alloc(n*2);let phase=0,seed=271;
        for(let i=0;i<n;i++) {const t=i/rate,u=i/n;phase+=2*Math.PI*(freq+slide*u)/rate;
            seed=(seed*1664525+1013904223)>>>0;
            const sample=(Math.sin(phase)*(1-noise)+(seed/4294967296*2-1)*noise)*Math.exp(-u*5)*Math.min(t/.008,1)*.4;
            pcm.writeInt16LE(Math.max(-32767,Math.min(32767,Math.round(sample*32767))),i*2);}
        const wav=Buffer.alloc(44+n*2);wav.write('RIFF');wav.writeUInt32LE(36+n*2,4);wav.write('WAVEfmt ',8);
        wav.writeUInt32LE(16,16);wav.writeUInt16LE(1,20);wav.writeUInt16LE(1,22);wav.writeUInt32LE(rate,24);
        wav.writeUInt32LE(rate*2,28);wav.writeUInt16LE(2,32);wav.writeUInt16LE(16,34);wav.write('data',36);
        wav.writeUInt32LE(n*2,40);pcm.copy(wav,44);
        const folder=path.join(b.dir,'Assets/Audio');fs.mkdirSync(folder,{recursive:true});fs.writeFileSync(path.join(folder,label+'.wav'),wav);
        Write(path.join(folder,label+'.alasset'),{_header:{_format_version:1,_guid:Guid('audio/'+label),_asset_type:'Ailu::AudioClip',
            _asset_name:label,_dependencies:[]},_source_file:label+'.wav',_load_mode:'kMemory',_channel_mode:'kAuto',_force_mono:true});
    }
    b.Finish();
}

function Gallery() {
    const b=Build('rendering-showcase');const {Box,Ball,Material,Light}=b;
    // The scan's median sRGB is 86/255 (~0.094 linear); neutral multipliers calibrate the final stone reflectance, not emission.
    const stone=Material('Travertine',[2.2,2.13,1.98],0,.76),ivory=Material('Porcelain',[.79,.8,.75],0,.25);
    const dark=Material('Basalt',[.70,.75,.76],0,.87),brass=Material('Brass',[.83,.53,.16],1,.23);
    const limestone=Material('WarmLimestone',[2.6,2.4,2.0],0,.72);
    const teal=Material('PetrolEnamel',[.025,.20,.21],.3,.24),red=Material('Terracotta',[2.25,.81,.38],0,.72);
    const light=Material('ArchitecturalLight',[.9,.8,.6],0,.3,[2,1.5,.8,1]);
    b.Textured('Travertine','WornConcrete');
    b.Textured('Basalt','WornConcrete');
    b.Textured('WarmLimestone','WornConcrete');
    b.Textured('Terracotta','WornConcrete');
    b.Textured('PetrolEnamel','WornConcrete');
    Box('Foundation',[0,-.35,4],[23,.7,24],dark);
    b.TiledFloor('GalleryFloor',stone,20,22,4);
    for(let i=0;i<12;i++)Box('Floor joint X'+i,[-10+i*1.8,.037,4],[.018,.008,22],dark);
    for(let i=0;i<12;i++)Box('Floor joint Z'+i,[0,.038,-7+i*1.8],[20,.008,.018],dark);
    Box('Backwall',[0,2.5,14.8],[20,5,.4],ivory);
    Box('Backwall recess',[0,2.1,14.54],[10,3,.15],ivory);
    Box('Backwall lintel',[0,4.5,14.2],[20,.8,1.4],stone);
    for(const x of [-9.3,9.3]) {
        Box('Gallery colonnade base '+x,[x,.15,4],[.9,.3,22],dark);
        for(let i=0;i<6;i++) {
            const z=-5+i*3.7;
            Box('Column '+x+' '+i,[x,2.3,z],[.48,4.6,.48],stone);
            Box('Column capital '+x+' '+i,[x,4.55,z],[.85,.22,.85],ivory);
        }
        Box('Colonnade cornice '+x,[x,4.9,4],[1.2,.45,23],ivory);
        for(let i=0;i<14;i++)Box('Brise soleil '+x+' '+i,[x,2.4,-5+i*1.5],[.22,3.8,.12],brass);
        Box('Reflecting pool '+x,[x*.83,.045,6],[1.2,.03,14],teal);
    }
    for(let i=0;i<8;i++)Box('Skylight rib '+i,[0,5.12,-6+i*3],[19,.15,.16],dark);
    for(const x of [-5.5,5.5])Box('Light slot '+x,[x,5.03,4],[.07,.08,22],light);
    // Central kinetic artwork: a twist of brass blades over three stepped plinths.
    Box('Sculpture step 1',[0,.12,7],[4.5,.24,4.5],limestone);
    Box('Sculpture step 2',[0,.34,7],[3.7,.2,3.7],stone);
    Box('Sculpture plinth',[0,.7,7],[2.8,.55,2.8],limestone);
    for(let i=0;i<17;i++)Box('HelixBlade'+i,[0,1.15+i*.14,7],[2.3,.07,.43],brass,false,i*15);
    Ball('Helix pearl',[0,3.8,7],[.5,.5,.5],ivory);
    for(let i=0;i<5;i++) {
        const x=-4.8+i*2.4;
        const rough=.08+i*.21,metal=i*.25;
        const rm=Material('Roughness'+i,[.82,.52,.16],1,rough);
        const mm=Material('Metalness'+i,[.54,.19,.07],metal,.27);
        Box('Roughness pedestal '+i,[x,.5,1.1],[1.3,1,1.3],limestone);
        Ball('Roughness specimen '+i,[x,1.65,1.1],[1.05,1.05,1.05],rm);
        Box('Roughness plaque '+i,[x,.82,.43],[.8,.12,.04],brass);
        Box('Metalness pedestal '+i,[x,.4,11.6],[1.3,.8,1.3],limestone);
        Ball('Metalness specimen '+i,[x,1.4,11.6],[1.05,1.05,1.05],mm);
        Box('Metalness plaque '+i,[x,.68,10.93],[.8,.12,.04],brass);
    }
    const profile=[[.001,0],[.34,0],[.45,.06],[.56,.2],[.65,.55],[.62,1],[.48,1.35],[.28,1.55],
        [.26,1.7],[.30,1.74],[.30,1.81],[.24,1.81],[.22,1.72],[.22,1.56],[.4,1.31],[.56,.95],[.59,.55],[.5,.22],[.32,.1],[.001,.1]];
    for(const [i,x,mat] of [[0,-6.6,red],[1,6.6,teal]]) {
        Box('Ceramic base '+i,[x,.4,7],[1.8,.8,1.8],limestone);
        b.Lathe('TurnedVessel'+i,profile,[x,.8,7],mat);
    }
    // Intentionally asymmetric wall reliefs make light direction and penumbrae legible.
    for(let i=0;i<9;i++)Box('Relief '+i,[-7.8+i*1.95,2.4,14.22],[.38,1.5+(i%3)*.3,.34],brass,false,25+i*7);
    for(let i=0;i<3;i++)Box('Entry step '+i,[0,-.12-i*.13,-7.4-i*.5],[12,.18,.55],stone);
    const half=Math.sqrt(.5);
    b.Area('Studio broad key',[-5,2.8,-2],6,3,400000,[half,0,0,half]);
    b.Area('Studio side softbox',[6,3,5],3,5,300000,[0,0,half,half]);
    b.Area('Studio low fill',[0,.8,-1],8,1.2,180000,[half,0,0,half]);
    // A local grazing light reveals the rolled lip and the clay's surface at the sixth camera.
    Light('Ceramics portrait key',[-5.3,2.7,5.5],[1,.90,.78],42000,5.5);
    Light('Ceramics rim',[-7.6,2.1,7.9],[.75,.83,1],8000,3.4);
    b.Environment();
    const environment=b.scene._entities.find(e=>e._environment_component)._environment_component;
    environment._source='kTexture';environment._texture_guid=b.Texture('StudioSmall08','StudioSmall08.hdr',false);
    environment._intensity=12;environment._rotation=.6;
    const sun=b.scene._entities.find(e=>e._light_component&&e._light_component._type==='kDirectional')._light_component;
    sun._light._intensity=300;sun._light._light_color=[1,.94,.83,300];
    const camera=b.scene._entities.find(e=>e._camera_component)._transform_component;
    b.scene._entities.find(e=>e._camera_component)._camera_component._physical_camera_settings._exposure_compensation_ev=3;
    camera._position=[5,3,1.8];
    const yaw=Math.atan2(-5,5.2),pitch=-Math.asin(-.9/Math.sqrt(25+5.2*5.2+.81));
    const cy=Math.cos(yaw/2),sy=Math.sin(yaw/2),cp=Math.cos(pitch/2),sp=Math.sin(pitch/2);
    camera._rotation=[cy*sp,sy*cp,-sy*sp,cy*cp];
    b.Input({PreviousView:['<Keyboard>/left'],NextView:['<Keyboard>/space','<Keyboard>/right'],
        Orbit:['<Keyboard>/o'],Compare:['<Keyboard>/c'],ResetView:['<Keyboard>/r']});
    b.Hud([
        ['TitleText','AUREL / MATERIAL PAVILION',34,22,1200,36,26,[.9,.8,.56,1]],
        ['StatusText','01 / THE PAVILION     Space / Right next  Left previous',34,663,1050,29,18],
        ['CaptionText','A study in travertine, basalt, enamel and brass',34,61,1200,27,17],
        ['DetailText','O orbit   C compare roughness / metalness   R reset',34,632,1050,27,16,[.7,.8,.84,1]],
        ['SpecimenText','',34,610,1210,30,19,[.95,.83,.56,1]],
        ...Array.from({length:5},(_,i)=>['RoughLabel'+i,'0'+(i+1)+' / R '+(.08+i*.21).toFixed(2),
            238+i*171,425,120,28,16,[1,.9,.65,1]]),
        ...Array.from({length:5},(_,i)=>['MetalLabel'+i,'0'+(i+1)+' / M '+(i*.25).toFixed(2),
            189+i*195.5,443,120,28,16,[1,.9,.65,1]])
    ],[[22,16,1130,82],[22,626,1080,73]]);
    b.Finish();
}
const selected = process.argv[2];
if (selected && !['first-person','rendering-showcase'].includes(selected))
    throw new Error('Expected first-person or rendering-showcase');
if (!selected || selected === 'first-person') Arena();
if (!selected || selected === 'rendering-showcase') Gallery();
