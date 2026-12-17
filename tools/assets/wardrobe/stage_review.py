"""Compose existing native captures. --reference is only for the local device sheet."""
from pathlib import Path
import argparse
from PIL import Image, ImageDraw, ImageChops, ImageFont, ImageOps


FONT = 'DejaVuSans.ttf'
BODY = (430,0,1170,1000)
HAIR = (390,0,1390,1000)

def frame(shots, version, view, box, size):
    with Image.open(shots/version/f'native-mara-{view}.png') as source:
        if source.size != (1600,1000): raise ValueError(source.size)
        return source.convert('RGB').crop(box).resize(size,Image.Resampling.LANCZOS)


def grid(shots, out, name, views, crop, tile):
    w,h=tile; banner=40; font=ImageFont.truetype(FONT,20)
    page=Image.new('RGB',(w*len(views),(h+banner)*2),'#24232a');draw=ImageDraw.Draw(page)
    for j,(key,title) in enumerate(views):
        for row,version in enumerate(('before','after')):
            pic=frame(shots,version,key,crop,tile);x,y=j*w,row*(h+banner)
            page.paste(pic,(x,y+banner));draw.text((x+8,y+7),('Before' if row==0 else 'After')+' / '+title,font=font,fill='white')
    page.save(out/name,quality=96)


def compose(shots,out,ref=None):
    out.mkdir(parents=True,exist_ok=True)
    grid(shots,out,'outfit-before-after.jpg',(('studio','Front daylight'),('outfit-turn','Three-quarter'),('outfit-back','Back')),BODY,(370,500))
    grid(shots,out,'outfit-in-motion.jpg',(('full','Plains lighting'),('gesture','Arms bent'),('stride','Mid-step')),BODY,(370,500))
    grid(shots,out,'hair-before-after.jpg',(('daylight','Front daylight'),('face','Plains lighting'),('pony','Back of head')),HAIR,(390,390))
    if ref:
        page=Image.new('RGB',(3*370,544),'#24232a');draw=ImageDraw.Draw(page);font=ImageFont.truetype(FONT,20)
        with Image.open(ref) as im:
            r=ImageOps.contain(ImageOps.exif_transpose(im).convert('RGB'),(370,500),Image.Resampling.LANCZOS)
            page.paste(r,((370-r.width)//2,40+(500-r.height)//2))
        for j,title in enumerate(('Supplied reference','Previous Mara','New Mara')):
            draw.text((j*370+10,8),title,fill='white',font=font)
            if j: page.paste(frame(shots,'before' if j==1 else 'after','studio',BODY,(370,500)),(370*j,40))
        page.save(out/'reference-vs-new-outfit.jpg',quality=96)


if __name__=='__main__':
    cmd=argparse.ArgumentParser(description=__doc__);cmd.add_argument('shots',type=Path);cmd.add_argument('out',type=Path);cmd.add_argument('--reference',type=Path)
    a=cmd.parse_args();compose(a.shots,a.out,a.reference)
