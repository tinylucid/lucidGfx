# Vulkan 1.4 GPU-Driven Renderer — Incremental Development Plan

## 1. Core Architecture & Constraints

* **Target Platform:** Linux (Mesa RADV) on AMD RX 9070 XT.

* **Performance Target & Evaluation Baseline:** **4K (`3840×2160`) @ `144 FPS`** (`6.94 ms` total frame budget). All performance evaluations and comparisons of rendering techniques are conducted against this target resolution and frame rate.

* **Language & Runtime:** Minimal C++ (`-fno-exceptions -fno-rtti`, no STL, no EASTL). Link `libc` normally so RADV and WSI initialize cleanly, but avoid calling `libc` in engine code—back allocations with a single `mmap` arena and custom math/string/file helpers.

* **Vulkan 1.4 Feature Set:** `VK_EXT_descriptor_heap`, `VK_EXT_shader_object`, Dynamic Rendering, Buffer Device Address (BDA), `sync2`, Mesh Shaders, and Slang (precompiled offline to SPIR-V). No raytracing, no frame graph.

* **Single-Threaded Linear Loop:** Bind the global resource/sampler descriptor heap once per command buffer, push a single BDA `Params` pointer per pass, and use lightweight `vkCmdPipelineBarrier2` memory barriers.

