# Blender DLSS 5 Fork (Blender 5.3.1 + Native DLSS 5 Neural Rendering)

**English** | [简体中文](README_CN.md)

A custom fork built from official **Blender 5.3.1** (upstream commit `6dba84d904e6`, branch `blender-v5.3-release`), featuring a native C++ **NVIDIA DLSS 5 Neural Rendering** compositor node (`CompositorNodeDLSS5`) and real-time viewport/editor performance HUD overlays, without bundling any proprietary NVIDIA runtime DLLs.

---

## Key Features

- **Native C++ In-Memory Pipeline (Zero Temporary EXR Disk I/O + Multi-Threaded Strip Acceleration)**
  Runs directly in memory within Blender's Compositor (CPU / GPU) and **3D Viewport Compositor**, eliminating the need for traditional Python add-ons that hijack render output to read and write temporary multi-channel EXR files. Uses L1/L2-cache-resident multi-threaded scanline-strip OCIO forward/inverse transforms, per-stream persistent 64-byte-aligned scratch pools, and native FP16/FP32 GPU texture transfers to minimize `prep` and `out` non-inference overhead. Any downstream compositing nodes—such as `Glare` or color grading—can be chained normally after the `DLSS 5` node.
- **No Proprietary DLLs Bundled (Strict GPL-3.0 Compliance)**
  This repository and its build artifacts do **not** include `nvngx_dlssnr.dll`. The node UI itself remains clean with no path input fields; select the DLL once under **`Edit → Preferences → System → NVIDIA DLSS 5`** (or `File Paths → Render`) and it persists automatically across sessions. When unspecified or missing, both the node and the bottom-right overlay HUD clearly display **`No DLSS`**.
