# PulseGS credits and notices

## Original plugin and renderer

**[Nano Gaussian Splatting (NanoGS)](https://github.com/TimChen1383/NanoGaussianSplatting) by [Tim Chen (TimChen1383)](https://github.com/TimChen1383) and [the NanoGS contributors](https://github.com/TimChen1383/NanoGaussianSplatting/graphs/contributors)**

**Copyright (c) 2026 TimChen** · [Original MIT license, reproduced in full](LICENSE-NanoGS.txt) · [Upstream license](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/LICENSE)

PulseGS is an independent fork of NanoGS. The NanoGS team built the Unreal plugin that this work extends. Their source and shaders remain a substantial part of every build. The upstream project has its own authors, releases and support channels. PulseGS is maintained separately. Please direct questions about this fork to its maintainers.

| Part of the plugin | Work inherited from NanoGS | Changes in PulseGS |
| --- | --- | --- |
| Editor and import | PLY reader, Gaussian asset factory, thumbnail renderer, asset actions, actor factory, drag-and-drop placement | Runs a native hierarchy bake on eligible imports and stores the result with the asset |
| Scene integration | Actor, component, scene proxy, view extension, resource ownership and renderer hooks | Adds per-eye state, stereo eligibility checks and cache management |
| Splat representation | Asset serialization, packed GPU records, colour data and spherical harmonics | Extends the asset with optional hierarchy data and source checks |
| Visibility and sorting | Nanite-style cluster hierarchy, screen-space error selection, culling, compaction, global accumulation and GPU radix sorting | Adds dense visibility and shared ordering for compatible stereo views, plus a separate detail hierarchy |
| Drawing | Gaussian projection, colour evaluation, rasterization and compositing shaders | Adds paired projection, saved colour/depth layers, reprojection, repairs and stationary refinement |

NanoGS's original cluster mode remains in the code. The Pulse path uses its own hierarchy with upstream Nanite-style clustering disabled. The original module names, reflected class names and shader include namespace are retained. See the [file-level comparison](UPSTREAM.md) for the exact upstream reference and file histories.

## Suggested acknowledgement

> We used PulseGS, an independent extension of Tim Chen and contributors’ Nano Gaussian Splatting (NanoGS) plugin for Unreal Engine. NanoGS supplied the Gaussian asset pipeline, rendering architecture, GPU sorting and rasterization. PulseGS extended that implementation for adaptive stereo rendering and depth-based reprojection.

When reporting results, link [NanoGS](https://github.com/TimChen1383/NanoGaussianSplatting) directly and identify the PulseGS revision and settings separately. Please credit the capture and training teams for any field data used in a study.

## Unreal Engine

PulseGS uses Unreal® Engine. Unreal® is a trademark or registered trademark of Epic Games, Inc. in the United States of America and elsewhere.

Unreal® Engine, Copyright 1998 – 2026, Epic Games, Inc. All rights reserved.

Existing Epic notices in the inherited files have been preserved. Unreal Engine is a separate dependency under [Epic’s terms](https://www.unrealengine.com/eula/unreal). This repository does not provide an Unreal Engine installation or a license to Epic’s technology.

## License scope

Keep the original NanoGS copyright and permission notice with copies or substantial portions of the upstream software, including plugin distributions. The upstream text is preserved exactly as retrieved from the reference revision.

The [MIT license](LICENSE) covers the PulseGS additions and the original NanoGS code. Copyright (c) 2026 PulseGS contributors applies to the additions. Copyright (c) 2026 TimChen applies to NanoGS. The [unmodified upstream license](LICENSE-NanoGS.txt) is included separately. Keep both copyright notices and the MIT permission notice with copies or substantial portions of the software.
