"""Build a cutout ASHT layer. Colour dilation is local to a slot and NEVER grows coverage."""
import numpy as np
from scipy.ndimage import distance_transform_edt

from cards import ALIGN
from sources import common, merge_pak, read_albedo, LEVELS, MATERIAL, SIZE


def extend(rgb, alpha):
    empty = alpha == 0
    if empty.any() and not empty.all():
        donor = distance_transform_edt(empty, return_distances=False, return_indices=True)
        rgb[empty] = rgb[tuple(donor[:, empty])]


def preserve(a, target):
    # Scale from the unmodified area-average at EACH mip (no cumulative boosts).
    # Pick the closer side of a tied quantile, as small mips cannot match exactly.
    lo, hi = .25, 4.
    for _ in range(16):
        mid = (lo + hi) * .5
        if (a * mid >= .5).mean() < target:
            lo = mid
        else:
            hi = mid
    gain = min((lo, hi), key=lambda k: abs((a*k >= .5).mean() - target))
    return np.minimum(1., a * gain)


class Atlas(common.Layer):
    def __init__(self, frames, images):
        rgb = np.zeros((SIZE, SIZE, 3), np.float32)
        alpha = np.zeros((SIZE, SIZE), np.float32)
        for f, (col, a) in zip(frames, images, strict=True):
            x0, y0, x1, y1 = f.rect
            rgb[y0:y1, x0:x1] = col
            alpha[y0:y1, x0:x1] = a
        self.frames = frames
        super().__init__(MATERIAL, common.linear_to_srgb(rgb), alpha, cutout=True)

    def mips(self):
        # Downfilter associated LINEAR RGB by true coverage, then unassociate.
        # Never turn black sky samples into leaf pigment. The coverage correction
        # below is for the alpha test only and does not affect the colour weights.
        a = self.alpha
        premul = common.srgb_to_linear(self.albedo) * a[..., None]
        for level in range(LEVELS):
            rgb = premul / np.maximum(a[..., None], 1.e-10)
            opacity = a.copy()
            if 1 << level <= ALIGN:
                for f in self.frames:
                    slot = f.slot(level)
                    extend(rgb[slot], a[slot])
                    if level:
                        target = (self.alpha[f.slot(0)] >= .5).mean()
                        opacity[slot] = preserve(a[slot], target)
            else:
                # Below a 32px atlas not every slot boundary is representable;
                # keep the conventional full mip tail, not a missing or black mip.
                extend(rgb, a)
                opacity = preserve(a, (self.alpha >= .5).mean())
            yield common.linear_to_srgb(rgb), opacity, None
            if level + 1 < LEVELS:
                a, premul = common.box_down(a), common.box_down(premul)


def check_packed(path, layer):
    entries = merge_pak.read_texture_header(path)['entries']
    if len(entries) != 1 or (entries[0]['name'], entries[0]['flags']) != (MATERIAL, common.Layer.CUTOUT):
        raise ValueError(f'{path}: expected only the cutout atlas')
    # Check the shipped EAC alpha, not just the buffer we gave to the encoder.
    # Gutters and silhouette are checked on base; density on intermediate far mips.
    for level, (rgb, a, _) in enumerate(layer.mips()):
        if level not in (0, 2, 3, 4):
            continue
        rgba = read_albedo(path, MATERIAL, True, level)
        mask = rgba[:, :, 3] >= 128
        for f in layer.frames:
            sl = f.slot(level)
            packed = mask[sl]
            ref = a[sl] >= .5
            base_cover = (layer.alpha[f.slot(0)] >= .5).mean()
            if (not packed.any() or packed.all() or np.mean(packed != ref) > .065
                    or abs(packed.mean() - base_cover) > .09):
                raise ValueError(f'{f.tree.name}/{f.view*90} mip {level}: packed cover '
                                 f'{packed.mean():.1%}, reference {base_cover:.1%}')
            if level == 0:
                x0, y0, x1, y1 = f.rect
                gutter = np.ones(packed.shape, bool)
                gutter[y0-f.y:y1-f.y, x0-f.x:x1-f.x] = False
                if packed[gutter].any():
                    raise ValueError(f'{f.tree.name}: opacity leaked into gutter')
                # Broad mean-error check in straight sRGB; suspiciously different
                # packed colour should fail even if the silhouette is correct.
                err = np.abs(rgba[sl][:, :, :3][ref] / 255. - rgb[sl][ref]).mean()
                if err > .055:
                    raise ValueError(f'{f.tree.name}: ETC2 RGB error {err:.3f}')
        print(f'study_tree_imp: checked all {len(layer.frames)} packed views at mip {level}')
