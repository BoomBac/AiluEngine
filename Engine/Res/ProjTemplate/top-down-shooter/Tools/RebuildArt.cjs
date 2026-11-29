// Original procedural art. CC0-1.0. Run with Node; no packages or network needed.
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const root = path.resolve(__dirname, '..'), space = false;
const out = path.join(root, 'Assets/Textures/M6');
let seed = 72511;
function Rand() { seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0; return seed / 4294967296; }
function Crc(b) { let c = -1; for (const v of b) { c ^= v; for (let n=0;n<8;n++) c = (c>>>1)^((c&1)?0xedb88320:0); } return (c^-1)>>>0; }
function Chunk(t,b) { const a=Buffer.from(t), n=Buffer.alloc(4), c=Buffer.alloc(4); n.writeUInt32BE(b.length);c.writeUInt32BE(Crc(Buffer.concat([a,b])));return Buffer.concat([n,a,b,c]); }
class Image {
    constructor(w,h,color=[0,0,0,0]) { this.w=w;this.h=h;this.b=Buffer.alloc(w*h*4);for(let y=0;y<h;y++)for(let x=0;x<w;x++)this.Pixel(x,y,color); }
    Pixel(x,y,c) { x=Math.round(x);y=Math.round(y);if(x<0||y<0||x>=this.w||y>=this.h)return;const i=(y*this.w+x)*4,a=(c[3]??255)/255;
        const oa=this.b[i+3]/255,na=a+oa*(1-a);if(!na)return;for(let k=0;k<3;k++)this.b[i+k]=(c[k]*a+this.b[i+k]*oa*(1-a))/na;this.b[i+3]=na*255; }
    Rect(x,y,w,h,c) { for(let j=Math.floor(y);j<y+h;j++)for(let i=Math.floor(x);i<x+w;i++)this.Pixel(i,j,c); }
    Circle(x,y,r,c) { for(let j=Math.floor(y-r);j<=y+r;j++)for(let i=Math.floor(x-r);i<=x+r;i++){const d=Math.hypot(i-x,j-y);if(d<r)this.Pixel(i,j,[...c.slice(0,3),(c[3]??255)*Math.min(1,r-d)]);} }
    Glow(x,y,r,c) { for(let j=Math.floor(y-r);j<y+r;j++)for(let i=Math.floor(x-r);i<x+r;i++){const d=Math.hypot(i-x,j-y)/r;if(d<1)this.Pixel(i,j,[...c.slice(0,3),(c[3]??170)*(1-d)**2]);} }
    Line(x,y,xx,yy,r,c) { const n=Math.ceil(Math.hypot(xx-x,yy-y)*1.5);for(let i=0;i<=n;i++)this.Circle(x+(xx-x)*i/n,y+(yy-y)*i/n,r,c); }
    Poly(p,c) { const min=Math.floor(Math.min(...p.map(v=>v[1]))), max=Math.ceil(Math.max(...p.map(v=>v[1])));
        for(let y=min;y<=max;y++){const xs=[];for(let i=0;i<p.length;i++){const a=p[i],b=p[(i+1)%p.length];if((a[1]>y)!=(b[1]>y))xs.push(a[0]+(y-a[1])*(b[0]-a[0])/(b[1]-a[1]));}xs.sort((a,b)=>a-b);for(let i=0;i<xs.length;i+=2)for(let x=Math.ceil(xs[i]);x<xs[i+1];x++)this.Pixel(x,y,c);} }
    Save(name) { const raw=Buffer.alloc((this.w*4+1)*this.h);for(let y=0;y<this.h;y++)this.b.copy(raw,y*(this.w*4+1)+1,y*this.w*4,(y+1)*this.w*4);
        const head=Buffer.alloc(13);head.writeUInt32BE(this.w);head.writeUInt32BE(this.h,4);head[8]=8;head[9]=6;fs.writeFileSync(path.join(out,name+'.png'),Buffer.concat([Buffer.from([137,80,78,71,13,10,26,10]),Chunk('IHDR',head),Chunk('IDAT',zlib.deflateSync(raw)),Chunk('IEND',Buffer.alloc(0))])); }
}
const bg=new Image(1600,900,[5,9,22,255]);
if(space) {
    // Layered ion cloud, scattered stars, distant rim-lit planet and orbital arcs.
    for(let y=0;y<900;y++)for(let x=0;x<1600;x++){const n=Math.sin(x*.006+y*.007)+Math.sin(y*.012-x*.004)*.6;
        const cloud=Math.exp(-(((y-420-Math.sin(x*.004)*170)/210)**2)),edge=1-Math.hypot((x-800)/1050,(y-450)/700)*.35;
        bg.Pixel(x,y,[(7+cloud*(20+n*7))*edge,(12+cloud*(15+n*5))*edge,(28+cloud*(44+n*9))*edge,255]);}
    for(let i=0;i<720;i++){const x=Rand()*1600,y=Rand()*900,r=.3+Rand()*1.5;bg.Glow(x,y,r*5,[100,168,230,100]);bg.Circle(x,y,r,[150+Rand()*100,180+Rand()*70,230,255]);}
    for(let y=90;y<400;y++)for(let x=1100;x<1450;x++){const dx=(x-1290)/148,dy=(y-240)/148,d=dx*dx+dy*dy;if(d<1){const light=Math.max(0,.15+dx*.65-dy*.3+Math.sqrt(1-d)*.2),band=Math.sin(y*.13+Math.sin(x*.015))*9;
        bg.Pixel(x,y,[17+light*(65+band),27+light*(88+band),45+light*(115+band),255]);}}
    for(let i=0;i<180;i++){const a=i*.035;bg.Circle(1290+Math.cos(a)*153,240+Math.sin(a)*153,1.2,[65,149,189,90]);}
    for(let i=0;i<28;i++){const x=Rand()*1600,y=Rand()*900,r=4+Rand()*17;bg.Circle(x+3,y+4,r,[2,4,9,190]);bg.Circle(x,y,r,[26,31,41,255]);bg.Circle(x-r*.25,y-r*.3,r*.6,[43,48,57,255]);}
} else {
    // Reactor containment hall: inset floor panels, service conduits, four doors and raised machinery.
    for(let y=0;y<900;y++)for(let x=0;x<1600;x++){const grout=x%100<3||y%100<3,noise=Rand()*4;bg.Pixel(x,y,grout?[16,23,29,255]:[31+noise,40+noise,47+noise,255]);}
    bg.Rect(40,72,1520,756,[12,20,26,255]);bg.Rect(64,96,1472,708,[37,49,57,255]);
    for(let i=0;i<100;i++){const x=80+Rand()*1440,y=112+Rand()*668,l=4+Rand()*22;bg.Line(x,y,x+l,y-1,.6,[91,106,109,45]);}
    for(const x of [301,1295]){bg.Rect(x,100,4,700,[14,24,28,255]);bg.Rect(x+9,100,2,700,[66,97,100,255]);}
    for(let x=64;x<1536;x+=92)for(let y=96;y<804;y+=88){bg.Rect(x+2,y+2,88,84,[31+(x/92%2)*4,43,51,255]);bg.Line(x+8,y+8,x+78,y+8,1,[61,74,81,255]);bg.Circle(x+8,y+76,2,[12,20,24,255]);}
    for(const y of [80,819]) { bg.Rect(55,y,1490,4,[53,200,179,255]);for(let x=100;x<1500;x+=180){bg.Glow(x,y,28,[19,223,193,90]);bg.Rect(x,y-6,45,12,[73,223,195,255]);}}
    for(const x of [49,1543]) {bg.Rect(x,90,5,718,[67,134,147,255]);for(let y=150;y<800;y+=100)bg.Rect(x-12,y,30,44,[50,63,70,255]);}
    for(const [x,y] of [[800,110],[800,788],[80,450],[1520,450]]) {bg.Rect(x-55,y-17,110,34,[10,21,26,255]);bg.Rect(x-46,y-10,92,20,[111,67,42,255]);bg.Line(x-44,y,x+44,y,1,[255,166,89,255]);bg.Glow(x,y,70,[239,104,47,95]);}
    for(let i=0;i<64;i++){const a=i*Math.PI/32;bg.Circle(800+Math.cos(a)*120,450+Math.sin(a)*120,1.2,[79,116,117,160]);}
    bg.Line(750,450,850,450,1,[65,120,119,255]);bg.Line(800,400,800,500,1,[65,120,119,255]);
}
for(const y of [180,720]){for(let x=700;x<900;x+=20)bg.Line(x,y,x+8,y-7,1,[134,138,99,150]);}
bg.Save('background');
if(!space){const cover=new Image(160,136),x=78,y=67;
    cover.Rect(x-62,y-52,138,114,[10,16,21,210]);cover.Rect(x-70,y-60,140,108,[54,70,76,255]);cover.Rect(x-62,y-52,124,90,[24,36,42,255]);
    cover.Rect(x-54,y-42,108,65,[44,61,66,255]);for(let yy=-33;yy<20;yy+=11)cover.Rect(x-42,y+yy,84,4,[15,29,34,255]);
    cover.Line(x-55,y+40,x+50,y+40,2,[45,210,176,255]);for(let n=0;n<7;n++)cover.Line(x-60+n*20,y-57,x-51+n*20,y-44,3,[216,157,48,255]);for(const xx of [20,136])for(const yy of [19,107]){cover.Circle(xx,yy,3,[9,18,22,255]);cover.Circle(xx-1,yy-1,1,[155,170,165,255]);}
    cover.Rect(115,30,15,30,[8,20,25,255]);for(let yy=34;yy<57;yy+=6)cover.Rect(118,yy,9,3,[62,241,195,255]);
    cover.Glow(124,46,20,[40,244,187,70]);cover.Line(17,14,139,14,1,[125,146,145,255]);cover.Save('cover');}
