# Project Organization & Build System

## 1. Architectural Boundary

The repository enforces a strict, one-way boundary between offline asset preparation (**`kitchen`**) and the Vulkan 1.4 engine (**`runtime`**):

* **`shared/`** is the sole contract between both sides—zero external dependencies, pure POD binary headers (`baseTypes.h`) and CPU/GPU ABI structs (`gpuAbi.h`).

* **`kitchen/`** owns all asset parsing, meshlet/LOD DAG generation, texture compression, shader compilation, and archive packing.

* **`runtime/`** never parses source assets (`.obj`, `.gltf`, `.png`), never links `libslang` or `meshoptimizer`, and blindly ingests cooked binary blobs from `cooked/`.

* **`shaders/`** lives at the repository root as first-class source code: it includes `shared/gpuAbi.h` and is compiled offline by `kitchen/shadercook` into `cooked/shaders/*.shdr`.

```
/
├── CMakeLists.txt              # Thin root: global options, shared INTERFACE target, subdirs
├── CMakePresets.json           # runtime-debug, runtime-release, all-debug, all-release
├── docs/
│   ├── vulkan_1_4_gpu_driven_renderer_development_plan.md
│   ├── cpp_coding_specification.md
│   └── project_build_organization.md
├── shared/                     # Header-only ABI (strict cpp_coding_specification, zero external deps)
│   ├── baseTypes.h             # AssetBlobHeader, magic, version, 4KB-aligned pak tables
│   └── gpuAbi.h                # Shared C++/Slang structs (GpuVisibleCluster, GpuPassPushData, etc.)
├── shaders/                    # .slang sources & shared .slang headers (tracked in git)
├── runtime/                    # Vulkan 1.4 engine (strict cpp_coding_specification, zero STL/kitchen deps)
│   ├── CMakeLists.txt
│   └── src/                    # ambientOcclusion*, arena*, gfx*, platform*, framePass*, meshPass*, orbitCamera*, shadowPass*, shadowProbe*, shadowUi*, sunShadow*, texturePak*, debugUi*, uiWidgets*, stringUtil* modules; io* (Phase 3)
├── kitchen/                    # Offline asset manager & modular CLI cookers
│   ├── CMakeLists.txt
│   ├── common/                 # Binary blob writer, depfile emitter, xxHash3/BLAKE3
│   ├── shadercook/             # CLI: wraps slangc + reflection JSON -> .shdr
│   ├── meshcook/               # CLI: OBJ/glTF + meshoptimizer (clusterlod.h) -> .meshbin/.clod
│   ├── texcook/                # CLI: BC7 .dds textures of a glTF scene -> .texpak
│   ├── pakcook/                # CLI (Phase 2/3): stitches blobs -> 4KB-aligned .pak
│   └── dashboard/              # GUI + watcher (Phase 2): AssetCooker-style ImGui runner
├── scripts/                    # Developer scripts (GPU capture)
├── third_party/
│   ├── runtime/                # Submodules: volk, glm, imgui; font: inter
│   └── kitchen/                # Submodules: slang, meshoptimizer, fast_obj, cgltf, bc7enc_rdo
├── assets/                     # Raw source assets: OBJ, glTF Bistro, etc. (gitignored)
├── intermediate/               # Per-asset cooked outputs: .clod, .texbin (gitignored)
└── cooked/                     # Final runtime-ingestible .shdr and .pak files (gitignored)


```

## 2. Build System: Unified `CMake + Ninja`

A single thin `CMake` configuration generating `Ninja` build files governs the entire repository.

* **Why unified:** One `build.ninja` graph, automatic header dependency tracking when `shared/` structs change (preventing silent ABI drift between `kitchen` and `runtime`), and a single `compile_commands.json` for `clangd` and IDE tooling.

* **Target-level firewall:** `runtime/CMakeLists.txt` links only `shared`, `third_party/runtime/` (`volk`, `glm`, `imgui`), Linux WSI (`wayland-client` or `xcb`), and system `libc` (as a driver/tool runtime dependency). It has no visibility into `kitchen/` or `third_party/kitchen/`.

* **Compiler flags (`runtime` & `shared`):** C++20, `-fno-exceptions -fno-rtti`, strict warnings (`-Wall -Wextra -Wpedantic`).

* **Compiler flags (`kitchen`):** C++20; exceptions/RTTI/STL are permitted where required by third-party libraries (e.g., ImGui, `meshoptimizer`).

### Build Options & `CMakePresets.json`