* **Strict Cooker / Runtime Separation:**

  * `/shared`: Zero-dependency POD headers (`baseTypes.h`, `gpuAbi.h`) shared by both sides. Versioned binary headers, relative offsets only, 16-byte GPU alignment, and 4 KB alignment for streamable payloads.

  * `/kitchen`: Offline asset pipeline inspired by [jlaumon/AssetCooker](https://github.com/jlaumon/AssetCooker) (dependency-tracked rules, headless CLI workers, and an ImGui dashboard added in Phase 2).

  * `/runtime`: Links only against Vulkan + WSI, plus Dear ImGui for the debug UI. Zero asset parsers, zero `libslang`, zero `meshoptimizer`. Reads cooked binary blobs directly.

```
/shared     -> baseTypes.h, gpuAbi.h (C++/Slang shared structs)
/kitchen    -> meshcook, shadercook, texcook, usdcook, dashboard (Phase 2)
/runtime    -> Vulkan 1.4 engine + non-blocking inotify shader hot-reload
/cooked     -> Engine-ingestible .shdr, .pak, .meshbin outputs

```

## 2. Phase 1 — Bring-Up & Vertical Slice (`.obj`)

**Goal:** Establish the kitchen/runtime boundary, Vulkan 1.4 initialization, sub-second shader hot-reloading, and a working meshlet visibility-buffer pipeline on a single `.obj` mesh (e.g., Stanford Dragon).

### Cooker (Headless CLI + Build Script)

* \[x\] Define `shared/baseTypes.h` (`AssetBlobHeader` with magic/version/payload size) and `shared/gpuAbi.h` (`GpuVisibleCluster`, `GpuInstanceData`, per-pass `Params`).

* \[x\] Build `shadercook`: invokes `slangc` with `-depfile` and `-reflection-json`, strips JSON into a tiny binary header (stage, entry point, `[numthreads]`, push size), and prepends it to the SPIR-V bytecode (`.shdr`).

* \[x\] Build `meshcook`: reads `.obj` (`fast_obj`), builds the meshlets of every LOD via `meshoptimizer` (64 vertices / 124 triangles), and writes a flat, 16-byte aligned `.meshbin` (meshlet headers, bounds, LOD groups, vertices, meshlet vertex indices, and triangles packed as one `u32` each to avoid 8-bit storage). Smooth normals are generated when the source has none.

* \[x\] Add `shadercook --all`: finds every `[shader("...")]` entry point in `shaders/`, recompiles only stale outputs (depfile timestamps) in parallel, and replaces each `.shdr` via atomic temp-file `rename()`. This logic lives in the cooker, not in CMake, so the watcher and the Phase 2 dashboard can reuse it.

* \[x\] Add `shadercook --watch`: a tiny `inotify` loop on top of `--all` that also watches the directories of included files.

### Runtime

* \[x\] Initialize Vulkan 1.4 on RADV + WSI swapchain and global `VK_EXT_descriptor_heap`. Shaders index it directly with Slang's `ResourceDescriptorHeap` (`spvDescriptorHeapEXT`, needs `VK_KHR_shader_untyped_pointers`), without descriptor sets or binding mappings.

* \[x\] Move all runtime allocations into a single `mmap` arena.

* \[x\] Implement `VK_EXT_shader_object` loading from `.shdr` (use `VK_SHADER_CREATE_LINK_STAGE_BIT_EXT` for mesh + fragment stages).

* \[x\] Add a non-blocking `inotify` watcher on `cooked/shaders/` for live `VkShaderEXT` hot-swapping (debug builds only).

* \[x\] Upload `.meshbin` into VRAM at startup via BDA; maintain `double` world positions on CPU and upload **camera-relative** `float` transforms to `InstanceData`.

* \[x\] Implement single-pass Dynamic Rendering: Mesh Shader $\rightarrow$ Reverse-Z `D32_SFLOAT` depth with directly shaded meshlets.

* \[x\] Replace direct shading with an `RG32_UINT` Visibility Buffer (`r = visible_cluster_idx`, `g = triangle_id`). `visible_cluster_idx` indexes a per-frame `GpuVisibleCluster` list written by the culling pass, which already does frustum and normal-cone culling.

* \[x\] Add a debug `8x8` compute shading pass that reads the visibility buffer and outputs meshlet ID, triangle ID, LOD level, or interpolated normal colors.

* \[x\] **Phase 1b (LOD DAG Prep):** Integrate `meshoptimizer`'s `clusterlod.h` (following the DAG structure in [nvpro-samples/vk_lod_clusters](https://github.com/nvpro-samples/vk_lod_clusters), without raytracing) into `meshcook` and verify GPU-driven LOD selection on the resident `.obj` mesh.

  * A group stores the bounding sphere and error of its simplified version. A cluster stores its own group and the finer group it was simplified from. It is drawn if its own group's error is above the pixel threshold and the finer group's error is not. Neighbors evaluate the same group data, so they always agree and no cracks appear.

  * `clusterCull` tests every cluster of an instance. Hierarchy traversal replaces this once the cluster count makes it worthwhile.

* \[x\] Add a Dear ImGui debug UI (`debugUi`): GPU time per pass, cluster and triangle counts, LOD error threshold, shading and present modes. It draws through `gfx`, not through ImGui's Vulkan backend.

## 3. Phase 2 — Two-Pass HZB, Compute Forward+, & Textures (glTF Bistro)

**Goal:** Validate occlusion culling, material shading, texture cooking/streaming, and scale the cooker into a proper `AssetCooker`-style tool using the glTF Bistro scene.

### Cooker Upgrades

* \[x\] Add `cgltf` ingestion to `meshcook` (preserving instancing and material IDs) plus a final pack step emitting one 4 KB-aligned `.pak` per scene. Instances have uniform scale only; other stretching is baked into copies of the mesh.

* \[x\] Add `texcook` CLI packing all textures of a glTF scene into a separate `.texpak`, so texture edits never repack geometry. It takes BC7 `.dds` files with complete mip chains, which is what the Bistro ships with.

* \[ \] Add BC7/BC5/BC4 encoding + mip chain generation to `texcook`, once a scene comes with uncompressed images.

* \[ \] Build the Linux ImGui cooker dashboard inspired by [jlaumon/AssetCooker](https://github.com/jlaumon/AssetCooker): `inotify` live watching, fast startup scan (`getdents64` + `statx` + xxHash3/BLAKE3 cache), and rule-based dispatch of `meshcook`, `texcook`, and `shadercook`.

### Runtime Upgrades

* \[x\] **Scene Loading:** load a `.pak` with thousands of instances. Culling is one dispatch over a fixed list of `GpuCullTask`s (64 clusters of one instance each) and rejects whole instances outside the view first.

* \[x\] **Two-Pass Reverse-Z HZB Culling:** both phases append to one `GpuVisibleCluster` list, so indices stay unique, and each phase has its own `GpuClusterDrawArgs` with a `firstCluster` offset.

  1. Pass 1 (Compute): LOD select + frustum/cone cull, then test against last frame's HZB with last frame's camera $\rightarrow$ draw list & retest list. This is only a prediction: whatever it rejects is tested again, so a wrong guess costs time but never leaves a hole.

  2. Pass 2 (Mesh + Frag): Clear depth (`0.0`) & vis buffer (`0xFFFFFFFF`), `vkCmdDrawMeshTasksIndirectEXT` on the draw list. One draw covers the whole list as a 256-wide 2D group grid, since one dimension is limited to 65535 groups.

  3. Pass 3 (Compute): Build the HZB (farthest depth, i.e. the minimum) in a single dispatch with our own single-channel shader inspired by AMD's FidelityFX SPD: every group reduces a `64x64` tile, and the last group to finish builds the smallest mips. The texture is padded to powers of two and reads outside the viewport repeat its edge, so each texel covers exactly 2x2 texels of the mip below at any resolution. No reduction sampler is needed. The first mip covers 4x4 pixels.

  4. Pass 4 (Compute): Retest the retest list against the new HZB $\rightarrow$ second part of the draw list.

  5. Pass 5 (Mesh + Frag): `LOAD_OP_LOAD` depth/vis buffer, draw the second part.

  The next frame's Pass 1 reuses this HZB. In the Bistro, rebuilding it from the complete depth cost more than it saved, because very few clusters turn up in the second pass. Measure this again with heavier scenes, where more may turn up there.

  The state that culling writes lives once in VRAM. Host-written data stays double buffered: last frame's camera is copied into the current slot instead of being read from the other one, which the CPU may already be writing.

* \[x\] **Materials & Textures:** all textures are resident with every mip (Bistro: 343 textures, 2.05 GB) and sampled through the descriptor heap. Materials are specular-glossiness, as in the Bistro; metallic-roughness factors are converted while cooking, but metallic-roughness textures are not supported yet. Tangents are derived from each triangle's texture coordinates instead of being stored, which assumes normal maps along `+U`/`+V`.

  Culling sorts clusters into three bins with one indirect draw each per phase: opaque, alpha-masked (fragment `discard`), and transparent. Transparent clusters write neither depth nor the vis buffer, so they never occlude; they are blended after shading, unsorted.

* \[ \] **Compute Forward+ Shading:**

  * \[x\] Implement analytic perspective-correct barycentrics and screen-space UV partial derivatives (`du/dx`, `du/dy`, `dv/dx`, `dv/dy`) in the compute shader, feeding `SampleGrad()` via descriptor heap indices.

  * \[ \] Start with a flat BDA light loop, then add a `16x16` compute tile light-culling pass (LDS min/max depth reduction from finished depth buffer).

* \[ \] **Discrete Texture Mip Streaming:**

  * Keep mip tails ($\le 128\times128$) resident.

  * Track demand via `InterlockedMin(tex_requested_mip[tex_id], target_mip)` (subgroup-reduced) in the shading pass.

  * Stream higher mips asynchronously and swap descriptors in-place via `vkWriteResourceDescriptorsEXT`.

## 4. Phase 3 — Runtime Streaming Pipeline

**Goal:** Implement high performant geometry streaming akin to **No-RT [vk_lod_clusters](https://github.com/nvpro-samples/vk_lod_clusters "null")** leveraging mesh shading pipeline

* \[ \] **Zero-Stall Linux I/O (`io_uring` + `VK_EXT_external_memory_host`):**

  * At startup: `mmap` and upload Header, LOD DAG, Instances, and Root Cluster Groups to VRAM, then `munmap`.

  * Allocate a 4 KB-aligned **anonymous** host ring buffer (`mmap(MAP_PRIVATE | MAP_ANONYMOUS)`), import it via `VK_EXT_external_memory_host` (avoiding file-backed `mmap` which `amdgpu` `USERPTR` rejects), and register it with `io_uring` (`IORING_REGISTER_BUFFERS`).

  * Issue non-blocking `O_DIRECT` reads from `geometry.pak` into the ring buffer and DMA-copy completed reads (`vkCmdCopyBuffer`) into a fixed-size VRAM geometry slab allocator.

* \[ \] **GPU Residency & Eviction (No-RT [vk_lod_clusters](https://github.com/nvpro-samples/vk_lod_clusters) Loop):**

  * Maintain `group_bda[num_groups]` and `group_last_used_frame[num_groups]` in VRAM.

  * During traversal: if a child group has `group_bda == 0`, render the resident parent fallback (watertight) and append `child_group_id` to a deduplicated GPU Request Buffer.

  * On CPU (1–2 frames behind): read back requests, allocate VRAM slabs, queue `io_uring` reads, and patch `group_bda` after DMA completion.

  * **Strict DAG Invariant:** Load coarse-to-fine; evict fine-to-coarse only when `resident_children_count == 0` and `last_used_frame` is stale.

## 5. Phase 4 — Object-Space Shading (OSS) Experimentation

**Goal:** Swap out screen-space compute shading without touching Passes 1–6 (culling, streaming, and visibility rasterization remain intact).

* \[ \] Replace the single screen-space shading dispatch with a 3-pass compute pipeline:

  1. **Mark Pass:** Read `RG32_UINT` visibility buffer, map `(instance_id, local_cluster_idx, bary)` to a per-cluster patch/grid ID (no UV unwrapping required in cooker), and append uncached/dirty patches to a GPU request buffer.

  2. **Shade Pass:** Dispatch compute over visible dirty patches using the Forward+ light list and write results into a pooled VRAM shading atlas.

  3. **Resolve Pass:** Screen-space compute reads `vis_buffer` and fetches cached radiance from the shading atlas.

* \[ \] *(Optional RDNA 4 Optimization)*: Add a compute software rasterizer (64-bit atomics) for sub-pixel clusters to eliminate hardware 2×2 quad overshading on dense Caldera geometry.