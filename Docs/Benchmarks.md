# Gorge Test 2 benchmarks

[PulseGS](../README.md) · [Packaged preview checks](../TESTING.md) · [Timing data](timings.csv) · [Image metrics](fidelity.csv) · [Stationary hashes](stationary.csv)

These measurements come from the **PulseGS development demo**. The packaged preview builds its hierarchy at import and may group splats differently. It has separate [validation results](../TESTING.md). The comparison uses the demo's own full renderer as its baseline. It does not measure stock NanoGS or a physical headset.

**Test system** · Unreal Engine 5.7 with DX12, RTX 4070 Ti SUPER, Ryzen 7 9700X. The scan contains 8,269,640 Gaussians. Desktop stereo rendered two 1832 × 1920 views with a 64 mm eye separation.

![Stereo output rates on two motion paths. Exact figures follow in the tables.](Images/StereoFPS.png)

## Reconstruction frames

The [README](../README.md) shows left-eye captures from two additional Gorge Test 2 desktop demo runs with Adaptive + Micro. The overview shows rows 320 through 1119 of the 1832 × 1920 frame. Both close-ups show the complete eye view at the same camera pose, 50 cm from the target along the surface normal.

| Capture | Sequence and view frame | What the renderer did |
| --- | --- | --- |
| [Overview](Images/Gorge-wide.png) | Travel, 1063 | Reprojected during a turn |
| [Moving](Images/Gorge-moving.png) | Turn to stop, 1063 | Reprojected the last change in pose using a six-frame-old view |
| [Stationary](Images/Gorge-still.png) | Turn to stop, 1075 | Reused the full-detail result after checking depth, 12 frames after arrival |

The moving close-up scored **0.98742 interior luminance SSIM** with **1.076 mean absolute RGB error** in 8-bit units against the stationary image. The stationary colour and depth buffers both matched the [unmerged Full reference](stationary.csv) byte for byte (pose 8, left eye). This pair illustrates one camera turn. The micromovement averages below cover a different sequence.

The PNGs use the same clipped linear-to-sRGB conversion as the colour test. The small previews are downsampled. The linked full-size images preserve every converted RGB value in the displayed region. No sharpening, retouching or generated detail was applied.

## Turn and travel

Each mode ran once after warm-up with image capture enabled. All three runs followed the same sequence of 720 poses. **Full** renders unmerged splats every frame. **Adaptive** reprojects saved views between geometry updates. **Micro** adds a policy for small shifts in viewpoint.

| Mode | Stereo pairs/s | 95th percentile frame time | Slowest frame | Frames over 8.33 ms |
| --- | ---: | ---: | ---: | ---: |
| Full | 47.69 | 24.28 ms | 27.69 ms | 717 / 720 |
| Adaptive | 163.61 | 23.22 ms | 32.71 ms | 138 / 720 |
| Adaptive + Micro | 159.33 | 23.18 ms | 27.57 ms | 138 / 720 |

Each adaptive run produced **138 fresh geometry pairs, 581 reprojected pairs and one stationary pair**. The 3.34× result divides 159.33 by 47.69. It measures output throughput. With Micro enabled, 19.2% of frame intervals exceeded the 120 Hz budget. The identical refresh counts and single run per mode give little evidence about Micro's cost on this path.

## Synthetic micromovements

This test used four segments of 180 poses each. Each mode ran twice without image capture, in the order Adaptive, Micro, Micro, Adaptive. The table pools both runs by dividing total stereo pairs by total elapsed time. Compare modes **within** a test because the camera paths and capture settings differ.

| Mode | Stereo pairs/s | Fresh pairs per run | Reprojected pairs per run | Slowest frame | Frames over 8.33 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Adaptive | 242.89 | 72 | 648 | 19.49 ms | 9.17% |
| Adaptive + Micro | 218.87 | 75 | 645 | 30.78 ms | 10.56% |

The synthetic motion used translation amplitudes of 0.85 mm sideways, 0.38 mm vertically and 0.44 mm normal to the surface. Yaw, pitch and roll amplitudes were 0.085°, 0.046° and 0.018°. The sine periods were 37, 53 and 71 samples. The synthetic poses were indexed by sample, with no live head tracking.

## Colour and texture

Separate captures used both eyes at three moving poses in each segment, giving **24 eye images per mode**. The reference was a fresh render of the same unmerged Gaussian scan at the matching pose. These results measure agreement with the splat renderer. They cannot establish colour accuracy against the physical rock.

| Motion and distance | Adaptive SSIM | Micro SSIM | Adaptive RGB error | Micro RGB error |
| --- | ---: | ---: | ---: | ---: |
| Rotation, 50 cm | 0.99913 | 0.99892 | 0.137 | 0.171 |
| Translation, 50 cm | 0.99795 | 0.99725 | 0.221 | 0.288 |
| Combined, 50 cm | 0.99791 | 0.99928 | 0.226 | 0.111 |
| Combined, 14 m | 0.91967 | 0.98628 | 4.232 | 1.929 |
| **Mean** | **0.97867** | **0.99543** | **1.204** | **0.625** |

Micro improved both combined-motion cases. Adaptive alone scored slightly better on isolated near rotation and translation.

- **SSIM** measures luminance structure in an 11 × 11 Gaussian window on a surface mask eroded by eight pixels. Higher is better. This excludes boundary pixels where newly visible surfaces can show errors.
- **RGB error** is the mean absolute channel difference on reference surfaces in clipped 8-bit sRGB units. Lower is better.
- **Stationary** checks sampled the second and twelfth repeated poses at four stops in both eyes. All 16 colour buffers (RGBA16F) and their 16 depth buffers matched the Full reference byte for byte.

## Inspect the data

[Run summaries](timings.csv) include elapsed seconds and a hash of the ordered camera positions, forward vectors and up vectors. Matching hashes identify the same recorded camera sequence within each test. Blank counters were unavailable. [Per-eye metrics](fidelity.csv) use `mmBase1` for Adaptive and `mmDepth1` for Micro against `mmFull1`. [Stationary hashes](stationary.csv) compare each buffer using SHA-256.

The archives include these summaries. The field scan and original demo harness are separate. To check your own scene, follow the [comparison procedure](../TESTING.md#reproduce-with-a-scan-you-own).
