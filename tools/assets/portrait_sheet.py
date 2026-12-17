"""Assemble real native captures; the optional supplied JPEG is used only for a local reference panel."""
import argparse
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageOps, ImageStat


VIEWS = ('face', 'three-quarter', 'reverse')
BG = '#24232a'


def build(shots, out, reference=None):
    out.mkdir(parents=True, exist_ok=True)
    font = ImageFont.truetype('DejaVuSans.ttf', 24)
    sheet = Image.new('RGB', (3*528, 2*604), BG)
    draw = ImageDraw.Draw(sheet)
    tiles = []
    for j, view in enumerate(VIEWS):
        pair = [Image.open(shots / rev / f'native-mara-{view}.png').convert('RGB') for rev in ('before', 'after')]
        if any(im.size != (1600, 1000) for im in pair):
            raise ValueError(f'{view}: unexpected camera dimensions')
        diff = ImageChops.difference(*pair)
        if max(ImageStat.Stat(diff.crop((0, 0, 180, 100))).mean) > 1 or max(ImageStat.Stat(diff.crop((550, 120, 1050, 860))).mean) < 2:
            raise ValueError(f'{view}: mismatched cameras or duplicate character')
        for i, im in enumerate(pair):
            # Identical non-rescaled source crop for every native portrait.
            tile = im.crop((458, 85, 1142, 847)).resize((504, 562), Image.Resampling.LANCZOS)
            x, y = 528*j+12, 604*i
            draw.text((x, y+5), f'{("Before", "After")[i]}  /  {view}', font=font, fill='white')
            sheet.paste(tile, (x, y+38))
            if j == 0:
                tiles.append(im.crop((540, 185, 1060, 705)).resize((360, 360), Image.Resampling.LANCZOS))
    sheet.save(out/'native-portrait-study.jpg', quality=95)
    # Keep the stock backlit view as the acceptance comparison above. Also show
    # both revisions under an identical sun rotated to light the front planes.
    light = Image.new('RGB', (2*360, 2*402), BG)
    ld = ImageDraw.Draw(light)
    daylight = []
    for i, rev in enumerate(('before', 'after')):
        with Image.open(shots/rev/'native-mara-daylight.png') as im:
            tile = im.convert('RGB').crop((540, 185, 1060, 705)).resize((360, 360), Image.Resampling.LANCZOS)
        daylight.append(tile)
        for j, (name, crop) in enumerate((('Plains backlight', tiles[i]), ('Front daylight', tile))):
            light.paste(crop, (360*i, 402*j+42))
            ld.text((360*i+5, 402*j+6), f'{rev.title()} / {name}', font=font, fill='white')
    light.save(out/'native-lighting-check.jpg', quality=95)
    if reference:
        with Image.open(reference) as src:
            im = ImageOps.exif_transpose(src).convert('RGB')
            if im.size != (335, 597):
                raise ValueError('Expected the original 335×597 Cissia reference; crop is in its pixel coordinates')
            target = im.crop((131, 30, 209, 108)).resize((360, 360), Image.Resampling.BICUBIC)
        comparison = Image.new('RGB', (1440, 402), BG)
        d = ImageDraw.Draw(comparison)
        for i, (tile, name) in enumerate(zip([target, *tiles, daylight[1]], ('Supplied photo (enlarged)', 'Previous / plains', 'New / plains', 'New / front daylight'))):
            comparison.paste(tile, (360*i, 42)); d.text((360*i+6, 6), name, fill='white', font=font)
        comparison.save(out/'reference-vs-native.jpg', quality=96)


def hair_study(shots, out, reference=None):
    """Same crops across revisions; include the rear pony and gameplay-scale read."""
    out.mkdir(parents=True, exist_ok=True)
    views = [('daylight', 'Fringe / front daylight'), ('face', 'Fringe / plains backlight'),
             ('pony', 'Pony / rear three-quarter'), ('full', 'Full silhouette')]
    font = ImageFont.truetype('DejaVuSans.ttf', 23)
    sheet = Image.new('RGB', (4*480, 2*636), BG)
    draw = ImageDraw.Draw(sheet)
    close = []
    for j, (view, label) in enumerate(views):
        box = (415, 0, 1185, 930) if view != 'full' else (395, 0, 1205, 1000)
        backdrop, subject = [], []
        for i, rev in enumerate(('before', 'after')):
            with Image.open(shots / rev / f'native-mara-{view}.png') as im:
                if im.size != (1600, 1000):
                    raise ValueError(f'Unexpected camera dimensions: {view}')
                if view == 'daylight':
                    close.append(im.crop((415, 0, 1185, 930)))
                tile = ImageOps.contain(im.crop(box), (472, 584), Image.Resampling.LANCZOS)
                backdrop.append(im.crop((0, 0, 160, 100)))
                subject.append(im.crop(box))
            x, y = j*480+4, i*636+3
            sheet.paste(tile, (x, y+38))
            draw.text((x+3,y), f'{rev.title()}  /  {label}', font=font, fill='white')
        if max(ImageStat.Stat(ImageChops.difference(*backdrop)).mean) > 1.0:
            raise ValueError(f'Background mismatch: {view}')
        if not ImageChops.difference(*subject).getbbox():
            raise ValueError(f'Identical A/B subject pixels: {view}')
    sheet.save(out/'hair-strands-before-after.jpg', quality=96)
    if reference:
        with Image.open(reference) as src:
            src = ImageOps.exif_transpose(src)
            if src.size != (335, 597):
                raise ValueError('Expected images (2).jpeg in original pixel coordinates')
            target = src.crop((124, 3, 247, 151)).resize((480, 580), Image.Resampling.BICUBIC)
        cmp = Image.new('RGB', (1440, 630), BG); draw = ImageDraw.Draw(cmp)
        for j, (tile, title) in enumerate(zip([target, *close], ['Reference (enlarged)', 'Before / native daylight', 'After / native daylight'])):
            cmp.paste(ImageOps.contain(tile,(480,580),Image.Resampling.LANCZOS), (j*480,45))
            draw.text((j*480+8,8), title, font=font, fill='white')
        cmp.save(out/'reference-vs-strands.jpg', quality=96)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('shots', type=Path); ap.add_argument('out', type=Path)
    ap.add_argument('--reference', type=Path)
    ap.add_argument('--hair', action='store_true', help='compose the hair and pony detail review')
    args = ap.parse_args(); (hair_study if args.hair else build)(args.shots, args.out, args.reference)
