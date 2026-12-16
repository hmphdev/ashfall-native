"""Compare identical native frames; count every GLES draw including forced shadow rebuilds."""
from pathlib import Path
import re,sys
from PIL import Image,ImageChops,ImageDraw,ImageFont

FIELD=r'budget active=(\d+) actual_calls=(\d+) actual_tris=(\d+) shadow_calls=(\d+) shadow_tris=(\d+) index_upload=(\d+)'
SHOTS=('settle','trail','stone','flowers','wood','distance','reverse','overlook','control')

def read(folder):
    text=(folder/'engine.log').read_text();rows={}
    for n in SHOTS:
        for forced in (False,True):
            line=re.search(r'^'+('REFRESH ' if forced else '')+n+r'\s+[^\n]+(?:\n    [^\n]+)*',text,re.M); assert line,(n,forced)
            m=re.search(FIELD,line[0]);assert m,n;rows[n,forced]=tuple(map(int,m.groups()))
    return rows

def review(root):
    b,a=(root/n for n in ('baseline','balanced'));bs,af=map(read,(b,a));out=root/'review';out.mkdir(exist_ok=True);font=ImageFont.truetype('DejaVuSans.ttf',25)
    assert (b/'cameras.txt').read_bytes()==(a/'cameras.txt').read_bytes();rows=[];miss=[]
    for n in SHOTS:
        base,now,refresh=bs[n,False],af[n,False],af[n,True];assert base[0]==0 and now[0]==int(n!='control');assert refresh[3]>0 and refresh[4]>0 and not now[3]
        assert now[1]+refresh[3]==refresh[1] and now[2]+refresh[4]==refresh[2],(n,now,refresh)
        images=[Image.open(side/(n+'.png')).convert('RGB') for side in (b,a)];assert all(im.size==(1560,720) for im in images);delta=ImageChops.difference(*images)
        if n=='control': assert delta.getbbox() is None and base==now and bs[n,True]==refresh;continue
        for kind,row in [('cached',now),('refresh',refresh)]:
            if row[1]>250 or row[2]>300000:miss.append(n+' '+kind)
        rows.append(f'{n}: {base[1]}/{base[2]} -> {now[1]}/{now[2]} (refresh {refresh[1]}/{refresh[2]}; shadow {refresh[3]}/{refresh[4]}; cached index upload {now[5]} bytes)')
        if n in ('trail','distance','stone','reverse'):
            board=Image.new('RGB',(1560,1512),'#20251e');d=ImageDraw.Draw(board)
            for j,(im,label,ct) in enumerate(zip(images,('Oak fix','Balanced budget'),(base,now))):
                y=756*j;d.text((14,y+3),f'{label}  |  {n}  |  {ct[1]} draws / {ct[2]:,} triangles',font=font,fill='#efeee6');board.paste(im,(0,y+36))
            board.save(out/(n+'-comparison.jpg'),quality=93,subsampling=0)
    rows+=['Off-site control unchanged.', 'Missed ceilings: '+(', '.join(miss) or 'none')];print('\n'.join(rows));(out/'counts.txt').write_text('\n'.join(rows)+'\n');return not miss
if __name__=='__main__':sys.exit(0 if review(Path(sys.argv[1])) else 1)
