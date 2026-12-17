"""Frame a matched facial-plane comparison and a native-size single portrait."""
from pathlib import Path
import sys
from PIL import Image
from stage_review import grid


def main(shots,out):
    grid(shots,out,'portrait-before-after.jpg',(('daylight','Front daylight'),('three-quarter','Three-quarter'),('face','Plains backlight')),
         (530,244,1130,844),(386,386))
    with Image.open(out/'portrait-before-after.jpg') as im:
        im.thumbnail((768,768),Image.Resampling.LANCZOS);im.save('portrait-thumb.jpg',quality=94)
    with Image.open(shots/'after'/'native-mara-daylight.png') as im:
        im.crop((459,8,1320,939)).save(out/'rider-portrait.jpg',quality=97)

if __name__=='__main__':main(*map(Path,sys.argv[1:]))
