"""Original deterministic pixel illustration. Run with Python + Pillow to rebuild shipped PNGs.

No downloaded artwork, trained image model, or game franchise assets are used.
"""
from pathlib import Path
import math
import random
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1] / "Engine/Res/ProjTemplate/platformer/Assets/Textures/Platformer"
RNG = random.Random(7301)


def Character(path, cloak="#e8b85c", scarf="#db694e", stride=0):
    im = Image.new("RGBA", (48, 64))
    d = ImageDraw.Draw(im)
    d.ellipse((5, 55, 43, 63), fill="#102a3b88")
    d.polygon([(12, 30), (33, 29), (42, 51), (29, 54), (9, 51)], fill="#263849")
    d.polygon([(13, 29), (31, 28), (38, 48), (26, 51), (11, 47)], fill=cloak)
    d.polygon([(13, 31), (20, 32), (17, 47), (11, 46)], fill="#fff0b1")
    d.rectangle((16, 48, 22, 58), fill="#41405b")
    d.rectangle((28, 48, 34, 58), fill="#41405b")
    d.rectangle((14, 57, 23, 61), fill="#1c2d3d")
    d.rectangle((27, 57, 37, 61), fill="#1c2d3d")
    if stride:
        d.rectangle((12,48,38,62),fill=(0,0,0,0))
        d.rectangle((16,48+stride,22,57+stride),fill="#41405b")
        d.rectangle((28,48-stride,34,57-stride),fill="#41405b")
        d.rectangle((14,56+stride,23,60+stride),fill="#1c2d3d")
        d.rectangle((27,56-stride,37,60-stride),fill="#1c2d3d")
    d.ellipse((13, 6, 34, 32), fill="#263849")
    d.ellipse((16, 8, 33, 29), fill="#f7d69d")
    d.polygon([(13, 17), (15, 9), (22, 4), (32, 8), (35, 16), (28, 13), (20, 15)], fill="#5c4351")
    d.rectangle((27, 18, 30, 21), fill="#203244")
    d.rectangle((20, 17, 22, 20), fill="#203244")
    d.rectangle((20, 29, 34, 34), fill=scarf)
    d.polygon([(14, 31), (4, 31), (1, 40), (13, 36)], fill=scarf)
    d.rectangle((33, 36, 38, 42), fill="#f7d69d")
    d.rectangle((9, 35, 13, 41), fill="#f7d69d")
    im.resize((192,256),Image.Resampling.NEAREST).save(ROOT / path)


def Lantern(path, checkpoint=False):
    im = Image.new("RGBA", (48, 80))
    d = ImageDraw.Draw(im)
    d.ellipse((2, 65, 46, 78), fill="#173e4d99")
    d.rectangle((21, 31, 26, 69), fill="#715d60")
    d.rectangle((16, 66, 32, 73), fill="#c3a17f")
    d.polygon([(9, 24), (24, 10), (39, 24), (35, 47), (13, 47)], fill="#263a4d")
    d.polygon([(14, 25), (24, 17), (34, 25), (31, 41), (17, 41)], fill="#71e6bd" if checkpoint else "#ffd882")
    d.rectangle((22, 20, 26, 37), fill="#fff3be")
    d.line((9, 25, 39, 25), fill="#e9b978", width=3)
    d.rectangle((15, 45, 33, 49), fill="#e9b978")
    d.polygon([(26, 5), (44, 9), (26, 17)], fill="#76cab6" if checkpoint else "#e88e69")
    im.save(ROOT / path)


