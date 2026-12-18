# PulseGS preview checks

This is a research preview for Unreal Engine 5.7.4, Windows x64 and DX12 / SM6. NanoGS by [Tim Chen and contributors](https://github.com/TimChen1383/NanoGaussianSplatting) supplies the base renderer and importer. See [credits](NOTICE.md).

## What was verified

- Unreal Automation Tool successfully packaged the plugin for Win64. UnrealEditor Development, UnrealGame Development and UnrealGame Shipping all compiled. The editor DLLs were also tested in a separate desktop stereo process. The archive layout and notice filters were checked separately.
- A clean project loaded the renamed plugin and printed its NanoGS attribution at startup.
- The Unreal Editor import task selected NanoGS's asset factory, imported a binary degree-3 PLY with 8,269,640 splats, and built an embedded hierarchy of 478,605,656 bytes. The input was Gorge Test 2, imported as `FieldSample`.
- The editor placed a Gaussian Splat Actor and saved the map. A separate desktop stereo process reopened it, loaded the embedded hierarchy, selected paired projection and Pulse, and returned to full detail while stationary.

Selected log entries from these checks follow. The field scan and local paths are omitted.

```text
PULSE_BAKE FieldSample SH3 splats=8269640 bytes=478605656 seconds=3.556
GS_IMPORT PASS FieldSample 8269640
PULSE_TREE loaded FieldSample (8269640 splats)
HGM_READY asset=FieldSample legacy=0 nodes=2713477 fit=5
GS_PULSE active interval=5
NanoGS paired projection and union sort active
GS_SETTLE frame=2 route=full
GS_SETTLE frame=5 route=depth_checked
```

## Reproduce with a scan you own

1. Follow the [installation steps](README.md) in a clean UE project. Use a trusted degree-3 PLY with a known vertex count. Import it as a new asset with an arbitrary name. Confirm the count and `PULSE_BAKE` in the Output Log.
2. Drag the asset into an empty map. Set the spawn point facing the scan. Save all, close the editor, then reopen the map. Confirm `PULSE_TREE loaded`. No external hierarchy file should be needed.
3. Launch a two-eye game view with the recommended settings. Check for `HGM_READY`, `GS_PULSE active` and `GS_SETTLE` after stopping. For a short diagnostic run, add `-MotionAudit` and check for `kind=surface` during small movements. Disable per-frame logging for timing runs.
4. For visual checks, compare against `gs.HGM 0` at the same camera pose, eye, projection, exposure and resolution. Inspect thin edges and surfaces that become visible as the camera moves.
5. For performance reports, record fresh geometry renders separately from stereo output frames. Report the GPU, scan, camera trajectory, resolution per eye, frame-time percentiles and whether a physical headset was used.

## Limits

These checks establish import and renderer selection. They do not establish headset latency, a particular FPS, moving-frame colour or texture accuracy, or performance in a cooked application. Earlier measurements of the development demo should not be attributed to this release. The native hierarchy builder can group splats differently from the earlier offline builder. The reference for future fidelity tests is a fresh render of the same Gaussian asset.
