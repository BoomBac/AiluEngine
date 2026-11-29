"""Original Willowmere pixel illustration, reproducible with Python + Pillow.

Original drawing plus recolored Kenney Tiny Town CC0 tiles. See the fixture license.
No image-generation model is used.
"""
from pathlib import Path
import math
import random
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1] / "Engine/Res/ProjTemplate/rpg/Assets/Textures/Rpg"
RNG = random.Random(8144)


def Character(path, coat, hair, accessory=False, stride=0):
    im=Image.new("RGBA",(48,64)); d=ImageDraw.Draw(im)
    d.ellipse((5,53,44,62),fill="#1c383e88")
    d.rectangle((14,44,22,57),fill="#443d51"); d.rectangle((28,44,35,57),fill="#443d51")
    d.rectangle((12,55,23,60),fill="#222f3e"); d.rectangle((28,55,39,60),fill="#222f3e")
    if stride:
        d.rectangle((11,46,40,61),fill=(0,0,0,0))
        d.rectangle((14,45+stride,22,56+stride),fill="#443d51")
        d.rectangle((28,45-stride,35,56-stride),fill="#443d51")
        d.rectangle((12,54+stride,23,59+stride),fill="#222f3e")
        d.rectangle((28,54-stride,39,59-stride),fill="#222f3e")
    d.polygon([(12,27),(35,27),(41,49),(8,49)],fill="#27394b")
    d.polygon([(15,28),(32,28),(37,46),(12,46)],fill=coat)
    d.line((23,29,23,45),fill="#ead6a3",width=3)
    d.rectangle((12,42,35,45),fill="#65514b"); d.rectangle((22,41,27,45),fill="#d7b76a")
    d.rectangle((8,32,13,41),fill="#f3c59c"); d.rectangle((35,32,40,41),fill="#f3c59c")
    d.ellipse((13,5,36,31),fill="#293944")
    d.ellipse((15,8,34,29),fill="#efc99d")
    d.polygon([(12,19),(14,9),(21,4),(31,6),(37,16),(30,14),(27,11),(21,17)],fill=hair)
    d.rectangle((20,18,22,21),fill="#263546"); d.rectangle((29,18,31,21),fill="#263546")
    d.rectangle((23,25,28,26),fill="#b4746b")
    if accessory:
        d.polygon([(11,13),(19,0),(31,2),(40,15)],fill="#7ca7a5")
        d.rectangle((9,13,41,17),fill="#bcd6ba")
        d.rectangle((36,37,43,46),fill="#a3cba4")
    else:
        d.rectangle((14,28,34,32),fill="#eab978")
    if path.startswith("player"):
        d.polygon([(15,28),(11,29),(7,43),(14,46),(18,31)],fill="#416c94")
        d.polygon([(13,28),(4,31),(2,38),(13,34)],fill="#e4f4dc")
        d.rectangle((14,28,34,31),fill="#d4e9d8")
        d.rectangle((29,36,36,45),fill="#b57d55")
        d.rectangle((32,38,34,40),fill="#f1d184")
    im.resize((192,256),Image.Resampling.NEAREST).save(ROOT/path)


