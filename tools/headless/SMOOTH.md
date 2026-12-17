# Smooth on Redmi Note 8

Choose **Graphics → Preset → Smooth**. It uses Balanced’s original six sun-ray samples, FXAA, shadows, terrain filtering, fire effects, woodland budget and draw distances. Only the world-buffer dimensions change. For the 16:9 benchmark Balanced renders at 1280×720; Smooth renders at 1024×576, then the display scales it to fit. Compose menus and touch controls are not drawn into this buffer. Android composition, vsync, Activity startup, and controller latency are not timed here. Wider phone aspect ratios can take longer at the same short-side cap.

The timings and screenshots below are from `work-2` before its merge into `main`. The merged game keeps `main`’s restored forest ground and dirt path; the woodland images here show the earlier surface.

## Timing

Median elapsed time per render (ms), four fresh processes per preset. GPU work is drained at batch boundaries. All-on reference: `506feb6`, Balanced. Same native engine, seed `20251029`, clear, hour 8, zero MSAA, no dynamic resolution. Serial nice 5 / idle I/O, 24 warmups, then 180 renders per view; A/B/B/A/A/B/B/A. The pan follows the same yaw/pitch path; neither this nor the fixed-camera samples is a live gameplay FPS trace.

| View | Balanced | Smooth | Time saved |
|---|---:|---:|---:|
| Spawn | 18.45 | **13.36** | 27.6% |
| Fire | 15.82 | **11.32** | 28.4% |
| Pan | 18.19 | **13.19** | 27.5% |

[Per-run times](SMOOTH_TIMINGS.csv). A separate 600p trial with the original rays took about 14.1 ms at spawn and on the pan. A three-sample approximation brought the 600p trial below target, but changed the shaft pattern at spawn. Smooth uses the original rays instead. Drawing and upscaling inside GLES with SGSR added time in the tested village views; the chosen preset uses display scaling, not SGSR.

## Redmi's 19.5:9 aspect ratio

The phone reports a 2340×1080 display. Sending the whole 19.5:9 field of view through a 576p buffer cost ~16 ms at spawn; 16:9 alone would have overstated performance. Smooth therefore caps the long side at 1120 pixels and rounds the short side down to a multiple of eight when this cap applies, **without cropping** the scene. In landscape that means 1109×512 on this phone, versus Balanced’s 1560×720. The HUD is still composed at screen resolution.

Independent paired block, three fresh processes per preset, same 180-render workload:

| Wide view | Balanced | Smooth |
|---|---:|---:|
| Spawn | 22.46 ms | **13.92 ms** |
| Village fire | 20.00 ms | **12.01 ms** |
| Panning at spawn | 21.79 ms | **13.39 ms** |

[Wide-aspect raw samples](SMOOTH_WIDE_TIMINGS.csv) · [Wide-aspect stills and crops](SMOOTH_WIDE_COMPARE.jpg). Luma SSIM after scaling the wide Smooth image to the Balanced size was 0.949 at spawn and 0.964 at the fire. Spawn was close to 14 ms, not a guarantee for hotter devices or busier views. These are batch averages, not frame-time percentiles or presented FPS.

## Visual tradeoff

[Side-by-side screenshots and detail crops: Balanced on the left, Smooth on the right](SMOOTH_COMPARE.jpg). Roof lines, fire glow, sky and building silhouettes are recognizable in both. Fine dirt texture and distant woodland needles look softer in Smooth. This is not pixel parity.

Side-by-side review at a common 1280×720 presentation size (bilinear model of the display scaler). This trades fine pixel detail for time, not scene content. We compared stills at spawn, the fire, a panning camera, woodland and stormy dusk. Mean absolute RGB error is in 8-bit levels/channel. Luma SSIM is the mean over nonoverlapping 8×8 windows (1 = identical); it is a diagnostic, not a pass/fail judgment on art.

| View | Mean absolute RGB error | Luma SSIM |
|---|---:|---:|
| spawn | 1.87 | 0.964 |
| fire | 1.51 | 0.973 |
| pan | 1.74 | 0.967 |
| forest | 4.33 | 0.896 |
| dusk | 1.26 | 0.974 |

The motion comparisons advance the simulation at 1/60 s and pan slightly each frame (12 frames per view, not part of the timing). Out-of-sample woodland and stormy dusk timings are single samples, not results to pool with the village medians:

* forest: 31.80 → 22.86 ms.
* dusk: 16.64 → 12.26 ms.

Smooth-minus-Balanced error in adjacent-frame **changes** (median mean absolute luma error, 0–255): 2.12 levels at the fire, 6.53 in the woodland. At the wider Redmi aspect ratio a separate forest pass was 38.89 → **23.06 ms**, with SSIM 0.874 and adjacent-frame difference error 7.40. Dense forest is visibly the harder case and does not meet 14 ms.

The Kotlin 2.0.21 preset tests passed against the Android 35 SDK, including saved preset ordinals, surface sizing and effect flags. No APK or save data on the phone was changed.
