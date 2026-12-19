# Source and build notes

This snapshot is derived from [FakeMichau/dlssg-to-xefg at 7b98268](https://github.com/FakeMichau/dlssg-to-xefg/commit/7b98268dae7fd9adc9c972df01e9de7024a929e2). It adds dedicated GPU kernels for gfx1201 and experimental gfx1100 support, device checks, routing, diagnostics and documentation. The original [GPLv3 license](LICENSE) and source notices are retained.

The plugin build uses the pinned Vulkan-Headers and dxil-spirv submodules. The AMD D3D extension headers, Intel runtime DLLs, OptiScaler and game files are external dependencies. Obtain them from their respective providers.

## GPU resources

The two resource lists in [NativeAco.rc](src/NativeAco.rc) and [NativeAcoNavi31.rc](src/NativeAcoNavi31.rc) select the precompiled resources linked into the plugin. The Windows build consumes them directly. The [kernel sources](experiments/native-aco/kernels) and offline compiler scripts document parts of their generation. Rebuilding every GPU object independently also requires development fixtures and compiler builds not included here.

## Measurements

The linked reports are excerpts from earlier tests. Private traces, raw logs and development archives are excluded. The reports describe the tested builds, and do not certify a new local build.