- **Vulkan Compute-to-Compute SSBO Barrier Fix for RTX 50 Series (`v5.3.1-r6`)**
  Hardens Vulkan `VKCommandBuilder` so subsequent compute dispatches reading an SSBO modified earlier in the same render graph submission (such as EEVEE's `Select → Sort → Zbin → Tiles` light culling chain and VSM shadow passes) always receive an explicit `COMPUTE / SHADER_WRITE → COMPUTE / SHADER_READ` memory barrier. Completely eliminates intermittent black-skin / vanishing-local-lights frames on NVIDIA Blackwell (RTX 50-series) Vulkan drivers during long EEVEE animation renders, with zero impact on graphics passes or render speed.
- **Independent Per-Node DLSS 5 Streams & Automatic VRAM Lifecycle (`v5.3.1-r5`)**
  Each DLSS 5 node instance—across multiple nodes in one tree, multiple instances of the same Node Group (`ComputeContextHash`), multiple scenes, Stereo/Multi-View, and Viewport vs. Final Render—maintains its own isolated D3D12 targets, NGX Feature handle (`{stream, pass}`), and temporal history. Eliminates temporal cross-talk and per-frame feature rebuild thrashing, automatically releases closed scenes' GPU resources, enforces LRU stream caps (16 render / 8 viewport), and yields the viewport stream during active `F12` / `Ctrl+F12` renders.
- **Full FP32/FP16 `NaN`/`Inf` Protection & Motion Blur Empty-Vector Guard (`v5.3.1-r5`)**
  Sanitizes non-finite input/mask/alpha values across both Full FP32 and Half FP16 paths (including `Preserve HDR` and `Mask = 0` passthrough) while preserving valid HDR highlights above `1.0`, preventing single-pixel `NaN`/`Inf` anomalies from exploding downstream `Glare (Bloom)` frames. Also hardens Vulkan `VKTexturePool` aliased-image initial stamps (`stamp = 1`) and warns in both the node UI and bottom-right HUD whenever Render `Motion Blur` silently zeroes Blender's `Vector` pass.
- **Runtime Model Hot-Swapping (Live NGX Feature Rebuild)**
  Switching `Preset` (such as `Original (Honest Tench)` and `Optimized (FP8)`) or `Style` (`Standard` / `Natural` / `Cinematic`) at the same resolution automatically synchronizes the GPU and releases/recreates the NGX Feature immediately without requiring a restart.
- **Full Tuning Parameters & Masking Support**
  Supports scalar or image-level `Mask` blending, `Depth` guidance, `Motion` vector guidance, extended `0 ~ 2` strength sliders, temporal history and scene-cut detection (`Temporal` panel), and HDR/color preservation (`Advanced` panel).
- **Native Real-Time Performance HUD Overlay (Bottom-Right)**
  A native **`DLSS 5`** toggle is built into the top-right **Overlays** menu of all three editors below, displaying real-time FPS, per-stage timing (`prep / dlss / out ms`), resolution, active model and style, guide pass status, and GPU model in the bottom-right corner of the preview area (UI-only overlay; never contaminates rendered output images):
  - **3D Viewport**: `Viewport Overlays` → `Text` → `DLSS 5`
  - **Image Editor (F12 render result / viewer)**: `Overlays` → `Image` → `DLSS 5`
  - **Compositor (Backdrop preview)**: `Overlays` → `DLSS 5`
- **Native Dual-Mode Material Design 3 UI Engine (Classic Default + 4 Built-In Themes)**
  Includes an optional C++ Material Design 3 (`ui_style = MD3`) widget & panel rendering pipeline that preserves Blender's official **`Blender Dark` (`Classic`)** look by default and keeps all original 3D icons 100% intact. Switch to **`MD Dark`**, **`MD Light`** (warm amber), **`Hajimi MD Dark`**, or **`Hajimi MD Light`** (violet) under **`Edit → Preferences → Themes`**—or toggle **`Widget Style: Classic / Material Design 3`** manually—to unlock pill toggle switches, Expressive connected segmented button groups with soft inner corners, tactile sliders with vertical thumb handles, unified rounded tonal panel & node sub-panel cards, luminance-aware timeline playhead labels, and 60fps GPU SDF click ripples (with zero idle overhead).
- **Full Official-Grade Hardware Acceleration**
  Configured to enable full Cycles `CUDA`, `OptiX 8.0`, `DLSS Ray Reconstruction`, `HIP / HIP-RT`, `Intel oneAPI`, `Embree`, `OpenImageDenoise`, `TBB Malloc Proxy`, and `Vulkan` backends.

---

## Quick Start

1. Open **`Edit → Preferences → System → NVIDIA DLSS 5`** (or `File Paths → Render`), and select your local `nvngx_dlssnr.dll` file (or its containing folder) in the **`DLSS 5 DLL`** path field. **You only need to specify this once; it persists automatically across Blender restarts and across all projects.**
2. Open the **Compositor**, enable nodes (or create a compositing node tree), and press `Shift + A` → `Filter` → **`DLSS 5`** to add the node (if no DLL is configured yet, the node and bottom-right overlay display `No DLSS`).
3. Connect the Render Layers `Image` output to the `Image` input of `DLSS 5`, and route its output to `Glare` or `Group Output / Composite`:
   - **Recommended (improves spatial accuracy and animation stability)**: Enable the **Z (Depth)** and **Vector** passes in View Layer properties and connect them to the `Depth` and `Motion` inputs of the `DLSS 5` node.
4. **Enable 3D Viewport live preview**: In the Viewport Shading popover in the top-right corner of the 3D Viewport, set **Compositor** to **`Always`** or **`Camera`**. To monitor real-time FPS and inference timing, enable **`DLSS 5`** under **Viewport Overlays → Text**.
5. **Tip for EEVEE animation rendering (`Ctrl + F12`)**:
   - **Disable Render `Motion Blur`** when feeding the `Vector` pass into `DLSS 5`: Blender silently zeroes out the `Vector` pass whenever `Motion Blur` is enabled, which causes DLSS 5 temporal reprojection flicker (the node UI and HUD will warn you if this occurs). If motion blur is desired, add a compositor **`Vector Blur`** node *after* `DLSS 5` instead.
   - During active final renders, the 3D Viewport DLSS 5 stream automatically yields the GPU and bridge lock to the render stream, and each node maintains its own dedicated D3D12 stream. For maximum EEVEE lighting stability when rendering long animations in the GUI, it is also recommended to enable **`Render → Lock Interface`**.

---

## Node Parameters

| Panel | Parameter / Socket | Description |
| :--- | :--- | :--- |
| **Main** | `Image` / `Depth` / `Motion` / `Mask` | Primary image input, optional Depth (Z) and Motion (Vector) guidance, and a `0..1` local/global blend mask |
| | `Preset` | `Automatic` (defaults to FP8 on 310.9+), `Original (Honest Tench)` (initial full model), `Optimized (FP8)` (lightweight 310.9 FP8 accelerated model), `Preset 3` (reserved slot) |
| | `Style` | `Standard` / `Natural` / `Cinematic` visual style |
| | `Intensity` / `Local Structure` / `Local Tone` | Global neural rendering strength, local structure sharpness, and local tone contrast (soft range `0.0 ~ 2.0`) |
| | `Model Passes` | Number of consecutive iterations per frame (`1 ~ 16`, default `1`) |
| **Custom Skin Detail** | `Custom Skin Detail` / `Skin Detail` | Overrides the model's default skin texture detail strength when enabled (soft range `0.0 ~ 2.0`) |
| **Temporal** | `Temporal History` / `Reset History` | Retains temporal history across consecutive animation frames, or forces a history reset |
| | `Warmup Frames` | Number of warmup iteration frames automatically executed when history is reset (`0 ~ 16`) |
| | `Scene Cut Threshold` | Automatic scene-cut reset threshold based on average frame luminance jumps (`0` disables) |
| | `Invert Motion` / `Motion Scale` | Inverts motion vector direction / scales motion vector magnitude |
| **Advanced** | `Auto Mask` / `Mask Blend Mode` | Built-in auto-mask toggle and explicit `DLSSNR.MaskBlendMode` selection (310.9+) |
| | `Preserve HDR` / `Max Brighten Ratio` | Preservation ratio for linear highlights above `1.0` and maximum brightening multiplier cap |
| | `Color Strength` | Retention of neural rendering color shift (`1.0` applies full color, `0.0` applies luminance changes only while preserving original chroma) |
| | `Pre-Exposure` / `Hide Indicator` | `DLSS.Pre.Exposure` multiplier / automatically crops out and hides the underlying NGX debug watermark |

---

## Architecture & Modified Files

- [`intern/dlss5_bridge/`](intern/dlss5_bridge/)
  - `include/dlss5_bridge.h` & `intern/dlss5_bridge.cpp`: Built separately as `blendlss5_nvngx.dll`, encapsulating D3D12 resource management, thread-pool parallel upload/readback staging, and NGX `Feature 18` invocation with per-stream `{stream, pass}` feature/target isolation and live rebuild on `Preset` / `Style` changes.
  - `include/dlss5_runtime.hh` & `intern/dlss5_runtime.cc`: Static library `bf_intern_dlss5_runtime`, handling thread-safe dynamic loading of the bridge DLL, normalization of the user-specified `nvngx_dlssnr.dll` path, and lock-contention-free real-time performance snapshot tracking (including active stream count and `motion_zeroed_by_mblur` status).
- [`source/blender/nodes/composite/nodes/node_composite_dlss5.cc`](source/blender/nodes/composite/nodes/node_composite_dlss5.cc)
  Native `CompositorNodeDLSS5` node declaration, per-node isolated `StreamManager` (keyed by viewport/render, scene UID, node ID, `ComputeContextHash`, and view name, with closed-scene pruning and LRU eviction), zero-overhead `Motion Blur` empty-`Vector` detection, full FP32/FP16 `NaN`/`Inf` output sanitization, multi-threaded strip OCIO scene-linear/display space round-trip conversion, per-category persistent scratch buffer reuse, native FP16/FP32 GPU texture transfers, fused depth/motion conversion, and HDR highlight/chroma preservation.
- [`source/blender/gpu/vulkan/render_graph/vk_command_builder.cc`](source/blender/gpu/vulkan/render_graph/vk_command_builder.cc) & [`vk_resource_state_tracker.cc`](source/blender/gpu/vulkan/render_graph/vk_resource_state_tracker.cc)
  Tracks buffers written by compute shaders within each Vulkan render graph submission so subsequent compute readers never elide `COMPUTE / SHADER_WRITE → COMPUTE / SHADER_READ` barriers (fixing Blackwell RTX 50-series EEVEE light-culling stale `visible_count == 0` black frames), and initializes aliased `VKTexturePool` images with `stamp = 1` in `add_aliased_image` so initial transfers are never hoisted ahead of prior alias synchronization barriers.
- **DNA / RNA / Preferences / Menus & Overlay HUD**
  - [`source/blender/blenkernel/BKE_node_legacy_types.hh`](source/blender/blenkernel/BKE_node_legacy_types.hh), [`source/blender/makesdna/DNA_node_types.h`](source/blender/makesdna/DNA_node_types.h), [`source/blender/makesrna/intern/rna_nodetree.cc`](source/blender/makesrna/intern/rna_nodetree.cc), [`source/blender/makesrna/intern/rna_userdef.cc`](source/blender/makesrna/intern/rna_userdef.cc)
  - [`source/blender/makesdna/DNA_view3d_types.h`](source/blender/makesdna/DNA_view3d_types.h), [`source/blender/makesdna/DNA_space_enums.h`](source/blender/makesdna/DNA_space_enums.h), [`source/blender/makesrna/intern/rna_space.cc`](source/blender/makesrna/intern/rna_space.cc)
  - [`source/blender/editors/util/ed_draw.cc`](source/blender/editors/util/ed_draw.cc), [`source/blender/editors/space_view3d/view3d_draw.cc`](source/blender/editors/space_view3d/view3d_draw.cc), [`source/blender/editors/space_image/space_image.cc`](source/blender/editors/space_image/space_image.cc), [`source/blender/editors/space_node/node_draw.cc`](source/blender/editors/space_node/node_draw.cc)
  - [`scripts/startup/bl_ui/node_add_menu_compositor.py`](scripts/startup/bl_ui/node_add_menu_compositor.py), [`scripts/startup/bl_ui/space_userpref.py`](scripts/startup/bl_ui/space_userpref.py), [`scripts/startup/bl_ui/space_view3d.py`](scripts/startup/bl_ui/space_view3d.py), [`scripts/startup/bl_ui/space_image.py`](scripts/startup/bl_ui/space_image.py), [`scripts/startup/bl_ui/space_node.py`](scripts/startup/bl_ui/space_node.py)
- **Native Dual-Mode Material Design 3 UI Engine & Built-In Themes (`v5.3.1-r4`)**
  - [`source/blender/makesdna/DNA_theme_types.h`](source/blender/makesdna/DNA_theme_types.h), [`source/blender/makesrna/intern/rna_userdef.cc`](source/blender/makesrna/intern/rna_userdef.cc), [`scripts/startup/bl_ui/space_userpref.py`](scripts/startup/bl_ui/space_userpref.py) (binary-compatible `ThemeUI.ui_style` enum reusing `_pad3`, defaulting to `UI_STYLE_CLASSIC`)
  - [`source/blender/gpu/shaders/gpu_shader_widget_base.bsl.hh`](source/blender/gpu/shaders/gpu_shader_widget_base.bsl.hh), [`source/blender/editors/interface/interface_intern.hh`](source/blender/editors/interface/interface_intern.hh), [`source/blender/editors/interface/interface_draw.cc`](source/blender/editors/interface/interface_draw.cc), [`source/blender/editors/interface/interface_widgets.cc`](source/blender/editors/interface/interface_widgets.cc), [`source/blender/editors/interface/interface_panel.cc`](source/blender/editors/interface/interface_panel.cc), [`source/blender/editors/animation/time_scrub_ui.cc`](source/blender/editors/animation/time_scrub_ui.cc), [`source/blender/editors/space_node/node_draw.cc`](source/blender/editors/space_node/node_draw.cc)
  - [`source/blender/editors/include/ED_screen.hh`](source/blender/editors/include/ED_screen.hh), [`source/blender/editors/screen/area.cc`](source/blender/editors/screen/area.cc), [`source/blender/editors/screen/screen_edit.cc`](source/blender/editors/screen/screen_edit.cc), [`source/blender/editors/interface/interface_handlers.cc`](source/blender/editors/interface/interface_handlers.cc), [`source/blender/windowmanager/intern/wm_draw.cc`](source/blender/windowmanager/intern/wm_draw.cc) (64-bit button-identity-bound SDF click ripples with automatic popup cleanup)
  - [`scripts/presets/interface_theme/`](scripts/presets/interface_theme/): `MD_Dark.xml`, `MD_Light.xml`, `Hajimi_MD_Dark.xml`, `Hajimi_MD_Light.xml`

---

## Building from Source (Windows x64)

### Prerequisites
1. **Visual Studio 2022** (with the "Desktop development with C++" workload, including built-in CMake and Ninja)
2. **Git** (with Git LFS, required to fetch Blender's official precompiled Windows libraries)
3. **Optional GPU SDKs**:
   - NVIDIA [OptiX 8.0+ Headers (`NVIDIA/optix-dev`)](https://github.com/NVIDIA/optix-dev) (enables Cycles OptiX support)
   - NVIDIA [DLSS SDK Headers (`NVIDIA/DLSS`)](https://github.com/NVIDIA/DLSS) (enables Cycles DLSS Ray Reconstruction support)
   - NVIDIA CUDA Toolkit 12.8+ (required if compiling Cycles `.cubin` / `.ptx` GPU kernels from source)

### Build Steps

```bat
:: 1. Clone this repository
git clone https://github.com/lsjllxhc/Blender-DLSS5-fork.git blender
cd blender

:: 2. Fetch Blender 5.3's official Windows x64 precompiled libraries into lib\windows_x64
git clone --depth 1 --branch blender-v5.3-release https://projects.blender.org/blender/lib-windows_x64.git lib/windows_x64

:: 3. Generate Ninja build files and build/install
make.bat full ninja 2022 nobuild
cmake -B ..\build_windows_Full_x64_vc17_Release ^
  -DOPTIX_ROOT_DIR=path/to/optix-dev ^
  -DWITH_CYCLES_DEVICE_OPTIX=ON ^
  -DDLSS_SDK_ROOT=path/to/DLSS ^
  -DWITH_DLSS=ON ^
  -DWITH_CYCLES_DEVICE_HIPRT=ON ^
  -DWITH_CYCLES_DEVICE_ONEAPI=ON ^
  -DWITH_TBB_MALLOC_PROXY=ON
cmake --build ..\build_windows_Full_x64_vc17_Release --target install
```

Once the build completes, `blender.exe` and the bridge library `blendlss5_nvngx.dll` can be found in `..\build_windows_Full_x64_vc17_Release\bin\`.

---

## License & Disclaimer

- This project is modified from [Blender](https://www.blender.org/) and is licensed as a whole under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)**:
  - Full GPL-3.0 license text: [`LICENSE`](LICENSE) and [`doc/license/GPL3-license.txt`](doc/license/GPL3-license.txt)
  - Upstream Blender licensing notes: [`COPYING`](COPYING) and [`doc/license/`](doc/license/)
  - Third-party dependency licenses: [`release/license/license.md`](release/license/license.md)
- **Disclaimer**: This is an unofficial community open-source fork and is not affiliated with the Blender Foundation or NVIDIA Corporation. NVIDIA, GeForce, OptiX, and DLSS are registered trademarks of NVIDIA Corporation. This repository does not distribute any proprietary NVIDIA binaries (such as `nvngx_dlssnr.dll`).