| Preset | Options | Purpose | 
| ----- | ----- | ----- | 
| `runtime-debug` | `BUILD_KITCHEN=OFF`, `-O0 -g` | Fast day-to-day engine iteration, validation layers, RenderDoc/RGP. | 
| `runtime-release` | `BUILD_KITCHEN=OFF`, `-O3` | Profiling GPU/CPU runtime performance. | 
| `all-debug` | `BUILD_KITCHEN=ON`, `-O0 -g` | Developing `runtime` + `kitchen` CLIs/dashboard together. | 
| `all-release` | `BUILD_KITCHEN=ON`, `-O3` | Fast offline cooking (meshlet/LOD/BC7 builds benefit heavily from `-O3`). | 

Typical workflow: configure once (`cmake --preset all-debug`) and run `ninja -C build/all-debug` for sub-second incremental rebuilds.

Slang has submodules of its own, so fetch them recursively before configuring a preset with `BUILD_KITCHEN=ON`:

```bash
git submodule update --init --recursive
```

The first kitchen build also compiles `slangc`, which takes a few minutes. It is always a Release build in `build/slang`, shared by all presets, and is only rebuilt when another Slang commit is checked out or its options change. `shadercook` uses this `slangc`, never one from `PATH`; `--slangc <path>` overrides it. To update Slang:

```bash
git -C third_party/kitchen/slang fetch --tags
git -C third_party/kitchen/slang checkout <release tag>
git -C third_party/kitchen/slang submodule update --init --recursive
cmake --build --preset all-debug
build/all-debug/bin/shadercook --all
```

CMake only builds the cookers; it never cooks assets. After building, cook the shaders from the repository root (required once on a fresh clone, then after shader edits):

```bash
build/all-debug/bin/shadercook --all    # Cook stale shaders once
build/all-debug/bin/shadercook --watch  # Same, then recook whenever a shader or include is saved
```

Cook meshes and run them. Several meshes are shown side by side. Without arguments the runtime loads `cooked/nymph.meshbin`, and it falls back to a test triangle if no mesh can be loaded:

```bash
build/all-release/bin/meshcook --input assets/objs/NYMPH.OBJ --output cooked/nymph.meshbin
build/all-debug/bin/lucid_runtime [cooked/nymph.meshbin cooked/other.meshbin ...]
```