def Build():
    ROOT.mkdir(parents=True, exist_ok=True)
    # World extents: x -6..50, y -6..10; 32 illustrated pixels per metre.
    im = Image.new("RGBA", (1792, 512))
    d = ImageDraw.Draw(im)
    for y in range(512):
        t = y / 511
        d.line((0, y, 1792, y), fill=(int(27 + 30*t), int(47 + 51*t), int(76 + 32*t), 255))
    d.ellipse((1270, 35, 1370, 135), fill="#dce5c2")
    d.ellipse((1295, 33, 1377, 113), fill="#1c314d")
    for _ in range(170):
        x, y = RNG.randrange(1792), RNG.randrange(210)
        d.rectangle((x, y, x+1, y+1), fill=RNG.choice(["#8bacbc", "#d3d8be", "#5f839e"]))
    for layer, col, base, amp in [(0,"#314c64",280,65),(1,"#3c6073",328,70),(2,"#477786",390,56)]:
        pts = [(0,512),(0,base)]
        pts += [(x, base-int(math.sin(x*.005+layer)*amp)-RNG.randrange(15)) for x in range(0,1793,22)]
        pts += [(1792,512)]
        d.polygon(pts, fill=col)
    # Distant aqueduct and ruined observatories establish the destination.
    for x in range(40, 1792, 190):
        y = 282 + int(math.sin(x*.007)*20)
        d.rectangle((x,y,x+115,y+10),fill="#426379")
        d.rectangle((x,y,x+14,430),fill="#426379")
        d.rectangle((x+101,y,x+115,430),fill="#426379")
        d.arc((x+14,y+10,x+101,y+93),180,360,fill="#426379",width=10)
    for x in [320,850,1430]:
        d.rectangle((x,190,x+46,309),fill="#36546d")
        d.polygon([(x-8,190),(x+22,163),(x+54,190)],fill="#557d89")
        for y in range(213,289,26):
            d.rectangle((x+17,y,x+27,y+13),fill="#7fa5a5")

    def P(x,y): return (round((x+6)*32),round((10-y)*32))

    def Island(left,right,top,bottom=-3):
        x0,y0=P(left,top); x1,y1=P(right,bottom)
        d.polygon([(x0,y0),(x1,y0),(x1-5,y1-24),(x1-25,y1),(x0+18,y1-9),(x0,y1-30)],fill="#263e52")
        for y in range(y0+15,y1-6,15):
            offset=(y//15%2)*17
            for x in range(x0+offset,x1-12,36):
                d.rectangle((x,y,min(x+31,x1-2),min(y+12,y1-6)),fill=RNG.choice(["#365064","#3c596b","#2c475d"]))
                d.line((x+2,y,x+28,y),fill="#507080")
        d.rectangle((x0,y0,x1,y0+7),fill="#76a994")
        d.rectangle((x0,y0+7,x1,y0+12),fill="#466e6d")
        for x in range(x0+2,x1-2,5):
            h=RNG.randrange(2,8)
            d.line((x,y0,x+2,y0-h),fill=RNG.choice(["#a9cfa0","#8fc695","#649c84"]),width=2)
        for x in range(x0+8,x1-8,29):
            if RNG.random()<.6:
                d.line((x,y0+8,x+2,y0+RNG.randrange(25,60)),fill="#4e887a",width=2)
                d.rectangle((x,y0+17,x+7,y0+21),fill="#6b9d7e")

    terrain=[(-5,5,0),(7,12,0),(14,19,1),(22,26,2),(29,34,1),(37,43,2),(45,49,3)]
    for a,b,t in terrain: Island(a,b,t,-3.7)
    for a,b,t in [(2,4,1.3),(9,11,1.5),(17,19,3.1),(24,26,4.5),(31,33,3.5),(39,41,4.5)]: Island(a,b,t,t-.6)
    # A little departure shrine and the final beacon, detailed into the landscape.
    for wx,wy in [(-3,0),(47,3)]:
        x,y=P(wx,wy)
        d.rectangle((x-22,y-72,x+22,y-4),fill="#547786")
        d.rectangle((x-16,y-65,x+16,y-6),fill="#264456")
        d.arc((x-16,y-91,x+16,y-42),180,360,fill="#a1b7a2",width=7)
        d.rectangle((x-29,y-8,x+29,y),fill="#b9c6a7")
    # Red thorns clearly mark the bottom of every gap.
    for left,right in [(5,7),(12,14),(19,22),(26,29),(34,37),(43,45)]:
        x0,y=P(left,-1.1); x1,_=P(right,-1.1)
        for x in range(x0,x1,12):
            d.polygon([(x,y+18),(x+6,y-4),(x+12,y+18)],fill="#dc7c78")
            d.line((x+6,y-4,x+8,y+8),fill="#ffc3a2",width=2)
    for _ in range(160):
        x,y=RNG.randrange(1792),RNG.randrange(360,500)
        d.ellipse((x,y,x+2,y+2),fill="#8daaae")
    im.save(ROOT/"background.png")
    Character("player.png")
    Character("player_walk1.png",stride=3)
    Character("player_walk2.png",stride=-3)
    Lantern("goal.png")
    Lantern("checkpoint.png",True)
    im=Image.new("RGBA",(32,32)); d=ImageDraw.Draw(im)
    d.ellipse((1,1,31,31),fill="#f6d88433")
    d.polygon([(16,3),(24,16),(16,29),(8,16)],fill="#d59b54")
    d.polygon([(16,5),(21,15),(16,24),(11,15)],fill="#ffebac")
    d.line((16,6,16,23),fill="#fff8d3",width=2)
    im.save(ROOT/"shard.png")
    im=Image.new("RGBA",(160,32)); d=ImageDraw.Draw(im)
    d.rounded_rectangle((0,0,159,25),8,fill="#2b4759",outline="#a9d5c1",width=2)
    for x in range(8,155,16):
        d.rectangle((x,5,x+10,12),fill="#77b6ab")
        d.polygon([(x,25),(x+8,31),(x+12,25)],fill="#79a4a0")
    im.save(ROOT/"platform.png")
    im=Image.new("RGBA",(64,32)); d=ImageDraw.Draw(im)
    for x in range(0,64,16):
        d.polygon([(x,31),(x+8,1),(x+16,31)],fill="#cf6873")
        d.line((x+8,2,x+12,19),fill="#ffc19b",width=2)
    im.save(ROOT/"hazard.png")
    # Ground texture is retained for users who author additional islands in the Editor.
    im=Image.new("RGBA",(64,64),"#344e61"); d=ImageDraw.Draw(im)
    d.rectangle((0,0,63,6),fill="#95c397")
    for y in [13,34,55]:
        for x in range(-16,64,32): d.rectangle((x+(y%2)*12,y,x+28+(y%2)*12,y+15),outline="#597887",width=2)
    im.save(ROOT/"ground.png")


if __name__ == "__main__": Build()
