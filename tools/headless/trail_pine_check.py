"""Verify & show the paired native camera captures. No grading or replacement HUD."""
from pathlib import Path
import re
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFont


def verify(before, after, out):
    assert (before/'cameras.txt').read_bytes()==(after/'cameras.txt').read_bytes()
    def manifest(d):
        return dict(line.split()[::-1] for line in (d/'assets.sha256').read_text().splitlines())
    a,b=manifest(before),manifest(after); assert b.keys()-a.keys()=={'pine_boughs.pak'} and all(b[n]==h for n,h in a.items())
    out.mkdir(exist_ok=True,parents=True); font=ImageFont.truetype('DejaVuSans.ttf',28)
    for shot,caption in [('trail','Forest trail'),('bough','Under the pine'),('control','Control')]:
        dims=(1560,720); imgs=[]; records=[]
        for src in (before,after):
            im=Image.open(src/(shot+'.png')).convert('RGB'); assert im.size==dims; imgs.append(im)
            m=re.search(rf'^{shot}\s+at\s+(-?\d+\s+-?\d+)\s+.*?time (\S+)\s+([^|]+)\|.*?\| draws (\d+), tris (\d+)k',(src/'engine.log').read_text(),re.M)
            assert m; records.append(m.groups())
        a,b=records; assert a[:3]==b[:3],records
        diff=ImageChops.difference(*imgs); h=diff.convert('L').histogram(); changed=sum(h[5:])/sum(h)
        print(f'{shot}: {changed:.2%} pixels changed >=5 levels; draws {a[3]} -> {b[3]}, ktris {a[4]} -> {b[4]}')
        if shot=='control':
            assert diff.getbbox() is None and a[3:]==b[3:]; continue
        assert changed>(.01 if shot=='trail' else .04) and b[2]=='FOREST' and int(b[4])<=1.01*int(a[4]) and int(b[3])<=int(a[3])+3
        w,h=dims; bar=48; panel=Image.new('RGB',(w,2*(h+bar)),'#1c221e'); draw=ImageDraw.Draw(panel)
        for row,(label,im) in enumerate(zip(['Pass 3','Pine study'],imgs)):
            y=row*(h+bar);draw.text((16,y+4),f'{label}  /  {caption}',fill='#efece4',font=font);panel.paste(im,(0,y+bar))
        panel.save(out/(shot+'-before-after.jpg'),quality=94,subsampling=0)

if __name__=='__main__': verify(*map(Path,sys.argv[1:]))
