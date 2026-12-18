# PulseGS

[![Fork of NanoGS](Docs/Images/NanoGS.svg)](https://github.com/TimChen1383/NanoGaussianSplatting)
[![Preview 0.1.0](Docs/Images/Preview.svg)](TESTING.md)
[![Unreal Engine 5.7.4](Docs/Images/Engine.svg)](Docs/Setup.md)
[![Win64 DX12 SM6](Docs/Images/Platform.svg)](Docs/RendererSettings.ini)
[![MIT license](Docs/Images/MIT.svg)](LICENSE)

**Quick result** — In the Gorge Test 2 desktop stereo demo, PulseGS delivered **3.34×** the full renderer’s output rate, including reprojected views. [Download the preview](https://github.com/Daniel-Harrington/PulseGS/releases/tag/v0.1.0-preview)

**Stereo rendering for static Gaussian scans in Unreal Engine.** Import a Gaussian PLY, drag the asset into a level and inspect it in stereo. PulseGS builds the detail hierarchy at import. No external bake script or AI service is required.

PulseGS is an independent fork of **[Nano Gaussian Splatting (NanoGS)](https://github.com/TimChen1383/NanoGaussianSplatting)** by **[Tim Chen](https://github.com/TimChen1383)** and the **[NanoGS contributors](https://github.com/TimChen1383/NanoGaussianSplatting/graphs/contributors)**. Their Unreal integration, importer, cluster hierarchy, GPU sorting and Gaussian rasterizer form the foundation of this plugin.

[![Snow-covered ledge in Gorge Test 2 at full detail](Docs/Images/Gorge.png)](Docs/Images/Gorge-wide.png)

*Gorge Test 2 · Snow-covered ledge · 8,269,640 Gaussians · Desktop stereo, left eye*

### From motion to stillness

| Turning · reprojected | Stationary · full detail |
| :---: | :---: |
| [![Rock face on the final frame of a turn](Docs/Images/Moving-preview.png)](Docs/Images/Gorge-moving.png) | [![Same rock face after 12 stationary frames](Docs/Images/Still-preview.png)](Docs/Images/Gorge-still.png) |

The turn ends at the ledge shown above. Both frames use the same eye position and direction, 12 frames apart. Select either image for the **1832 × 1920** capture. [Frame measurements](Docs/Benchmarks.md#reconstruction-frames)

## Performance

On **Gorge Test 2**, the development demo produced **159.33 stereo pairs/s** with Adaptive + Micro during a moving camera sweep, **3.34×** the rate of its full, unmerged render. Output includes reprojected pairs.

[![Gorge Test 2 desktop stereo output FPS. Turn and travel measured 47.69 Full, 163.61 Adaptive and 159.33 Adaptive plus Micro. Synthetic micromovements measured 242.89 Adaptive and 218.87 Adaptive plus Micro.](Docs/Images/StereoFPS.png)](Docs/Benchmarks.md)

**Why enable Micro?** In the separate small-motion test, it traded about 10% of throughput for better average image fidelity. Mean SSIM rose from **0.97867 to 0.99543** against fresh full renders. The biggest improvement came at 14 m.

These are **desktop demo results**. The [packaged preview checks](TESTING.md) cover import and stereo rendering. Packaged FPS and headset performance remain unmeasured.

[Frame times, colour error and test data](Docs/Benchmarks.md)

## Quick start

Use **UE 5.7.4 on Win64 with DX12 and SM6**. Install only one of PulseGS and NanoGS at a time. They share Unreal module names.

1. **Choose a build.** Open `PulseStarter.uproject` from the Win64 editor archive, or place the source at `YourProject/Plugins/PulseGS`, enable PulseGS and build **Development Editor**.
2. **Import one scan.** In the Content Browser, import a binary little-endian Gaussian PLY with degree-3 spherical harmonics. Keep NanoGS cluster mode off. Check **Has Pulse Tree**, drag the asset into the level and press **F** to frame it.
3. **View in stereo.** Face Player Start toward the scan and save all. In the starter, close Unreal and run `PreviewStereo.cmd` for desktop stereo with an FPS counter. In your own project, use the [stereo settings](Docs/Setup.md). Look for `GS_PULSE active` in the log.

[Setup and troubleshooting](Docs/Setup.md) · [Tim Chen's NanoGS import walkthrough](https://www.youtube.com/watch?v=5nyo6cfvio0)

## How PulseGS works

- **Moving** — PulseGS projects and sorts for both eyes together. Between fresh renders it uses saved colour and depth to reconstruct the current view, checking the other eye when a sample is uncertain.
- **Small movements** — Micro adjusts how often the renderer refreshes geometry to reduce errors as the viewpoint shifts.
- **Still** — The renderer returns to full detail and reuses the result while the scene and views stay compatible.

Use **one visible static scan** for this path. Multiple visible tiles, NanoGS cluster data or effects that require motion vectors can switch the renderer to a fallback. Use `gs.HGM 0` for a full reference render and `gs.HGM 3` to restore Detail.

## Credits and license

Please credit **Tim Chen and the NanoGS contributors** for the original renderer and **PulseGS contributors** for the stereo extensions. Both projects use the MIT license. Preserve both copyright notices and the permission notice when redistributing. The PulseGS maintainers support this fork independently.

[Full credits and suggested citation](NOTICE.md) · [Source comparison](UPSTREAM.md) · [Original NanoGS license](LICENSE-NanoGS.txt) · [MIT license](LICENSE)
