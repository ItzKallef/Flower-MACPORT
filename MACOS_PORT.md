# Flower Engine on macOS (MoltenVK)

Status: **first-pass port, NOT yet compiled or run on a Mac** (it was done in a Linux sandbox with no Vulkan headers).
Expect to fix a few compile errors and some runtime issues on first build; the list of known risks is at the bottom.

## Build / run
1. Install Xcode 16+ (needs libc++ `std::format`), `brew install cmake`.
2. Install the LunarG Vulkan SDK for macOS (loader + MoltenVK + `glslc` + validation layers).
3. `./build_macos.sh` then `./run_macos.sh`
   (`run_macos.sh` runs from `install/`, which the engine needs, and sets `MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS=1` for bindless).

Shaders are compiled at first launch with `glslc` (found via `r.RHI.ShaderCompilerPath`, `$VULKAN_SDK/bin`, then `PATH`).
The bundled `install/tool/glslc.exe` is Windows only and is ignored.

## What was changed and why
| Area | Change |
|---|---|
| `CMakeLists.txt` | macOS deployment target 14, `-mbig-obj` only for MinGW, `run` target, nativefiledialog links AppKit/ObjC |
| `instance.cpp` | Enables `VK_KHR_portability_enumeration` + `ENUMERATE_PORTABILITY` flag (otherwise MoltenVK is invisible to the loader) |
| `device.cpp` | Enables `VK_KHR_portability_subset`; every requested feature is checked against `vkGetPhysicalDeviceFeatures2` and dropped (with a warning) if missing; only a few are fatal (dynamic rendering, sync2, descriptor indexing). Extended-dynamic-state-3 made optional. Ray tracing forced off on portability devices |
| Queues | MoltenVK exposes very few queues. Engine wanted >=3 graphics, >=2 compute, >=1 copy. Missing ones now alias an existing `VkQueue`, and all submit/present/wait-idle calls take `lockQueues()` (a no-op lock unless aliased) |
| `vkCmdDrawIndirectCount` | Not available in MoltenVK. New `cmdDrawIndirectCountCompat()` falls back to `vkCmdDrawIndirect(maxDrawCount)`. The GPU-culled command buffers are zero-filled first so culled entries are `instanceCount==0` no-ops (static mesh prepass/gbuffer; shadow pass already did this) |
| `gl_DrawID` | Not supported on Metal. The vertex shaders now use `gl_InstanceIndex`; the command's `objectId` already sits in the `firstInstance` slot and `instanceCount==1`, so it is identical on every driver (also still works on Windows) |
| RT passes | `rtPipe` creation in SSGI and SDSM shadow passes gated on `bSupportRaytrace`; `tlasPrepare` returns early when RT is off. RT-only shaders (`rt_*.glsl`, `ssgi_rt`, `pt_reference`, `slam_tsdf`) are never compiled on Mac |
| `shader.cpp` | POSIX shader-compile path (`posix_spawnp`, no shell) replacing the Windows-only `ShellExecuteEx` one |
| `utils.h` | `__debugbreak` shim for clang |

## Features that are OFF on Mac (by design)
Hardware ray tracing: RT shadows, RT GI/reflections, path-tracing reference, TLAS/BLAS building (Metal RT is not exposed through MoltenVK).
The software paths (cascaded/SDSM shadows, SSGI, SSSR, SSAO, atmosphere, clouds, TAA, bloom, tonemapper) are unaffected.

## Known risks to check on first run
1. **Compile errors**: untested code. Most likely spots: `device.cpp`, `shader.cpp` (`utf8::utf32to8` include), `context.h` (`<mutex>`).
2. **Bindless descriptors** (`BindlessTextureMaxCount=20000`, SSBO 10000): needs Metal argument buffers tier 2 (Apple Silicon is fine; older Intel/AMD Macs may not be). If it fails at descriptor-set creation, lower the three `r.RHI.Bindless*MaxCount` in `install/config/*.ini`.
3. **Aliased queues**: async upload/compute now share one `VkQueue`. A cross-queue wait on work submitted *later* on the same queue would deadlock; I did not see such a pattern but did not audit every semaphore.
4. **FSR2** (`renderer/ffx-fsr2-api`) was not touched; it may need features MoltenVK lacks. Keep `r.viewport.screenpercentage=1` first.
5. **`drawIndirectFirstInstance`**: the DrawID replacement needs it. It is only warned about, not fatal, if the driver lacks it.
6. **Many multi-draw calls**: without indirect-count, MoltenVK executes `objectCount` indirect draws one by one; heavy scenes will be slower than on Windows.
7. Secondary ImGui viewport windows (`imgui_impl_vulkan.cpp`) submit directly on the main queue without `lockQueues()`.
8. Validation layer messages are noisy under MoltenVK; set `r.RHI.OpenValidation=false` in the ini if so.
