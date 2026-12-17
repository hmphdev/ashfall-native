"""Assemble the private native pack comparison, with matching cameras per actor."""
from pathlib import Path
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageStat


def sheet(names, view, w, h, paired=True):
    cols = 3 if paired else 5
    rows = (len(names)+cols-1)//cols
    labels = ['before', 'after'] if paired else ['after']
    card = w*len(labels)
    out = Image.new('RGB', (card*cols, (h+42)*rows), '#191b21')
    pen = ImageDraw.Draw(out)
    font = ImageFont.truetype('DejaVuSans.ttf', 22)
    for i, name in enumerate(names):
        x, y = (i%cols)*card, (i//cols)*(h+42)
        tiles = []
        for j, label in enumerate(labels):
            path = Path(label)/f'native-{name}-{view}.ppm'
            with Image.open(path) as src:
                assert src.size == (1600, 1000), path
                half = round(500*w/h)
                img = src.crop((800-half, 0, 800+half, 1000)).resize((w-4,h), Image.Resampling.LANCZOS)
                tiles.append(img)
                out.paste(img, (x+j*w+2, y+42))
                title = name.replace('_', ' ').title() + ('  /  '+label if paired else '')
                pen.text((x+j*w+12, y+7), title, font=font, fill='white')
        if paired:
            diff = ImageChops.difference(*tiles)
            if max(ImageStat.Stat(diff).mean) < .2:
                raise ValueError(f'No visible actor change: {name}/{view}')
    out.save(f'cast-{view}.jpg', quality=94)


if __name__ == '__main__':
    names = sys.argv[1:]
    sheet(names, 'face', 440, 440)
    sheet(names, 'front', 300, 560)
    sheet(names, 'turn', 460, 460, False)
    sheet(names, 'back', 330, 560, False)