function Ship(kind) {
    const im=new Image(256,256), enemy=kind!=='player', c=enemy?[236,79,67,255]:[75,203,235,255];
    if(space) {
        const p=kind==='player'?[[128,18],[149,85],[182,101],[221,183],[153,165],[143,213],[113,213],[102,165],[35,183],[73,101],[107,85]]:
            kind==='enemy_a'?[[38,57],[101,89],[128,53],[155,89],[218,57],[194,165],[154,151],[128,204],[102,151],[62,165]]:
            [[29,68],[96,99],[107,45],[149,45],[160,99],[227,68],[203,189],[156,167],[128,214],[100,167],[53,189]];
        im.Glow(128,170,100,[...c.slice(0,3),55]);im.Poly(p,[7,14,23,255]);im.Poly(p.map(([x,y])=>[128+(x-128)*.91,128+(y-128)*.91]),enemy?[106,49,61,255]:[102,135,154,255]);
        im.Poly([[128,25],[143,102],[128,189],[113,102]],[180,206,215,255]);
        for(const s of [-1,1]){im.Poly([[128+s*35,102],[128+s*77,164],[128+s*26,150]],[29,53,72,255]);im.Line(128+s*53,119,128+s*70,153,2,c);
            im.Rect(128+s*25-7,174,14,35,[20,37,52,255]);im.Glow(128+s*25,213,26,c);im.Rect(128+s*25-5,197,10,20,c);}
        im.Poly([[128,79],[141,111],[136,147],[120,147],[115,111]],[8,32,51,255]);im.Line(124,94,122,128,2,c);im.Line(126,37,126,70,1,[225,242,244,255]);
    } else {
        im.Glow(128,145,106,[...c.slice(0,3),50]);
        if(kind==='player') {im.Circle(133,151,76,[9,17,24,160]);for(const s of [-1,1]){im.Rect(128+s*44-19,134,38,64,[15,27,33,255]);im.Rect(128+s*44-13,139,26,48,[49,83,91,255]);}
            im.Poly([[76,85],[104,68],[152,68],[180,85],[184,155],[154,176],[100,176],[72,155]],[11,24,32,255]);
            im.Poly([[82,87],[109,73],[147,73],[174,87],[176,149],[148,166],[107,166],[80,149]],[156,198,201,255]);
            im.Circle(128,106,37,[22,44,53,255]);im.Circle(128,106,27,[185,222,221,255]);im.Rect(102,94,52,14,[10,33,43,255]);im.Rect(108,96,40,6,c);
            im.Rect(153,40,19,78,[9,24,32,255]);im.Rect(158,40,9,70,[177,215,219,255]);im.Rect(152,38,21,12,c);im.Rect(113,135,30,19,[12,41,51,255]);im.Line(108,154,148,154,2,[80,226,217,255]);for(const x of [82,174]){im.Circle(x,102,7,[218,255,251,255]);im.Circle(x,102,3,[255,255,255,255]);im.Line(x,112,x,132,2,[151,245,236,255]);}
        } else {const legs=kind==='enemy_a'?4:6;for(let i=0;i<legs;i++){const a=i*Math.PI*2/legs+Math.PI/4;const x=128+Math.cos(a)*78,y=128+Math.sin(a)*78;im.Line(128,128,x,y,9,[21,28,32,255]);im.Circle(x,y,12,[107,74,64,255]);im.Circle(x,y,5,c);}
            im.Poly([[128,51],[188,88],[188,157],[128,194],[68,157],[68,88]],[15,24,30,255]);im.Poly([[128,62],[178,92],[178,151],[128,182],[78,151],[78,92]],[187,104,66,255]);
            im.Circle(128,121,37,[24,32,39,255]);im.Circle(128,121,24,c);im.Circle(123,116,11,[255,208,126,255]);for(let n=0;n<3;n++)im.Rect(105+n*19,158,10,7,[220,150,72,255]);}
    }im.Save(kind);
}
for(const n of ['player','enemy_a','enemy_b'])Ship(n);
const fx=new Image(128,128);fx.Glow(64,64,63,[255,152,39,240]);fx.Glow(64,64,35,[255,227,138,255]);fx.Circle(64,64,9,[255,255,235,255]);
for(let i=0;i<12;i++){const a=i*Math.PI/6;fx.Line(64+Math.cos(a)*19,64+Math.sin(a)*19,64+Math.cos(a)*53,64+Math.sin(a)*53,1.6,[255,209,103,210]);}fx.Save('explosion');
const bullet=new Image(64,128);bullet.Glow(32,64,31,[72,224,255,180]);bullet.Line(32,25,32,105,7,[82,229,255,255]);bullet.Line(32,28,32,100,2.5,[230,255,255,255]);bullet.Save('projectile');
const orb=new Image(96,96);orb.Glow(48,48,47,[255,73,105,200]);orb.Circle(48,48,18,[255,109,93,255]);orb.Circle(48,48,13,[55,9,19,255]);orb.Circle(48,48,8,[255,172,124,255]);orb.Circle(45,44,7,[255,231,179,255]);orb.Save('hostile');
const ring=new Image(256,256);for(let i=0;i<700;i++){const a=i*Math.PI/350;ring.Circle(128+Math.cos(a)*110,128+Math.sin(a)*110,3,[102,240,220,190]);}ring.Save('ring');
const spawn=new Image(256,256);for(let i=0;i<360;i++){if(i%90>65)continue;const a=i*Math.PI/180;spawn.Circle(128+Math.cos(a)*110,128+Math.sin(a)*110,4,[255,128,57,225]);}
for(let i=0;i<4;i++){const a=i*Math.PI/2;spawn.Line(128+Math.cos(a)*83,128+Math.sin(a)*83,128+Math.cos(a)*117,128+Math.sin(a)*117,3,[255,203,126,240]);}spawn.Save('spawnring');
const bar=new Image(64,16,[255,255,255,255]);bar.Save('bar');
const score=new Image(96,96);score.Poly([[48,8],[84,48],[48,88],[12,48]],[53,212,181,255]);score.Poly([[48,25],[66,48],[48,71],[30,48]],[215,255,225,255]);score.Save('score_icon');
const audio=path.join(root,'Assets/Audio');fs.mkdirSync(audio,{recursive:true});
for(const [name,duration] of [['Pulse',.09],['Impact',.26],['Bomb',.65],['Wave',.55]]){
    const rate=22050,count=Math.floor(rate*duration),pcm=Buffer.alloc(count*2);for(let i=0;i<count;i++){const t=i/rate,u=i/count;let v;
        if(name==='Pulse')v=Math.sin(t*(950-600*u)*Math.PI*2)*Math.exp(-u*5)*.28;
        else if(name==='Wave')v=(Math.sin(t*(u<.33?440:u<.66?554:659)*Math.PI*2))*.22*Math.sin(Math.PI*u);
        else v=((Rand()*2-1)*.6+Math.sin(t*(110-75*u)*6.283)*.4)*Math.exp(-u*5)*.55;pcm.writeInt16LE(Math.max(-32767,Math.min(32767,v*32767)),i*2);}
    const h=Buffer.alloc(44);h.write('RIFF');h.writeUInt32LE(36+pcm.length,4);h.write('WAVEfmt ',8);h.writeUInt32LE(16,16);h.writeUInt16LE(1,20);h.writeUInt16LE(1,22);h.writeUInt32LE(rate,24);h.writeUInt32LE(rate*2,28);h.writeUInt16LE(2,32);h.writeUInt16LE(16,34);h.write('data',36);h.writeUInt32LE(pcm.length,40);fs.writeFileSync(path.join(audio,name+'.wav'),Buffer.concat([h,pcm]));
}
console.log('Rebuilt original CC0 art and audio:',root);
