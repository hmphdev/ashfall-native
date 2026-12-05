#!/usr/bin/env python3
"""Stitches the headless soft-chest film (or tail film) into a GIF, or checks the seam pair.

  soft_gif.py <dir> <out.gif> [duration_ms] [crop] [--frames N]
        soft_<n>.ppm (or tail_<n>.ppm, cloth_<n>.ppm) -> GIF; `crop` is a centred square (default: a 400 px
        chest close-up for soft_*, the whole frame for tail_* and cloth_*). `--frames N` makes the take strict: the
        glob must find exactly N frames, so stale frames from a longer earlier take in the same
        directory are reported instead of silently stitched; pass the ASH_SOFT frame count.
  soft_gif.py --seam <a.ppm> <b.ppm> [crop=100]
        max per-pixel delta of the centred chest crop; exits 1 when the < 8/255 criterion fails.
        Only meaningful for a same-camera pair (projection-matched, e.g. sim-on vs sim-off on the
        same frame): two camera positions move the whole frame and fail regardless of the seam.

The GIF's frame duration is the filmed gap: ASH_SOFT=<mesh>:<frames>:<gap> rounds the gap to whole
60 Hz frames (0.075 s -> 5 frames -> 83 ms, the default here). Frames share one median-cut palette
with no dither so the GIF stays a few MB.
"""
import re
import sys
from pathlib import Path

from PIL import Image

DEFAULT_DURATION_MS = 83  # 5 frames at 60 Hz, the ASH_SOFT default cadence
DEFAULT_SOFT_CROP = 400   # a centred chest close-up; the full 1280x600 film is ~12 MB of GIF


def read_ppm(path):
    # PIL reads PPM fine, but plain-P6 with 255 maxval only; ours is exactly that.
    return Image.open(path).convert("RGB")


def frame_key(path):
    m = re.search(r"(\d+)\.ppm$", path.name)
    return int(m.group(1)) if m else -1


def make_gif(directory, out, duration, crop=None, expect=None):
    names = sorted(Path(directory).glob("soft_*.ppm"), key=frame_key)
    source = "soft"
    if not names:
        names = sorted(Path(directory).glob("tail_*.ppm"), key=frame_key)
        source = "tail"
    if not names:
        names = sorted(Path(directory).glob("cloth_*.ppm"), key=frame_key)
        source = "cloth"
    if not names:
        sys.exit(f"no soft_*.ppm / tail_*.ppm / cloth_*.ppm in {directory}")
    if expect is not None and len(names) != expect:
        sys.exit(f"expected {expect} {source}_*.ppm, found {len(names)} in {directory} "
                 f"(stale frames from an earlier take?)")
    if crop is None:
        crop = DEFAULT_SOFT_CROP if source == "soft" else 0
    frames = [read_ppm(p) for p in names]
    if crop:
        w, h = frames[0].size
        box = (w // 2 - crop // 2, h // 2 - crop // 2, w // 2 + crop // 2, h // 2 + crop // 2)
        frames = [f.crop(box) for f in frames]
    palette = frames[0].quantize(colors=256, method=Image.MEDIANCUT)
    frames = [f.quantize(palette=palette, dither=Image.Dither.NONE) for f in frames]
    frames[0].save(
        out,
        save_all=True,
        append_images=frames[1:],
        duration=duration,
        loop=0,
        optimize=True,
        disposal=2,
    )
    size = Path(out).stat().st_size
    print(f"{out}: {len(frames)} frames {frames[0].size}, {duration} ms each, {size / 1e6:.2f} MB")


def seam(a_path, b_path, crop):
    a, b = read_ppm(a_path), read_ppm(b_path)
    if a.size != b.size:
        sys.exit(f"size mismatch: {a.size} vs {b.size}")
    w, h = a.size
    box = (w // 2 - crop // 2, h // 2 - crop // 2, w // 2 + crop // 2, h // 2 + crop // 2)
    pa, pb = a.crop(box).load(), b.crop(box).load()
    peak, total, count = 0, 0, 0
    for y in range(crop):
        for x in range(crop):
            va, vb = pa[x, y], pb[x, y]
            d = max(abs(va[i] - vb[i]) for i in range(3))
            peak = max(peak, d)
            total += d
            count += 1
    ok = peak < 8
    print(f"seam {Path(a_path).name} vs {Path(b_path).name}: {crop}x{crop} chest crop, "
          f"max per-pixel delta {peak}/255, mean {total / max(count, 1):.3f}/255 "
          f"({'PASS' if ok else 'FAIL'} at < 8/255)")
    return ok


def main(argv):
    args = argv[1:]
    expect = None
    if "--frames" in args:
        i = args.index("--frames")
        try:
            expect = int(args[i + 1])
        except (IndexError, ValueError):
            sys.exit("--frames needs a frame count")
        del args[i:i + 2]
    if len(args) >= 3 and args[0] == "--seam":
        return 0 if seam(args[1], args[2], int(args[3]) if len(args) > 3 else 100) else 1
    if len(args) < 2:
        sys.exit(__doc__)
    make_gif(args[0], args[1], int(args[2]) if len(args) > 2 else DEFAULT_DURATION_MS,
             int(args[3]) if len(args) > 3 else None, expect)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
