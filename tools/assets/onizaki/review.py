"""Make matched native portrait, garment and pose checks from a private CI capture."""
import argparse
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageChops, ImageStat, ImageOps


def sheet(shots, dest):
    dest.mkdir(parents=True,exist_ok=True)
    font = ImageFont.truetype('DejaVuSans.ttf',22)
    for out,views in [('mara-female-base-portraits',(('daylight','Front daylight'),('face','Plains backlight'),('three-quarter','Three-quarter'))),
                      ('mara-female-base-rig',(('full','At rest'),('gesture','Bent arms'),('reverse','Other profile')))]:
        page=Image.new('RGB',(3*488,2*610),'#24232a');draw=ImageDraw.Draw(page)
        for j,(view,label) in enumerate(views):
            box=(435,8,1335,970) if view not in ('full','gesture') else (400,0,1200,1000)
            frames=[]
            for i,rev in enumerate(('before','after')):
                with Image.open(shots/rev/('native-mara-'+view+'.png')) as source:
                    im=source.convert('RGB');assert im.size==(1600,1000)
                frames.append(im)
                tile=ImageOps.contain(im.crop(box),(480,556),Image.Resampling.LANCZOS)
                x,y=j*488+4,i*610+4
                page.paste(tile,(x+(480-tile.width)//2,y+38));draw.text((x+4,y+2),('Previous' if not i else 'Female base')+' / '+label,fill='white',font=font)
            diff=ImageChops.difference(*frames)
            if diff.crop((0,0,160,100)).getbbox() or max(ImageStat.Stat(diff.crop(box)).sum)<500:
                raise ValueError(f'{view}: background changed or actor identical')
        page.save(dest/(out+'.jpg'),quality=96)

def reference_sheet(shots, dest, reference):
    # The supplied image stays local; only use this option for a device export.
    with Image.open(reference) as raw:
        im=ImageOps.exif_transpose(raw)
        if im.size!=(335,597): raise ValueError('Expected original portrait reference')
        ref=im.convert('RGB').crop((122,0,262,143)).resize((490,500),Image.Resampling.BICUBIC)
    sheet=Image.new('RGB',(1470,545),'#24232a');draw=ImageDraw.Draw(sheet)
    font=ImageFont.truetype('DejaVuSans.ttf',22);sheet.paste(ref,(0,43))
    for j,title in enumerate(('Reference (enlarged)','Previous Mara','Mara / new female base')):
        x=j*490;draw.text((x+7,8),title,font=font,fill='white')
        if j:
            with Image.open(shots/('before' if j==1 else 'after')/'native-mara-daylight.png') as im:
                sheet.paste(im.crop((438,0,1418,1000)).resize((490,500),Image.Resampling.LANCZOS),(x,43))
    dest.mkdir(parents=True,exist_ok=True);sheet.save(dest/'reference-vs-female-base.jpg',quality=96)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('shots',type=Path);p.add_argument('out',type=Path)
    p.add_argument('--reference',type=Path,help='supplied portrait, for on-device comparison only')
    a=p.parse_args();sheet(a.shots,a.out)
    if a.reference:reference_sheet(a.shots,a.out,a.reference)
