# OIT status

Branch `dev/order-independent-transparency` (written at c0b8563f42). OIT now works from hair scale to solar-system scale on Forward+ and Mobile, with `rendering/oit/auto_range` on by default.

## What it does
- Froxel slices (up to 512) follow the translucent geometry in view, with log-depth slices.
- The translucent bounds are merged into up to 8 depth intervals and the slices are shared between them, so a far window does not coarsen hair layers.
- The lookup uses the tile centre with slope-extrapolated depth.
- The splat is rasterised; there is no compute splat.

## Measured (`misc/oit_scenes/oit_defects.gd`, `oit_layers.gd`, OIT_SCALE 1 to 1e9, both renderers)
- Alpha-clipped crossing circles: pass (0.5/255).
- Skinned layers 2 mm apart, default bounds: pass.
- Pair 2 mm apart in front of a window 25 m behind: pass.
- Range sweep shimmer: 22/255 before, 0 now.
- `oit_cross` 0.0046, `oit_layers` 0 wrong at every scale, 33 doctests pass.

## Known limits
- A loose `custom_aabb` widens its own interval and merges nearby layers (28/255 in the test).
- Layer edges can be off by about one pixel (the lookup is per 6 px tile).
- Dense hair shows the tile grid: each pixel reads the transmittance of its own tile only, so where neighbouring tiles differ (many steep cards of mixed colour, as at a crown) blocks of the tile size appear. `oit_dense_hair.gd -- --tilt=72` reads a tile-edge ratio of 1.61 at the default 6 px tile (1.63 at 3 px, 1.57 at 2 px, 0.99 at 1 px; 512 slices and MSAA do not change it). Only `tile_size` 1 removes it, at about 2.1 GB and 16 to 21 ms at 1836x1140.
- Hair stack at 1e6 and above: 68 of 15096 pixels (0.45%) over 8/255.
- GPU cost: on 60 full-screen layers at 1080p (Forward+, Apple GPU) 12.7 ms with one range vs 16.4 to 17.6 ms with three intervals. Not measured on Mobile.
- Untested: PCVR / multiview on a headset.

## Not done
- Lean spec for the intervals.
- Per-column range.
- Test in a real scene (Kimono x-ray in the Charuco Viewer).

## Against the source
The source is the SIGGRAPH 2025 course deck on voxel-based order-independent transparency (Activision). Compared so far: the splat and the lookup only.
- Follows it: transparent surfaces are splatted as extinction into a lower-resolution froxel grid with logarithmic depth slices, integrated front to back, and the transparent pass reads the transmittance in front of each fragment.
- Departs, splat: the deck splits each event between slice Z and Z + 1 by its slice fraction ("linear splatting"); this branch writes the whole event into one slice.
- Departs, lookup: the deck samples with hardware linear filtering and a bias of two slices toward the camera; this branch reads the fragment's own tile at its centre, at the fragment's depth carried there along the surface slope, a hair toward the camera. The single-tile read is what shows as the tile grid on dense hair.

## Lookups tried for the tile grid on dense hair (2026-12-24), none adopted
Measured with `oit_dense_hair.gd -- --tilt=72` (tile-edge ratio, 1.0 is no grid) and with crossing cards against the exact depth-ordered blend (worst channel error of 255, seen from the front and from behind).

| lookup | ratio | crossing 640x480 | crossing 1512x1680 |
| --- | --- | --- | --- |
| own tile (this branch) | 1.61 | 0.6, 0.5 | 0.6, 0.5 |
| four tiles blended by position, each at the depth carried to its centre | 1.00 | 0.6, 9.5 | 0.6, 0.5 |
| the same, each tile weighted by how little lies in the depths the surface sweeps on the way to it | 1.00 | 0.6, 9.5 | 0.6, 0.5 |
| the deck's: hardware linear at the fragment's own depth, two slices toward the camera (with this branch's point splat) | 1.00 | 3.6, 9.5 | 4.6, 10.2 |

Every blend removes the grid and every one breaks crossing cards somewhere, so the own-tile lookup stays. Why the blends miss from behind at 640x480 is not found: the weighting that should reject tiles across a crossing changed nothing there. Not tried: linear splatting with the deck's lookup, and a blend that places the crossing line from the depth gap in each tile. The attempts are on `engine/transport-speech-lasso-transparency-bilinear` and `engine/transport-speech-lasso-transparency-capsules-smooth-lookup`.
