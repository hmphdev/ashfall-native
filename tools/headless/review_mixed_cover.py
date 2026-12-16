"""Compare Pass 4 and mixed foliage captures; no contrast/colour edits, resampling or HUD."""
from pathlib import Path
import re
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFont


def review(base,study,out):
    def manifest(p): return {n:h for h,n in (s.split() for s in (p/'assets.sha256').read_text().splitlines())}
    a,b=manifest(base),manifest(study); assert b.keys()-a.keys()=={'study_cover.pak','study_cover_tex.pak','study_tree_imp_mesh.pak','study_tree_imp_tex.pak'} and all(b[n]==h for n,h in a.items())
    assert (base/'cameras.txt').read_bytes()==(study/'cameras.txt').read_bytes()
    before=(base/'layout.txt').read_text().splitlines(); after=(study/'layout.txt').read_text().splitlines()
    assert len(before)==12 and before==[s for s in after if s.startswith('LAYOUT ')] and any(s.startswith('TIERS ') for s in after)
    print(after[-1]); out.mkdir(parents=True,exist_ok=True); font=ImageFont.truetype('DejaVuSans.ttf',27)
    for shot,title in [('trail','Forest trail'),('floor','Trail shoulder'),('distance','Looking back into the clearing'),('control','Control')]:
        pair=[]; rec=[]
        for p in (base,study):
            im=Image.open(p/(shot+'.png')).convert('RGB'); assert im.size==(1560,720); pair.append(im)
            pat=rf'^{shot}\s+at\s+(-?\d+\s+-?\d+)\s+.*?time (\S+)\s+([^|]+)\|.*?\| draws (\d+), tris (\d+)k'
            m=re.search(pat,(p/'engine.log').read_text(),re.M); assert m; rec.append(m.groups())
        a,b=rec; assert a[:3]==b[:3]; diff=ImageChops.difference(*pair); hist=diff.convert('L').histogram(); f=sum(hist[4:])/sum(hist)
        print(f'{shot}: {f:.2%} pixels changed >=4 levels; draws {a[3]} -> {b[3]}, ktris {a[4]} -> {b[4]}')
        if shot=='control': assert diff.getbbox() is None and a[3:]==b[3:]; continue
        assert f>(.005 if shot!='distance' else .0006),shot
        w,h=pair[0].size; bar=45; sheet=Image.new('RGB',(w,2*(h+bar)),'#1b211c'); draw=ImageDraw.Draw(sheet)
        for i,(im,label) in enumerate(zip(pair,['Pass 4','Mixed foliage'])):
            y=i*(h+bar);draw.text((14,y+4),f'{label}  /  {title}',font=font,fill='#f0efe5');sheet.paste(im,(0,y+bar))
        sheet.save(out/(shot+'-before-after.jpg'),quality=94,subsampling=0)

if __name__=='__main__': review(*map(Path,sys.argv[1:]))