Cook a glTF scene and run it. The Bistro comes from [zeux/niagara_bistro](https://github.com/zeux/niagara_bistro); its textures take 2.3 GB. A `.pak` must be the only argument. The runtime looks for a `.texpak` with the same name next to it, and draws the scene without textures if there is none:

```bash
build/all-release/bin/meshcook --input assets/niagara_bistro/bistro.gltf --output cooked/bistro.pak --stats
build/all-release/bin/texcook --input assets/niagara_bistro/bistro.gltf --output cooked/bistro.texpak --stats
build/all-release/bin/lucid_runtime cooked/bistro.pak
```

Drag to orbit, right-drag or middle-drag to pan, scroll to zoom. `W`, `A`, `S` and `D` move the camera, and dragging turns it in place meanwhile. Like panning, they are faster when zoomed out. The turntable stops once the camera is moved; `R` resets both. `M` cycles the shading mode: lit, meshlet id, triangle id, normal, LOD level, material id, depth pyramid, base color, light count, ambient occlusion, surface count. The shadow views are in the Shadows tab of the debug UI instead. `P` switches the shadow probe on or off. `V` cycles the present mode.

`F2` toggles the debug UI, a sidebar with tabs for GPU time per pass, cluster and triangle counts, LOD error threshold, sun, exposure, modes and a list of all controls. Dim the sun there to see the lamps of a scene: at full strength it outshines them. Drag its left edge to resize it. The AO tab has the radius, the quality and a view of the ambient occlusion. The AA tab selects the anti-aliasing and its parameters. The UI is in every build, because release builds are the ones to profile. It is hidden at startup.

A new `.meshbin`, `.pak` or `.texpak` version makes the runtime reject older files; recook them then. Recook both files of a scene when its list of textures changes, because materials refer to textures by index.

Debug builds of `lucid_runtime` pick up recooked shaders while running. After changing `shared/gpuAbi.h`, rebuild and restart the runtime as well: its C++ structs would no longer match the reloaded shaders.

### GPU Profiling

Radeon Developer Panel cannot connect to Vulkan applications on RADV; its release notes point to the capture support built into Mesa instead. That writes the same `.rgp` files, so only the panel is replaced and Radeon GPU Profiler works as usual:

```bash
scripts/capture_rgp.sh [cooked/nymph.meshbin ...]
```

Press Enter in the terminal to capture a frame. Captures are written to `/tmp`, and the last one opens in RGP once the window is closed. The script runs `runtime-release` and expects the Radeon Developer Tool Suite in `/opt/rdts`; `LUCID_RUNTIME` and `RDTS_DIR` override both. To capture a fixed frame without interaction:

```bash
MESA_VK_TRACE=rgp MESA_VK_TRACE_FRAME=300 build/runtime-release/bin/lucid_runtime
```

RADV raises the GPU clocks to their peak while tracing is enabled, so compare captures with each other, not with the frame times of a normal run. RGP and RenderDoc group events by the pass names of the debug UI, in all builds. `runtime/src/framePass.h` lists all passes in execution order and explains how to add one.

## 3. Dependency Management

Dependencies are split into **vendored git submodules** and **system/prebuilt installs**:

### Vendored Git Submodules (`third_party/`)

Kept in-tree for reproducible offline builds and pinned versions:

* **`third_party/runtime/`:**

  * `volk` (Vulkan 1.4 meta-loader; never hard-link `libvulkan`)

  * `glm` (header-only math library matching Slang/GPU conventions)

  * `imgui` (debug UI, pinned to a release tag; only the core library, without its platform and renderer backends. The Phase 2 `kitchen/dashboard` uses the same submodule)

  * `inter` (UI font, v4.1, SIL Open Font License. A plain file instead of a submodule, because its repository is large; the build embeds it in `lucid_runtime`)

* **`third_party/kitchen/`:**

  * `slang` (shader compiler, pinned to a release tag; `kitchen/shadercook` runs its `slangc` as a separate process, and nothing links it)

  * `meshoptimizer` (meshlets + `clusterlod.h` DAG construction)

  * `fast_obj` (Phase 1 `.obj` ingestion)

  * `cgltf` (glTF scene ingestion, pinned to a release tag)

  * `bc7enc_rdo` or equivalent (Phase 2 BC7/BC5/BC4 texture compression)

### System / Prebuilt Installs (Not Vendored)

Located via `PATH` or environment variables (`VULKAN_SDK`):

* **Vulkan SDK & Headers:** Vulkan 1.4 headers + Khronos validation layers (Mesa RADV provides the ICD on RX 9070 XT).

* **Linux System Libraries:** Wayland (`wayland-client`) or XCB for WSI, and `liburing` (or direct `io_uring` syscalls) for Phase 3 streaming.

## 4. `kitchen` Pipeline & Data Flow

`kitchen` is structured as small, composable CLI executables so each stage can be run standalone in Phase 1 and orchestrated by the `AssetCooker`-inspired ImGui `dashboard` in Phase 2+:

1. **Shaders (`shadercook`):**
   `shaders/*.slang` $\rightarrow$ invokes `slangc -depfile -reflection-json` $\rightarrow$ strips JSON into a fixed binary metadata header + SPIR-V $\rightarrow$ atomic `rename()` to `cooked/shaders/*.shdr`.
   `shadercook --all` discovers entry points itself and names outputs `<file>.<vert|mesh|frag|comp>.shdr`, so a `.slang` file may contain at most one entry point per stage. Files without entry points are treated as includes.

2. **Geometry (`meshcook`** $\rightarrow$ **`pakcook`):**

   * Per-asset cook: `assets/*.{obj,gltf}` $\rightarrow$ `intermediate/*.clod` (only re-runs when the source asset changes).

   * Archive pack: `pakcook` concatenates `intermediate/*.clod` into a 4 KB-aligned `cooked/geometry.pak` with the global Group Table and LOD DAG header.

3. **Textures (`texcook`):**
   `assets/*.gltf` $\rightarrow$ its BC7 `.dds` files with their mip chains $\rightarrow$ one 4 KB-aligned `cooked/*.texpak` per scene, separate from the geometry `.pak` so that texture edits never trigger a geometry repack. Encoding other image formats is still open.

4. **Runtime Consumption:**
   `runtime` (debug builds) watches `cooked/shaders/` via non-blocking `inotify` for live `VkShaderEXT` hot-swapping, loads small archive headers/root LODs at startup, and streams 4 KB-aligned payloads from `cooked/*.pak` via `io_uring` (`O_DIRECT`, registered fixed buffers/files).