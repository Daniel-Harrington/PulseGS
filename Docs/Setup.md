# PulseGS setup and troubleshooting

[PulseGS](../README.md) · [Preview checks](../TESTING.md) · [Renderer settings](RendererSettings.ini)

## Use the prebuilt editor

Extract the Win64 archive and open `PulseStarter.uproject` with UE 5.7.4 (build 47537391). The project includes a blank map and prebuilt editor DLLs. Bring your own scan. After importing, save the map, close Unreal and run `PreviewStereo.cmd` from the project folder. Set its `EDITOR` variable if you installed Unreal outside the default path. This launches a two-eye desktop game view with `stat fps` and the headset disabled.

## Install from source

1. Close Unreal. Back up any project that already uses NanoGS. Move the original NanoGS plugin outside Unreal's plugin search paths and disable its project entry before installing the fork. Both provide the same modules. Keep only one installed.
2. Place this repository at `YourProject/Plugins/PulseGS`. Check that the descriptor is directly at `Plugins/PulseGS/PulseGS.uplugin`. Use a UE 5.7 C++ project with the Windows C++ build tools installed.
3. Enable `PulseGS` in the project's plugin list and build your project's **Development Editor** target. The module names remain `NanoGS` and `NanoGSEditor` to preserve the existing reflected names. A project that lists the plugin by name should use `PulseGS`.
4. Open Unreal. Under **Edit → Plugins**, confirm that PulseGS is enabled. Use the settings below before testing in stereo. Reimport old assets to generate the embedded hierarchy. Keep backups before migrating or reverting assets.

To build a plugin package separately, set `UE_ROOT` to your Unreal installation directory and run this from the repository root in a Windows command prompt. Choose a new empty output directory outside the checkout.

```bat
"%UE_ROOT%\Engine\Build\BatchFiles\RunUAT.bat" BuildPlugin -Plugin="%CD%\PulseGS.uplugin" -Package="%TEMP%\PulseGS-Preview-Win64" -TargetPlatforms=Win64
```

## Try a scan

1. Import a **binary little-endian 3D Gaussian PLY** into the Content Browser. A regular point cloud lacks the Gaussian parameters. Use spherical harmonics degree 3 for the tested route. Leave NanoGS cluster mode disabled.
2. Wait for the bake. The imported asset's **Has Pulse Tree** property indicates whether it contains a hierarchy. Save the asset, drag it into the level and press **F** to frame it. Adjust the player start for the capture. The importer assumes metres and maps PLY coordinates (x, y, z) to Unreal centimetres (100z, 100x, −100y).
3. Test with a single visible static scan in a two-eye game view. The ordinary editor viewport is monoscopic. Look in the Output Log for `HGM_READY`, `GS_PULSE active` and, while stationary, `GS_SETTLE`. Reopen the saved map and check for `PULSE_TREE loaded`.

### Settings for the tested path

Use deferred rendering, separate stereo views, single-sample depth and FXAA. Disable temporal upscaling, motion blur, ray tracing, dynamic GI, reflections, distance-field AO and instanced stereo. See [the reference settings](RendererSettings.ini) for the tested values. Merge only settings relevant to your project. A post-process material or another consumer of motion vectors can also block reuse. The log entry `NanoGS motion vectors` explains many fallback cases.

The accelerated path requires one eligible visible asset. Additional scans or incompatible effects can cause fallback to conventional rendering. DC-only and OceanXL inputs skip the hierarchy bake. The import hierarchy adds approximately 58 bytes per splat on disk and uses extra GPU memory. Large scenes also need enough system memory for import.

| Control | Effect |
| --- | --- |
| `gs.HGM 0` | Use full splats and disable Pulse reprojection |
| `gs.HGM 3` | Restore the default Detail preset |
| `-GSNoMicro` | Launch without the small-motion policy |
| `-GSNoPulse` | Launch with the Pulse preset disabled |

## Asset and rendering controls

[Tim Chen's video](https://www.youtube.com/watch?v=5nyo6cfvio0) shows the original NanoGS import workflow. These settings help distinguish the inherited NanoGS controls from the PulseGS stereo path.

| Setting | Starting point | When to change it |
| --- | --- | --- |
| SH Order | 3 | Lower orders reduce view-dependent colour detail. Order 0 prevents the Pulse hierarchy path. |
| Splat Scale | 1 | Changes the footprint of each Gaussian. Leave at 1 for coverage comparisons. |
| Opacity Scale | 1 | Changes compositing. Leave at 1 when comparing colour. |
| LOD Error Threshold | Default | Applies to NanoGS cluster selection. PulseGS uses a separate hierarchy. |
| Sort Every Nth Frame | Default | Use the Pulse controls above for stereo refresh experiments. |
| Enable Frustum Culling | Default | PulseGS performs its own visibility checks. |

### Cluster debugging and memory

The cluster commands below apply to NanoGS cluster assets. They do not visualize the Pulse tree.

| Console command | Purpose | Reset |
| --- | --- | --- |
| `gs.ShowClusterBounds 1` | Display cluster bounds | `gs.ShowClusterBounds 0` |
| `gs.DebugForceLODLevel 1` | Inspect a fixed cluster level | `gs.DebugForceLODLevel -1` |
| `gs.MaxRenderBudget 3000000` | Cap visible splats for a memory test. This can omit splats and prevent Pulse activation. | `gs.MaxRenderBudget 0` |

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Unreal reports duplicate modules | Remove the second plugin from both engine and project search paths. Keep `NanoGS` and `NanoGSEditor` as module names inside PulseGS. |
| No **Has Pulse Tree** after import | Check the PLY format and SH degree. Reimport with NanoGS clusters off. Look for `PULSE_BAKE`, save, then reopen and check `PULSE_TREE loaded`. |
| No `GS_PULSE active` | Use two separate eye views, one visible scan without cluster data, `gs.HGM 3` and `gs.MaxRenderBudget 0`. Check the log for `NanoGS motion vectors`. |
| Ghosting around transparent splats | Try FXAA and turn off temporal upscaling. Compare with `gs.HGM 0` at the same pose to isolate reprojection errors. |
| Large scenes exceed VRAM | Begin with a smaller scan. If you divide a site into tiles, stream one visible tile at a time to retain the Pulse path. |

[Upstream NanoGS](https://github.com/TimChen1383/NanoGaussianSplatting#best-practice) recommends splitting large scenes for culling. PulseGS currently needs one visible scan for paired reprojection. If several tiles must be visible together, profile the fallback and check for missing detail before setting a render budget.

For a useful bug report, include the engine build, GPU, splat count, SH degree, resolution per eye, active controls and relevant log lines. Specify whether you used desktop emulation or a physical headset.
