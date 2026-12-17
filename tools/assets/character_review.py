"""Verify private CI captures and assemble labeled review sheets (no rendering)."""
import argparse
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageStat

CAST = ('mara', 'hobb', 'rook')
VIEWS = ('front', 'back', 'face')
PASSES = ('native', 'preview')


def path(root, kind, name, view):
    return root / f'{kind}-{name}-{view}.png'


def verify(root):
    for name in CAST:
        for view in VIEWS:
            for kind in PASSES:
                png = path(root, kind, name, view)
                ppm = png.with_suffix('.ppm')
                if kind == 'native' and ppm.exists():
                    with Image.open(ppm) as im:
                        im.save(png)
                    ppm.unlink()
                with Image.open(png) as im:
                    if im.size != (1600, 1000) or sum(ImageStat.Stat(im).stddev) < 10:
                        raise ValueError(f'Invalid capture: {png}')
                    center = im.convert('RGB').crop((680, 320, 920, 660))
                    left = im.convert('RGB').crop((80, 320, 320, 660))
                    if sum(ImageStat.Stat(ImageChops.difference(center, left)).mean) < 8:
                        raise ValueError(f'No visible subject: {png}')


def sheet(inputs, kind, width, out):
    cols = len(CAST) * len(inputs)
    w = width // cols
    header = w // 10
    im = Image.new('RGB', (width, 3*(w+header)), '#191b21')
    draw = ImageDraw.Draw(im)
    font = ImageFont.truetype('DejaVuSans.ttf', w//20)
    for row, view in enumerate(VIEWS):
        for col, name in enumerate(CAST):
            for i, (label, root) in enumerate(inputs):
                x, y = (len(inputs)*col+i)*w, row*(w+header)
                with Image.open(path(root, kind, name, view)) as source:
                    tile = source.crop((300,0,1300,1000)).resize((w-8,w-8), Image.Resampling.LANCZOS)
                im.paste(tile, (x+4, y+header))
                draw.text((x+12, y+header//5), f'{name.title()}  /  {view}  /  {label}', font=font, fill='white')
    im.save(out, quality=95)


def compare(before, after, out):
    for root in (before, after):
        verify(root)
    # A valid-looking actor is not enough: stale packs can render matching A/B
    # tiles. Compare subject pixels and a fixed patch of unobstructed backdrop.
    for name in CAST:
        for view in VIEWS:
            with Image.open(path(before, 'native', name, view)) as a, Image.open(path(after, 'native', name, view)) as b:
                diff = ImageChops.difference(a.convert('RGB'), b.convert('RGB'))
                if max(ImageStat.Stat(diff.crop((0, 0, 200, 100))).mean) > 1.0:
                    raise ValueError(f'Native backdrop or camera changed: {name}/{view}')
                if max(ImageStat.Stat(diff.crop((540, 120, 1060, 870))).mean) < 1.0:
                    raise ValueError(f'Native actor is unchanged: {name}/{view}')
    out.mkdir(parents=True, exist_ok=True)
    for kind, width in [('native', 3840), ('preview', 1920)]:
        sheet([('before', before), ('after', after)], kind, width, out / f'comparison-{kind}.jpg')
    sheet([('baseline', before)], 'native', 1920, out / 'baseline-native.jpg')


def turntable(before, after, out):
    """Eight locked native camera angles; matched revisions share each column."""
    cell, height = 480, 560
    img = Image.new('RGB', (8*cell, 6*height), '#191b21')
    draw = ImageDraw.Draw(img)
    font = ImageFont.truetype('DejaVuSans.ttf', 24)
    for actor, name in enumerate(CAST):
        for rev, (label, directory) in enumerate([('Before', before), ('After', after)]):
            for col, angle in enumerate(range(0, 360, 45)):
                with Image.open(directory / f'native-{name}-{angle}.ppm') as im:
                    if im.size != (1600, 1000):
                        raise ValueError(f'Invalid native orbit capture: {im.size}')
                    tile = im.crop((370, 0, 1230, 1000)).resize((440, 512), Image.Resampling.LANCZOS)
                x, y = col*cell, (actor*2+rev)*height
                img.paste(tile, (x+20, y+42))
                draw.text((x+20, y+7), f'{name.title()}  /  {label}  /  {angle}°', font=font, fill='white')
    img.save(out, quality=95)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest='mode', required=True)
    modes.add_parser('verify').add_argument('dir', type=Path)
    for mode in ('compare', 'turntable'):
        comp = modes.add_parser(mode)
        for key in ('before', 'after', 'out'):
            comp.add_argument(key, type=Path)
    args = parser.parse_args()
    if args.mode == 'verify':
        verify(args.dir)
    elif args.mode == 'turntable':
        turntable(args.before, args.after, args.out)
    else:
        compare(args.before, args.after, args.out)
