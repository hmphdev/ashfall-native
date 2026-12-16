"""Compare matched native shots; assemble an honest render sheet in the reference grid order."""
from pathlib import Path
import math, re, sys
from PIL import Image, ImageDraw, ImageChops, ImageFont

NAMES=['Slate shelf','Cleft erratic','Granite shoulder','Wood sorrel','Bluebells','Bilberry','Fallen fork','Hollow log','Campion']

def cameras(kit):
    lines=(kit/'layout.txt').read_text().splitlines(); roots=[s.split() for s in lines if s.startswith('KITROOT 0 ')]
    assert set(int(s[4]) for s in roots)==set(range(9)), 'A specimen has no actual placement in the clearing'
    # Fix both cameras from the same list of accepted roots, independent of what the player sees.
    shots=['settle:-7264.537:-5359.968:1.8294:0.025:0.2','trail:-7264.537:-5359.968:-1.3122:0.025:0.2']
    for name,ids,d,pitch in [('stone',(0,1,2),4.3,-.26),('flowers',(4,8),2.25,-.55),('wood',(6,7),3.1,-.43)]:
        targets=[(float(s[5]),float(s[6])) for s in roots if int(s[4]) in ids]; x,z=min(targets,key=lambda v:math.hypot(v[0]+8056.48,v[1]+3331.59)); shots.append(f'{name}:{x+791.943:.3f}:{z+d-2028.378:.3f}:0:{pitch}:0.2')
    return ';'.join(shots+['distance:-7264.537:-5273.968:0:0:0.2','control:0:0:0:0:0.2'])

def finish(root):
    base,kit=root/'before',root/'after'; out=root/'review';out.mkdir(exist_ok=True)
    def records(folder,prefix):return [s for s in (folder/'layout.txt').read_text().splitlines() if s.startswith(prefix)]
    old=records(base,'LAYOUT ');assert len(old)==27 and old==records(kit,'LAYOUT ')
    assert (base/'cameras.txt').read_bytes()==(kit/'cameras.txt').read_bytes()
    font=ImageFont.truetype('DejaVuSans.ttf',23); sheet=Image.new('RGB',(1200,3*281),(31,34,29));draw=ImageDraw.Draw(sheet)
    for view,filename in [('specimen','native-models'),('reverse','native-reverse')]:
        for i,name in enumerate(NAMES):
            im=Image.open(kit/f'{view}-{i}.ppm').convert('RGB');im.thumbnail((400,250),Image.Resampling.LANCZOS);x=i%3*400;y=i//3*281;sheet.paste(im,(x,y));draw.text((x+9,y+250),name,font=font,fill='#f1eee1')
        sheet.save(out/(filename+'.jpg'),quality=94,subsampling=0)
    rows=[]
    for n in ('trail','stone','flowers','wood','distance','control'):
        pair=[];stats=[]
        for p in (base,kit):
            im=Image.open(p/(n+'.ppm')).convert('RGB');assert im.size==(1560,720);im.save(p/(n+'.png'));pair.append(im)
            m=re.search(rf'^{n}\s+at\s+(-?\d+\s+-?\d+)\s+.*?time (\S+)\s+([^|]+)\|.*?\| draws (\d+), tris (\d+)k',(p/'engine.log').read_text(),re.M);assert m;stats.append(m.groups())
        a,b=stats;assert a[:3]==b[:3];diff=ImageChops.difference(*pair);hist=diff.convert('L').histogram(); f=sum(hist[4:])/sum(hist)
        rows.append(f'{n}: {f:.2%} pixels changed >=4 levels; draws {a[3]} -> {b[3]}; ktris {a[4]} -> {b[4]}')
        if n=='control':assert diff.getbbox() is None and a[3:]==b[3:];continue
        if n in ('stone','flowers','wood'):assert f>.001,n
        stack=Image.new('RGB',(1560,1516),'#20251f');d=ImageDraw.Draw(stack)
        for j,label in enumerate(('Before | existing scatter','After | Blender kit')):y=j*758;d.text((14,y+4),label+'   /   '+n,font=font,fill='white');stack.paste(pair[j],(0,y+38))
        stack.save(out/(n+'-comparison.jpg'),quality=92,subsampling=0)
    log='\n'.join(rows+records(kit,'KITTIERS')+['All 27 collision signatures match. Off-site control matches pixel for pixel.']);print(log);(out/'checks.txt').write_text(log+'\n')

if __name__=='__main__':
    if sys.argv[1]=='cameras':print(cameras(Path(sys.argv[2])))
    else:finish(Path(sys.argv[2]))