def Build():
    ROOT.mkdir(parents=True,exist_ok=True)
    im=Image.new("RGBA",(960,540),"#456f5e"); d=ImageDraw.Draw(im)
    for _ in range(14000):
        x,y=RNG.randrange(960),RNG.randrange(540)
        d.rectangle((x,y,x+RNG.randrange(1,4),y+1),fill=RNG.choice(["#4f7963","#507b61","#426a5a","#557f64"]))

    def P(x,y): return (round((x+12)*40),round((6.75-y)*40))
    def Rect(box,col):
        a,b,c,e=box; x0,y0=P(a,e); x1,y1=P(c,b); d.rectangle((x0,y0,x1,y1),fill=col)
    def Path(points,width=42):
        pts=[P(x,y) for x,y in points]
        d.line(pts,fill="#526857",width=width+10,joint="curve")
        d.line(pts,fill="#a49a73",width=width,joint="curve")
        for x,y in pts: d.ellipse((x-width//2,y-width//2,x+width//2,y+width//2),fill="#a49a73")
    # Interconnected streets, a winding stream and two physical crossings.
    Path([(-10,-2),(-3,-2),(0,-1),(4,-1),(8,-1),(8,3)],48)
    Path([(-8,2),(-8,-2),(-8,-4)],42)
    Path([(-3,2),(-3,-2),(-3,-4),(6,-4)],38)
    Path([(5,-4),(8,-4),(8,-1)],34)
    for y in range(0,540):
        center=int(568+math.sin(y*.014)*9)
        d.line((center-39,y,center+39,y),fill="#334e5a",width=1)
        d.line((center-31,y,center+31,y),fill="#538d92",width=1)
        if y%15==0:
            d.line((center-22,y,center+10,y),fill="#8ebbb1",width=2)
    for wy in [-1,-4]:
        x,y=P(2.2,wy)
        d.rectangle((x-65,y-27,x+65,y+27),fill="#3b4649")
        for xx in range(x-61,x+63,10):
            d.rectangle((xx,y-24,xx+7,y+24),fill="#bb9c73")
            d.line((xx,y-20,xx+7,y-20),fill="#e2c496")
        d.line((x-67,y-28,x+67,y-28),fill="#e8cf9e",width=4)
        d.line((x-67,y+29,x+67,y+29),fill="#e8cf9e",width=4)
    # Stone plaza, geometric paving and a fountain.
    x,y=P(-3,-1)
    d.ellipse((x-90,y-68,x+90,y+67),fill="#7d8e7a",outline="#b8bea0",width=4)
    for xx in range(x-60,x+61,20):
        for yy in range(y-40,y+41,20): d.rectangle((xx,yy,xx+17,yy+17),outline="#a3ae92")
    d.ellipse((x-25,y-49,x+25,y-17),fill="#344e5d",outline="#c3c8a5",width=5)
    d.ellipse((x-17,y-43,x+17,y-23),fill="#74b8b0")
    d.rectangle((x-4,y-62,x+4,y-34),fill="#c7cfb0")
    d.arc((x-19,y-62,x+19,y-32),185,355,fill="#b1ddd0",width=2)

    def House(wx,wy,w=132,h=114,col="#b36c58"):
        x,y=P(wx,wy)
        d.ellipse((x-w//2-12,y-10,x+w//2+12,y+19),fill="#35574c")
        d.rectangle((x-w//2,y-h+28,x+w//2,y),fill="#32484c")
        d.rectangle((x-w//2+5,y-h+35,x+w//2-5,y-3),fill="#d2bc8c")
        for xx in range(x-w//2+10,x+w//2-4,30): d.line((xx,y-h+36,xx,y-5),fill="#8a7b60",width=4)
        d.polygon([(x-w//2-11,y-h+35),(x-8,y-h-13),(x+w//2+11,y-h+35)],fill="#303f46")
        d.polygon([(x-w//2-7,y-h+31),(x-8,y-h-9),(x+w//2+7,y-h+31)],fill=col)
        for yy in range(y-h+2,y-h+30,8):
            dx=int((yy-(y-h-9))*1.5)
            d.line((x-8-dx,yy,x-8+dx,yy),fill="#d99470",width=2)
        d.rectangle((x-12,y-37,x+15,y-1),fill="#45544f")
        d.rectangle((x-7,y-33,x+11,y-2),fill="#6d6551")
        d.ellipse((x+7,y-19,x+10,y-16),fill="#f5d18b")
        for xx in [x-w//2+15,x+w//2-36]:
            d.rectangle((xx,y-55,xx+22,y-30),fill="#4b6157")
            d.rectangle((xx+3,y-52,xx+19,y-33),fill="#ebcb85")
            d.line((xx+11,y-52,xx+11,y-33),fill="#8d8b68",width=2)
            d.line((xx+3,y-43,xx+19,y-43),fill="#8d8b68",width=2)
            d.rectangle((xx-3,y-28,xx+25,y-23),fill="#94735c")
            for j in range(5): d.ellipse((xx+j*5,y-33,xx+j*5+5,y-27),fill="#749a70")
        d.rectangle((x+24,y-h-12,x+39,y-h+20),fill="#798477")
        for j in range(3): d.ellipse((x+22-j*4,y-h-26-j*10,x+39+j*2,y-h-12-j*7),fill="#bdd0b388")

    House(-8,3.15,136,102,"#718c80")
    House(-3,3.1,138,108)
    House(7,-2.4,115,95,"#ac785d")
    # Sun shrine: columns, patterned steps and a luminous solar mosaic.
    x,y=P(8,3.1)
    d.rectangle((x-76,y-48,x+76,y+39),fill="#3c5554")
    for j in range(4): d.rectangle((x-76+j*6,y+27-j*7,x+76-j*6,y+36-j*7),fill="#b8b999")
    d.rectangle((x-61,y-47,x+61,y+8),fill="#7f9586")
    for xx in [x-57,x+43]:
        d.rectangle((xx,y-90,xx+14,y+9),fill="#c3c7a3")
        d.rectangle((xx-5,y-93,xx+19,y-84),fill="#e2d8ac")
        d.line((xx+4,y-81,xx+4,y+4),fill="#8fa693",width=2)
    d.polygon([(x-78,y-91),(x,y-128),(x+78,y-91)],fill="#bac6a2")
    d.line((x-66,y-91,x+66,y-91),fill="#e4deb2",width=4)
    d.ellipse((x-25,y-49,x+25,y+1),fill="#d9b86e",outline="#ffdf92",width=3)
    for j in range(8):
        a=j*math.pi/4
        d.line((x+int(math.cos(a)*13),y-24+int(math.sin(a)*13),x+int(math.cos(a)*21),y-24+int(math.sin(a)*21)),fill="#fff0b9",width=3)

    def Tree(wx,wy,sz=1):
        x,y=P(wx,wy); r=round(25*sz)
        d.ellipse((x-r,y-7,x+r,y+13),fill="#355849")
        d.rectangle((x-5,y-36,x+6,y),fill="#756552")
        d.polygon([(x-r,y-27),(x-r-4,y-48),(x-15,y-62),(x,y-76),(x+17,y-66),(x+r+4,y-44),(x+r,y-24)],fill="#264f48")
        d.ellipse((x-r+5,y-68,x+17,y-30),fill="#3e7460")
        d.ellipse((x-8,y-64,x+r,y-34),fill="#548568")
        d.line((x-r+8,y-42,x-8,y-60),fill="#78a17a",width=3)

    for wx in [-11,-10.4,-9.7,-6.5,-5.5,-.5,.4,4,5,10.8,11.5]:
        for wy in [5.5,6.3,-5.4]: Tree(wx+RNG.uniform(-.2,.2),wy,RNG.uniform(.8,1.1))
    for wx,wy in [(-10,1),(-10,-3),(-6,1),(-.5,2),(4,2),(5,4),(10,1),(10,-3),(-.5,-3)]: Tree(wx,wy)
    # Garden rows, little fences, stones and warm lanterns give exploration landmarks.
    Rect((-9.4,-4.8,-6.7,-3.5),"#726952")
    for wy in [-4.5,-4.1,-3.7]:
        for wx in [-9,-8.5,-8,-7.5,-7]:
            x,y=P(wx,wy); d.ellipse((x-5,y-4,x+5,y+4),fill="#9aba81"); d.line((x,y,x,y-7),fill="#cee3a3",width=2)
    for wx,wy in [(-5,-2),(-8,1.7),(0,-1),(4,-1),(8,1.2),(5,-4)]:
        x,y=P(wx,wy)
        d.rectangle((x-2,y-33,x+2,y),fill="#b09b70")
        d.rectangle((x-7,y-45,x+7,y-30),fill="#43534e")
        d.rectangle((x-4,y-42,x+4,y-33),fill="#f6d998")
    for _ in range(120):
        wx,wy=RNG.uniform(-11,11),RNG.uniform(-5.4,5.2)
        if abs(wx-2.2)<1.2: continue
        x,y=P(wx,wy)
        if im.getpixel((x,y))[:3] not in [(69,111,94),(79,121,99),(80,123,97),(66,106,90),(85,127,100)]: continue
        d.line((x,y,x,y-4),fill="#91b681")
        d.rectangle((x-1,y-5,x+2,y-3),fill=RNG.choice(["#efc896","#e6ad9b","#b3d1a2"]))
    im.save(ROOT/"floor.png")
    Character("player.png","#6fa8b1","#564452")
    Character("npc.png","#ce9364","#e5d8b0")
    Character("herbalist.png","#8eab82","#715461",True)
    Character("guardian.png","#b7a1be","#454959")
    im=Image.new("RGBA",(48,48)); d=ImageDraw.Draw(im)
    d.ellipse((4,4,44,44),fill="#ead49a33")
    d.ellipse((11,9,37,35),fill="#ad865b",outline="#e8ca7a",width=3)
    d.ellipse((16,14,32,30),fill="#ffe5a1")
    for j in range(8):
        a=j*math.pi/4
        d.line((24+int(math.cos(a)*7),22+int(math.sin(a)*7),24+int(math.cos(a)*16),22+int(math.sin(a)*16)),fill="#ffe5a1",width=2)
    im.save(ROOT/"token.png")
    im=Image.new("RGBA",(40,40)); d=ImageDraw.Draw(im)
    d.line((20,34,21,12),fill="#e1d49a",width=3)
    for x,y in [(9,21),(21,16),(13,11)]: d.ellipse((x,y,x+12,y+8),fill="#9fce95")
    d.ellipse((15,2,27,14),fill="#cfc1dd"); d.ellipse((18,5,24,11),fill="#fff1b1")
    im.save(ROOT/"herb.png")




def BuildTown():
    """Compose Kenney's CC0 tiles with original river/shrine/character illustration."""
    Build()
    atlas=Image.open(Path(__file__).resolve().parent/'Fixtures/TemplateArt/KenneyTinyTown/tilemap_packed.png').convert('RGBA')
    im=Image.new('RGBA',(960,540),'#557b62');d=ImageDraw.Draw(im); rng=random.Random(7160)
    def Tile(index,scale=2):
        x=(index%12)*16;y=(index//12)*16
        tile=atlas.crop((x,y,x+16,y+16))
        # A cooler village palette retains the pack's authored pixel clusters and outlines.
        pixels=tile.load()
        for py in range(16):
            for px in range(16):
                r,g,b,a=pixels[px,py]
                if g>r*1.1 and g>b*1.1: r,g,b=int(r*.72),int(g*.76),min(255,int(b*.8+17))
                pixels[px,py]=(r,g,b,a)
        return tile.resize((16*scale,16*scale),Image.Resampling.NEAREST)
    def Paste(index,x,y,scale=2):
        t=Tile(index,scale);im.alpha_composite(t,(int(x),int(y)))
    def P(x,y):return (round((x+12)*40),round((6.75-y)*40))
    for y in range(0,540,32):
        for x in range(0,960,32):Paste(1 if rng.random()<.65 else 0,x,y)
    # Patches of clover, flowers and scattered stone break the repeated grass tile.
    for _ in range(130):
        x,y=rng.randrange(15,930),rng.randrange(20,510)
        Paste(rng.choice([1,1,2,43]),x,y,1)
    def DrawPath(points,width=37):
        pts=[P(x,y) for x,y in points];d.line(pts,fill='#50694f',width=width+10,joint='curve');d.line(pts,fill='#ae9877',width=width,joint='curve')
        for x,y in pts:d.ellipse((x-width//2,y-width//2,x+width//2,y+width//2),fill='#ae9877')
        for (ax,ay),(bx,by) in zip(pts,pts[1:]):
            length=int(math.hypot(bx-ax,by-ay))
            for i in range(6,length,11):
                t=i/max(1,length);x=ax+(bx-ax)*t+rng.randrange(-8,9);y=ay+(by-ay)*t+rng.randrange(-8,9)
                d.rectangle((x,y,x+2,y+1),fill=rng.choice(['#c8b18a','#927e65','#bda680']))
    DrawPath([(-10,-2),(-3,-2),(0,-1),(4,-1),(8,-1),(8,3)],40)
    DrawPath([(-8,2),(-8,-2),(-8,-4.2)],34)
    DrawPath([(-3,2),(-3,-2),(-3,-4),(6,-4)],34)
    DrawPath([(5,-4),(9,-4),(9,-1)],30)
    # A recessed riverbank with rocks, reeds and multi-tone rippled water.
    for y in range(540):
        c=int(568+math.sin(y*.014)*9)
        d.line((c-40,y,c+40,y),fill='#3e4e50');d.line((c-35,y,c+35,y),fill='#6f8b76')
        d.line((c-30,y,c+30,y),fill='#326a7a');d.line((c-23,y,c+24,y),fill='#3b8291')
        if y%14==0:
            off=int(math.sin(y*.07)*12);d.line((c-19+off,y,c+2+off,y),fill='#73b0b2',width=2)
        if y%31==0:d.line((c-4,y,c+14,y),fill='#579aa3',width=2)
    for y in range(15,535,44):
        c=int(568+math.sin(y*.014)*9)
        for side in [-1,1]:
            x=c+side*40;d.ellipse((x-5,y-3,x+5,y+4),fill='#849786',outline='#3e544f',width=2)
            d.line((x+side*6,y,x+side*8,y-12),fill='#92ae78',width=2)
            d.line((x+side*8,y-12,x+side*10,y-16),fill='#bfaf78',width=2)
    for wy in [-1,-4]:
        x,y=P(2.2,wy);d.rectangle((x-65,y-26,x+65,y+26),fill='#4b3e45')
        for xx in range(x-61,x+62,10):
            d.rectangle((xx,y-23,xx+7,y+23),fill='#b28662');d.line((xx,y-20,xx+7,y-20),fill='#e2b27c',width=2)
            d.rectangle((xx+2,y-13,xx+3,y-11),fill='#725447');d.rectangle((xx+2,y+14,xx+3,y+16),fill='#725447')
        for yy in [y-27,y+27]:
            d.line((x-67,yy,x+67,yy),fill='#4b3e45',width=7);d.line((x-66,yy-2,x+66,yy-2),fill='#d6a779',width=3)
    # Village plaza: worn, irregular stonework around an original fountain.
    x,y=P(-3,-1);d.ellipse((x-88,y-64,x+88,y+64),fill='#556c60',outline='#a6ac88',width=4)
    for yy in range(y-48,y+49,16):
        for xx in range(x-72,x+73,18):
            if ((xx-x)/84)**2+((yy-y)/60)**2<1:
                d.rectangle((xx,yy,xx+15,yy+12),fill=rng.choice(['#7a8976','#8c957d','#718373']),outline='#5c7165')
                d.line((xx+2,yy+1,xx+12,yy+1),fill='#a0a68b')
    d.ellipse((x-26,y-52,x+26,y-17),fill='#3c4952',outline='#cabd95',width=5)
    d.ellipse((x-17,y-45,x+17,y-25),fill='#5b9caa');d.arc((x-14,y-43,x+14,y-26),10,175,fill='#a9d1c5',width=2)
    d.rectangle((x-4,y-65,x+4,y-34),fill='#aab49a');d.rectangle((x-1,y-63,x+3,y-36),fill='#e2d6b0')
    d.arc((x-19,y-64,x+19,y-32),185,355,fill='#9ed1c7',width=2)
    def House(wx,wy,blue=False):
        x,y=P(wx,wy);left=x-64;top=y-128
        # Four columns of roof and two rows of walls; door/window choices differ per building.
        rows=[[48,49,49,50],[60,61,61,62],[76,77,77,79],[76,88,78,79]] if blue else [[52,53,53,54],[64,65,65,66],[72,73,73,75],[72,84,74,75]]
        d.ellipse((x-72,y-14,x+73,y+15),fill='#36564d')
        for row,ids in enumerate(rows):
            for col,index in enumerate(ids):Paste(index,left+col*32,top+row*32)
        # Window boxes and entry paving extend the tile composition into the level.
        for dx in [-36,34]:
            d.rectangle((x+dx-10,y-25,x+dx+11,y-19),fill='#72534a')
            for j in range(5):d.ellipse((x+dx-10+j*4,y-29,x+dx-5+j*4,y-23),fill=rng.choice(['#8ab77d','#a9c58a','#d1b67b']))
        for j in range(3):d.rectangle((x+10,y+j*5,x+36,y+3+j*5),fill='#97957c')
        Paste(83,x+46,y+2,1)
    House(-8,3.15,True);House(-3,3.1);House(7,-2.4,True)
    # Sun Shrine combines the pack's stone arch with an original sun mosaic and stepped forecourt.
    x,y=P(8,3.1)
    d.ellipse((x-77,y-25,x+77,y+43),fill='#506b61')
    for j in range(4):d.rectangle((x-72+j*6,y+26-j*7,x+72-j*6,y+32-j*7),fill=['#727e75','#939c85','#b1b19a','#d4c9a6'][j])
    shrine=[[96,97,97,98],[110,111,112,113],[122,123,124,125]]
    for row,ids in enumerate(shrine):
        for col,index in enumerate(ids):Paste(index,x-64+col*32,y-99+row*32)
    d.ellipse((x-18,y-49,x+18,y-13),fill='#ab7959',outline='#f6d48a',width=3)
    d.ellipse((x-10,y-41,x+10,y-21),fill='#f9dc91')
    for a in range(0,360,45):
        r=math.radians(a);d.line((x+int(math.cos(r)*22),y-31+int(math.sin(r)*22),x+int(math.cos(r)*28),y-31+int(math.sin(r)*28)),fill='#e5b979',width=2)
    # Garden beds, apiary, stacks, barrels, fences and a readable old ferry stone.
    x,y=P(-8,-4.2);d.rectangle((x-58,y-24,x+58,y+23),fill='#5c5046',outline='#aa8e64',width=3)
    for yy in range(y-16,y+18,13):
        d.line((x-52,yy+7,x+52,yy+7),fill='#927553',width=2)
        for xx in range(x-47,x+48,17):
            d.ellipse((xx-4,yy-2,xx+3,yy+4),fill='#78a377');d.line((xx,yy+3,xx+3,yy-5),fill='#aac98b',width=2)
    for wx,wy,index in [(-9.6,1.3,94),(-9.6,.4,94),(-6.4,2.8,106),(-5.6,2.8,107),(8.7,-3.8,57),(4.8,-4.3,83)]:
        x,y=P(wx,wy);Paste(index,x-16,y-32)
    for wx,wy in [(-10,2),(-10,1),(-10,0),(-6,-3.5),(-5,-3.5)]:
        x,y=P(wx,wy);Paste(45,x-16,y-16)
    for wx,wy in [(-8,2.0),(-5,-2),(0,-1),(4,-1),(8,1.2),(5,-4)]:
        x,y=P(wx,wy);d.rectangle((x-2,y-28,x+2,y),fill='#4b3e45');d.rectangle((x-6,y-39,x+6,y-26),fill='#4b3e45')
        d.rectangle((x-3,y-36,x+3,y-29),fill='#f4ce80');d.rectangle((x-2,y-35,x,y-30),fill='#ffedb0')
    # Tree shadows stay on the ground; their separate sprites sway and sort around the player.
    trees=[(-10.7,5.6,0),(-9.7,6.2,1),(-6.3,5.5,0),(-5.2,6.1,1),(-.7,5.8,0),(.4,6.2,1),
           (4,5.4,0),(5,6.1,1),(10.8,5.7,0),(11.4,4.8,1),(-10.5,1,0),(-10.3,-3,1),(-6,1,1),
           (-.5,2,0),(4,2,1),(10,1,0),(10,-3,1),(-.5,-3,1),(-10.6,-5.3,0),(-6,-5.5,1),
           (-.5,-5.5,0),(4.2,-5.5,1),(10.8,-5.2,0)]
    for wx,wy,kind in trees:
        x,y=P(wx,wy);d.ellipse((x-28,y-7,x+30,y+11),fill='#35554a')
    for kind in [0,1]:
        tree=Image.new('RGBA',(48,48))
        if kind==0:
            for row in range(3):
                for col in range(3):tree.alpha_composite(Tile((row*12)+6+col,1),(col*16,row*16))
        else:
            tree.alpha_composite(Tile(4,1),(16,16));tree.alpha_composite(Tile(16,1),(16,32))
        tree.save(ROOT/('tree_a.png' if kind==0 else 'tree_b.png'))
    im.save(ROOT/'floor.png')
    Character('player.png','#5e9eac','#564452')
    Character('player_walk1.png','#5e9eac','#564452',stride=3)
    Character('player_walk2.png','#5e9eac','#564452',stride=-3)
    # Small separate sprites provide actual river, wind and identity animation.
    im=Image.new('RGBA',(64,16));d=ImageDraw.Draw(im)
    for row in [4,11]:d.line([(3,row),(12,row-2),(24,row-2),(31,row),(42,row),(49,row-2),(58,row-2)],fill='#a4dad799',width=2)
    im.save(ROOT/'ripple.png')
    im=Image.new('RGBA',(24,16));d=ImageDraw.Draw(im);d.polygon([(2,8),(10,3),(21,5),(13,11)],fill='#b6cb8baa');d.line((5,8,17,6),fill='#e1d2a088');im.save(ROOT/'leaf.png')
    im=Image.new('RGBA',(32,16));d=ImageDraw.Draw(im);d.ellipse((1,2,30,14),outline='#b9e4d5aa',width=2);im.save(ROOT/'hero_ring.png')
    return trees


if __name__ == '__main__':BuildTown()
