# NanoGS source comparison

[Tim Chen and the NanoGS contributors](https://github.com/TimChen1383/NanoGaussianSplatting) created the original plugin. The complete [NanoGS MIT notice](LICENSE-NanoGS.txt) travels with this fork.

Reference revision [`075e7cee956958b22bce2593b03f01bb3961fd8a`](https://github.com/TimChen1383/NanoGaussianSplatting/commit/075e7cee956958b22bce2593b03f01bb3961fd8a) · [Upstream plugin tree](https://github.com/TimChen1383/NanoGaussianSplatting/tree/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS) · [Commit history](https://github.com/TimChen1383/NanoGaussianSplatting/commits/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS)

All 52 files in the local baseline matched the upstream Git blob IDs at this revision after converting CRLF to LF for text files. The icon was compared as binary. This identifies matching file contents. The original checkout history was unavailable.

At the preview snapshot, 26 files are unchanged and 26 have changes, including the renamed descriptor. Every file in the table carries forward work from NanoGS. A modified entry can include a small compatibility change or a substantial rewrite.

| PulseGS file | Status | Original file at the pinned revision |
| --- | --- | --- |
| [PulseGS.uplugin](PulseGS.uplugin) | Renamed and modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/NanoGS.uplugin) |
| [Resources/Icon128.png](Resources/Icon128.png) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Resources/Icon128.png) |
| [Shaders/Private/CalcDistances.usf](Shaders/Private/CalcDistances.usf) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/CalcDistances.usf) |
| [Shaders/Private/CalcViewData.usf](Shaders/Private/CalcViewData.usf) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/CalcViewData.usf) |
| [Shaders/Private/ClusterCulling.usf](Shaders/Private/ClusterCulling.usf) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/ClusterCulling.usf) |
| [Shaders/Private/CompactSplats.usf](Shaders/Private/CompactSplats.usf) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/CompactSplats.usf) |
| [Shaders/Private/GaussianDataTypes.ush](Shaders/Private/GaussianDataTypes.ush) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/GaussianDataTypes.ush) |
| [Shaders/Private/GaussianSplatComposite.usf](Shaders/Private/GaussianSplatComposite.usf) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/GaussianSplatComposite.usf) |
| [Shaders/Private/GaussianSplatRendering.usf](Shaders/Private/GaussianSplatRendering.usf) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/GaussianSplatRendering.usf) |
| [Shaders/Private/GaussianSplatting.ush](Shaders/Private/GaussianSplatting.ush) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/GaussianSplatting.ush) |
| [Shaders/Private/GlobalAccumulatorPrefixSum.usf](Shaders/Private/GlobalAccumulatorPrefixSum.usf) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/GlobalAccumulatorPrefixSum.usf) |
| [Shaders/Private/PrepareIndirectArgs.usf](Shaders/Private/PrepareIndirectArgs.usf) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/PrepareIndirectArgs.usf) |
| [Shaders/Private/RadixSort.usf](Shaders/Private/RadixSort.usf) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/RadixSort.usf) |
| [Shaders/Private/SphericalHarmonics.ush](Shaders/Private/SphericalHarmonics.ush) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Shaders/Private/SphericalHarmonics.ush) |
| [Source/NanoGS/NanoGS.Build.cs](Source/NanoGS/NanoGS.Build.cs) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/NanoGS.Build.cs) |
| [Source/NanoGS/Private/GaussianClusterBuilder.cpp](Source/NanoGS/Private/GaussianClusterBuilder.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianClusterBuilder.cpp) |
| [Source/NanoGS/Private/GaussianGlobalAccumulator.cpp](Source/NanoGS/Private/GaussianGlobalAccumulator.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianGlobalAccumulator.cpp) |
| [Source/NanoGS/Private/GaussianSplatActor.cpp](Source/NanoGS/Private/GaussianSplatActor.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatActor.cpp) |
| [Source/NanoGS/Private/GaussianSplatAsset.cpp](Source/NanoGS/Private/GaussianSplatAsset.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatAsset.cpp) |
| [Source/NanoGS/Private/GaussianSplatComponent.cpp](Source/NanoGS/Private/GaussianSplatComponent.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatComponent.cpp) |
| [Source/NanoGS/Private/GaussianSplatRenderData.cpp](Source/NanoGS/Private/GaussianSplatRenderData.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatRenderData.cpp) |
| [Source/NanoGS/Private/GaussianSplatRenderer.cpp](Source/NanoGS/Private/GaussianSplatRenderer.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatRenderer.cpp) |
| [Source/NanoGS/Private/GaussianSplatSceneProxy.cpp](Source/NanoGS/Private/GaussianSplatSceneProxy.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatSceneProxy.cpp) |
| [Source/NanoGS/Private/GaussianSplatShaders.cpp](Source/NanoGS/Private/GaussianSplatShaders.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatShaders.cpp) |
| [Source/NanoGS/Private/GaussianSplatViewExtension.cpp](Source/NanoGS/Private/GaussianSplatViewExtension.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/GaussianSplatViewExtension.cpp) |
| [Source/NanoGS/Private/NanoGS.cpp](Source/NanoGS/Private/NanoGS.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/NanoGS.cpp) |
| [Source/NanoGS/Private/PLYFileReader.cpp](Source/NanoGS/Private/PLYFileReader.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Private/PLYFileReader.cpp) |
| [Source/NanoGS/Public/GaussianClusterBuilder.h](Source/NanoGS/Public/GaussianClusterBuilder.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianClusterBuilder.h) |
| [Source/NanoGS/Public/GaussianClusterTypes.h](Source/NanoGS/Public/GaussianClusterTypes.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianClusterTypes.h) |
| [Source/NanoGS/Public/GaussianDataTypes.h](Source/NanoGS/Public/GaussianDataTypes.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianDataTypes.h) |
| [Source/NanoGS/Public/GaussianGlobalAccumulator.h](Source/NanoGS/Public/GaussianGlobalAccumulator.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianGlobalAccumulator.h) |
| [Source/NanoGS/Public/GaussianSplatActor.h](Source/NanoGS/Public/GaussianSplatActor.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatActor.h) |
| [Source/NanoGS/Public/GaussianSplatAsset.h](Source/NanoGS/Public/GaussianSplatAsset.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatAsset.h) |
| [Source/NanoGS/Public/GaussianSplatComponent.h](Source/NanoGS/Public/GaussianSplatComponent.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatComponent.h) |
| [Source/NanoGS/Public/GaussianSplatRenderData.h](Source/NanoGS/Public/GaussianSplatRenderData.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatRenderData.h) |
| [Source/NanoGS/Public/GaussianSplatRenderer.h](Source/NanoGS/Public/GaussianSplatRenderer.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatRenderer.h) |
| [Source/NanoGS/Public/GaussianSplatSceneProxy.h](Source/NanoGS/Public/GaussianSplatSceneProxy.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatSceneProxy.h) |
| [Source/NanoGS/Public/GaussianSplatShaders.h](Source/NanoGS/Public/GaussianSplatShaders.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatShaders.h) |
| [Source/NanoGS/Public/GaussianSplatViewExtension.h](Source/NanoGS/Public/GaussianSplatViewExtension.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/GaussianSplatViewExtension.h) |
| [Source/NanoGS/Public/NanoGS.h](Source/NanoGS/Public/NanoGS.h) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/NanoGS.h) |
| [Source/NanoGS/Public/PLYFileReader.h](Source/NanoGS/Public/PLYFileReader.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGS/Public/PLYFileReader.h) |
| [Source/NanoGSEditor/NanoGSEditor.Build.cs](Source/NanoGSEditor/NanoGSEditor.Build.cs) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/NanoGSEditor.Build.cs) |
| [Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.cpp](Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.cpp) |
| [Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.h](Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/ActorFactoryGaussianSplat.h) |
| [Source/NanoGSEditor/Private/GaussianSplatAssetFactory.cpp](Source/NanoGSEditor/Private/GaussianSplatAssetFactory.cpp) | Modified | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/GaussianSplatAssetFactory.cpp) |
| [Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.cpp](Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.cpp) |
| [Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.h](Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/GaussianSplatAssetTypeActions.h) |
| [Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.cpp](Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.cpp) |
| [Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.h](Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/GaussianSplatThumbnailRenderer.h) |
| [Source/NanoGSEditor/Private/NanoGSEditorModule.cpp](Source/NanoGSEditor/Private/NanoGSEditorModule.cpp) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Private/NanoGSEditorModule.cpp) |
| [Source/NanoGSEditor/Public/GaussianSplatAssetFactory.h](Source/NanoGSEditor/Public/GaussianSplatAssetFactory.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Public/GaussianSplatAssetFactory.h) |
| [Source/NanoGSEditor/Public/NanoGSEditorModule.h](Source/NanoGSEditor/Public/NanoGSEditorModule.h) | Unchanged | [NanoGS source](https://github.com/TimChen1383/NanoGaussianSplatting/blob/075e7cee956958b22bce2593b03f01bb3961fd8a/Plugins/NanoGS/Source/NanoGSEditor/Public/NanoGSEditorModule.h) |

## Additional source and shader files

These 39 paths are absent from the local NanoGS baseline. Path differences describe the implementation layout. They do not establish authorship of every line or research novelty. The files depend on NanoGS interfaces, data structures and rendering code.

- [Shaders/Private/DenseVisibility.usf](Shaders/Private/DenseVisibility.usf)
- [Shaders/Private/FoveationGroups.usf](Shaders/Private/FoveationGroups.usf)
- [Shaders/Private/GaussianPointerOverlay.usf](Shaders/Private/GaussianPointerOverlay.usf)
- [Shaders/Private/GaussianTiled.usf](Shaders/Private/GaussianTiled.usf)
- [Shaders/Private/HGMSelect.usf](Shaders/Private/HGMSelect.usf)
- [Shaders/Private/LayerReplay.usf](Shaders/Private/LayerReplay.usf)
- [Shaders/Private/LinearSplat.ush](Shaders/Private/LinearSplat.ush)
- [Shaders/Private/MirrorOrder.usf](Shaders/Private/MirrorOrder.usf)
- [Shaders/Private/Motion.usf](Shaders/Private/Motion.usf)
- [Shaders/Private/PairedView.ush](Shaders/Private/PairedView.ush)
- [Shaders/Private/Pulse.usf](Shaders/Private/Pulse.usf)
- [Shaders/Private/RepairTiles.usf](Shaders/Private/RepairTiles.usf)
- [Shaders/Private/ValidationDepth.usf](Shaders/Private/ValidationDepth.usf)
- [Source/NanoGS/Private/DenseVisibility.cpp](Source/NanoGS/Private/DenseVisibility.cpp)
- [Source/NanoGS/Private/GaussianAdaptive.inl](Source/NanoGS/Private/GaussianAdaptive.inl)
- [Source/NanoGS/Private/GaussianAlgorithmValidation.cpp](Source/NanoGS/Private/GaussianAlgorithmValidation.cpp)
- [Source/NanoGS/Private/GaussianFoveation.cpp](Source/NanoGS/Private/GaussianFoveation.cpp)
- [Source/NanoGS/Private/GaussianFoveation.h](Source/NanoGS/Private/GaussianFoveation.h)
- [Source/NanoGS/Private/GaussianFrameValidation.cpp](Source/NanoGS/Private/GaussianFrameValidation.cpp)
- [Source/NanoGS/Private/GaussianFrameValidation.h](Source/NanoGS/Private/GaussianFrameValidation.h)
- [Source/NanoGS/Private/GaussianLayerReplay.cpp](Source/NanoGS/Private/GaussianLayerReplay.cpp)
- [Source/NanoGS/Private/GaussianLayerReplay.h](Source/NanoGS/Private/GaussianLayerReplay.h)
- [Source/NanoGS/Private/GaussianMicro.inl](Source/NanoGS/Private/GaussianMicro.inl)
- [Source/NanoGS/Private/GaussianMotion.inl](Source/NanoGS/Private/GaussianMotion.inl)
- [Source/NanoGS/Private/GaussianPackedGPUAsset.cpp](Source/NanoGS/Private/GaussianPackedGPUAsset.cpp)
- [Source/NanoGS/Private/GaussianPointerOverlay.cpp](Source/NanoGS/Private/GaussianPointerOverlay.cpp)
- [Source/NanoGS/Private/GaussianPulse.inl](Source/NanoGS/Private/GaussianPulse.inl)
- [Source/NanoGS/Private/GaussianRepairTiles.inl](Source/NanoGS/Private/GaussianRepairTiles.inl)
- [Source/NanoGS/Private/GaussianSettle.inl](Source/NanoGS/Private/GaussianSettle.inl)
- [Source/NanoGS/Private/GaussianStrips.inl](Source/NanoGS/Private/GaussianStrips.inl)
- [Source/NanoGS/Private/GaussianTiledRenderer.cpp](Source/NanoGS/Private/GaussianTiledRenderer.cpp)
- [Source/NanoGS/Private/GaussianTiledRenderer.h](Source/NanoGS/Private/GaussianTiledRenderer.h)
- [Source/NanoGS/Private/HGMFit.h](Source/NanoGS/Private/HGMFit.h)
- [Source/NanoGS/Private/HGMSelection.inl](Source/NanoGS/Private/HGMSelection.inl)
- [Source/NanoGS/Private/PulseBake.cpp](Source/NanoGS/Private/PulseBake.cpp)
- [Source/NanoGS/Public/GaussianFoveationFocus.h](Source/NanoGS/Public/GaussianFoveationFocus.h)
- [Source/NanoGS/Public/GaussianMotionStats.h](Source/NanoGS/Public/GaussianMotionStats.h)
- [Source/NanoGS/Public/GaussianPackedGPUAsset.h](Source/NanoGS/Public/GaussianPackedGPUAsset.h)
- [Source/NanoGS/Public/GaussianPointerOverlay.h](Source/NanoGS/Public/GaussianPointerOverlay.h)
