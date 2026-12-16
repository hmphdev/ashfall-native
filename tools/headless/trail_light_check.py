"""Check decoded captures (not JPEG comparisons) from the private trail-light workflow."""
import re
import sys
from pathlib import Path
from PIL import Image, ImageChops


def verify(before, after):
    for manifest in ('assets.sha256', 'cameras.txt'):
        assert (before/manifest).read_bytes() == (after/manifest).read_bytes(), manifest
    for shot in ('trail', 'control'):
        frames = [Image.open(p/(shot+'.png')).convert('RGB') for p in (before, after)]
        assert all(im.size == (1560, 720) for im in frames), shot
        records = []
        for p in (before, after):
            m = re.search(rf'^{shot}\s+at\s+(-?\d+\s+-?\d+)\s+.*?time (\S+)\s+([^|]+)\|'
                          r'.*?\| draws (\d+), tris (\d+)k', (p/'engine.log').read_text(), re.M)
            assert m, shot
            records.append(m.groups())
        a, b = records
        assert a[:3] == b[:3], (shot, records)  # location, clock and biome
        hist = ImageChops.difference(*frames).convert('L').histogram()
        changed = sum(hist[5:])/sum(hist)
        print(f'{shot}: {changed:.2%} pixels changed by >=5 levels; draws {a[3]} -> {b[3]}, ktris {a[4]} -> {b[4]}')
        if shot == 'trail':
            assert changed > .035 and a[2] == 'FOREST', (shot, changed, records)
            assert int(b[3]) <= int(a[3])+2 and int(b[4]) <= 1.01*int(a[4]), records
        else:
            assert changed < .0002 and a[3:] == b[3:], (shot, changed, records)


if __name__ == '__main__':
    verify(Path(sys.argv[1]), Path(sys.argv[2]))
