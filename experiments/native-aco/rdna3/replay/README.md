# Navi 31 offline replay

The Windows x64 host renders a moving scene in D3D12, sends the same frame sequence to the upstream and candidate plugins, and reads back full images. The launcher compares the inputs, real outputs and every generated phase in batches 0–3 and 64–71. It checks the reported GPU route and runs timing only after the comparisons pass. The standalone host here omits development-only profiling hooks and the interactive viewer.

## Build and run

Use an x64 Visual Studio 2026 developer prompt with Python 3.9+, the Windows SDK including `fxc`, .NET Framework 4.5 or newer and the Vulkan-Headers submodule. Build the plugin using the [repository instructions](../../../../README_EN.md) first.

From the repository root, for the v5 tail test build run

```bat
python experiments\native-aco\rdna3\replay\build.py --tail-test --plugin bin\Release\dlssg_to_xefg_intel_is_better.dll
obj\replay\tail\Run-Navi31.exe
```

For a standard build, omit `--tail-test` and use `obj\replay\standard\Run-Navi31.exe`. Add `--all` to the launcher command to include the other 13 output sizes. Run one instance at a time on a native D3D12 adapter with PCI ID `1002:744C`. Close games and save work before testing experimental kernels. Do not put these files in a game directory.

The tail test starts with `backrooms-3x`, a synthetic replay of the reported 7900 XTX settings. It uses 2560×1440 R10 output, 1536×864 depth and motion vectors, unit motion scale and two generated phases. It checks all four combinations of direct output and fusion. A gfx1201 layout simulation cannot exercise the gfx1100 entry instructions.

## External inputs

Before running, put the original P0 replay's unmodified `runtime` directory in `obj\replay\runtime`. The five required files and their exact digests are in [runtime.sha256](runtime.sha256). The upstream reference DLL is named `master.dll`. The build script combines this list with hashes of the newly built host and the selected plugin. The launcher checks the staged copies. Do not substitute a personal game configuration or regenerate expected hashes to suppress a mismatch.

The Intel libraries, upstream binary and prepared scene are external. Building the host does not require them. Replaying the reference sequence requires the original fixtures. The P0 scene uses [Littlest Tokyo by Glen Fox (glenatron)](https://sketchfab.com/3d-models/littlest-tokyo-94b24a60dc1b48248de50bf087c0f042), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), with converted geometry and textures, animation sampled at 48 Hz, simplified glass and omitted outline meshes.

## Read the results

Open `summary.txt` in the timestamped result ZIP. `full` uses separate composition and a copy, `direct` skips the copy, `fusion` combines the tail and composition, and `both` enables both changes. The tail test compares `full` and `fusion` for timing. GPU milliseconds per pair sum all generated phases between two real frames. A pass covers only sampled frames on the tested adapter. If the result says CHECK or STOP, leave experimental options off and inspect the logs. Check paths for personal information before sharing. There is no automatic upload.
