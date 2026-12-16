"""Compare private CI's Pass 2 and oak/ground captures. No image grading or artificial HUD."""
from pathlib import Path
import re
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFont


def verify(before, after, out):
    out.mkdir(parents=True, exist_ok=True)
    for f in ('cameras.txt','roots.txt'):
        assert (before/f).read_bytes() == (after/f).read_bytes(), f
    def hashes(p):
        return {name: h for h,name in (l.split() for l in (p/'assets.sha256').read_text().splitlines())}
    older, newer = hashes(before), hashes(after)
    assert newer.keys()-older.keys() == {'oak_crowns.pak','oak_sprays.pak'}
    assert all(newer[name] == h for name,h in older.items())
    fnt = ImageFont.truetype('DejaVuSans.ttf',28)
    def sheet(pics, name, title):
        w,h = pics[0].size
        canvas = Image.new('RGB',(w,2*(h+49)), '#1a211c'); draw=ImageDraw.Draw(canvas)
        for i,(pic,rev) in enumerate(zip(pics,['Pass 2','Oak + ground study'])):
            y=i*(h+49); canvas.paste(pic,(0,y+49)); draw.text((12,y+5),f'{rev}  /  {title}',fill='#eeefe8',font=fnt)
        canvas.save(out/name,quality=94,subsampling=0)
    def changed(delta):
        h=delta.convert('L').histogram(); return sum(h[4:])/sum(h)
    for shot in ('trail','floor','control'):
        dirs=[before,after]; pics=[Image.open(p/(shot+'.png')).convert('RGB') for p in dirs]
        assert all(im.size==(1560,720) for im in pics)
        records=[]
        for d in dirs:
            m=re.search(rf'^{shot}\s+at\s+(-?\d+\s+-?\d+)\s+.*?time (\S+)\s+([^|]+)\|.*?\| draws (\d+), tris (\d+)k', (d/'engine.log').read_text(),re.M)
            assert m, shot
            records.append(m.groups())
        a,b=records; assert a[:3]==b[:3], records
        delta=ImageChops.difference(*pics)
        print(f'{shot}: {a[3]} -> {b[3]} draws, {a[4]} -> {b[4]}k triangles, {changed(delta):.2%} pixels changed >=4 levels')
        if shot=='control':
            assert delta.getbbox() is None and a[3:]==b[3:]; continue
        assert b[2]=='FOREST' and int(b[4])<=int(a[4])*1.02 and int(b[3])<=int(a[3])+3, records
        if shot=='trail':
            sheet(pics,'forest-before-after.jpg','Forest trail')
            box=(330,95,988,466); assert changed(delta.crop(box))>.02
            sheet([im.crop(box) for im in pics],'oak-detail.jpg','Oak crowns')
        else:
            box=(110,390,1440,690); assert changed(delta.crop(box))>.06
            sheet(pics,'forest-floor.jpg','Trail shoulder')

if __name__=='__main__': verify(*map(Path,sys.argv[1:]))
