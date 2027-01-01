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

* \[x\] Replace direct shading with an `R32_UINT` Visibility Buffer (`visible_cluster_idx << 7 | triangle_id`). At 4K this draws the Bistro 23% faster than `RG32_UINT`, and it leaves room for 32-bit depth in a 64-bit atomic. `visible_cluster_idx` indexes a per-frame `GpuVisibleCluster` list written by the culling pass, which already does frustum and normal-cone culling.

* \[x\] Add a debug `8x8` compute shading pass that reads the visibility buffer and outputs meshlet ID, triangle ID, LOD level, or interpolated normal colors.

* \[x\] **Phase 1b (LOD DAG Prep):** Integrate `meshoptimizer`'s `clusterlod.h` (following the DAG structure in [nvpro-samples/vk_lod_clusters](https://github.com/nvpro-samples/vk_lod_clusters), without raytracing) into `meshcook` and verify GPU-driven LOD selection on the resident `.obj` mesh.

  * A group stores the bounding sphere and error of its simplified version. A cluster stores its own group and the finer group it was simplified from. It is drawn if its own group's error is above the pixel threshold and the finer group's error is not. Neighbors evaluate the same group data, so they always agree and no cracks appear.

  * `clusterCull` tests every cluster of an instance. Hierarchy traversal replaces this once the cluster count makes it worthwhile.

* \[x\] Add a Dear ImGui debug UI (`debugUi`): GPU time per pass, cluster and triangle counts, LOD error threshold, shading and present modes. It draws through `gfx`, not through ImGui's Vulkan backend.

## 3. Phase 2 — Two-Pass HZB, Clustered Lighting, & Textures (glTF Bistro)

**Goal:** Validate occlusion culling, material shading, lighting, anti-aliasing, shadows, texture cooking/streaming, and scale the cooker into a proper `AssetCooker`-style tool using the glTF Bistro scene.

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

  A sphere is tested with the finest mip where 2x2 texels cover it, and if that cannot reject it, with up to 4x4 texels one mip finer. At 4K this saves 0.01 ms in the Bistro. Of the clusters that are still drawn, 35 to 60% are visible in most views. Drawing only those would save another 0.03 to 0.08 ms, but finer mips and discarding triangles in the mesh shader cost at least as much as they save. What is left would need tighter bounds than spheres.

  The state that culling writes lives once in VRAM. Host-written data stays double buffered: last frame's camera is copied into the current slot instead of being read from the other one, which the CPU may already be writing.

* \[x\] **Materials & Textures:** all textures are resident with every mip (Bistro: 343 textures, 2.05 GB) and sampled through the descriptor heap. Materials are specular-glossiness, as in the Bistro; metallic-roughness factors are converted while cooking, but metallic-roughness textures are not supported yet. Tangents are derived from each triangle's texture coordinates instead of being stored, which assumes normal maps along `+U`/`+V`.

  Culling sorts clusters into three bins with one indirect draw each per phase: opaque, alpha-masked (fragment `discard`), and transparent. Transparent clusters write neither depth nor the vis buffer, so they never occlude; they are blended after shading, unsorted.

* \[x\] **Clustered Compute Shading:**

  * \[x\] Implement analytic perspective-correct barycentrics and screen-space UV partial derivatives (`du/dx`, `du/dy`, `dv/dx`, `dv/dy`) in the compute shader, feeding `SampleGrad()` via descriptor heap indices.

  * \[x\] Cook the `KHR_lights_punctual` lights of the scene into the `.pak`, upload them camera-relative, and add exposure, as their intensities are physical. The exposure follows the brightness of the sun instead of the image, so it needs no history. The sky is still a placeholder that scales with the sun.

  * \[x\] Add a compute pass that writes one light bitmask per cluster (`64x64` pixels, 32 logarithmic depth slices). Clusters need no depth buffer, and one list serves opaque and transparent surfaces alike. In a prototype at 4K with the 96 lights of the Bistro, culling, shading and transparent surfaces took 1.16 ms with clusters, 1.25 ms with `16x16` tiles and depth bounds, and 3.41 ms with a loop over all lights. The loop stays as a switch in the debug UI that shows the reference image.

* \[x\] **Anti-Aliasing without History:** the visibility buffer and the depth have 4 samples per pixel (MSAA), and every cluster in a pixel is shaded once. There is no G-buffer that would have to hold the extra samples, and only 8% of the pixels in a view of a street contain more than one cluster. The AA tab of the debug UI selects the technique and its parameters, so that others can be compared with it.

  * In a view of a street at 4K, 2x takes 0.8 ms more than no anti-aliasing, 4x 1.7 ms, and 8x 3.5 ms. With 4x, 0.7 ms are for drawing, 0.75 ms for the edges, and the rest for the depth pyramid and transparent surfaces. Shading every triangle instead of every cluster takes another 1.2 ms, without a clear difference.

  * Pixels with several surfaces go into a list, and a pass of their own shades them. Shading them in place would make whole waves wait for a few pixels.

  * Alpha-masked clusters test every sample, or foliage would stay jagged. The depth pyramid takes the farthest sample. Passes that need one surface per pixel, such as the ambient occlusion, use the first sample.

  * Transparent surfaces have a single sample. They test the depth of all samples themselves, so they are smooth where opaque surfaces cover them, but their own edges are not.

  * Nothing in the image accumulates over time, so later techniques, above all shadows, must be free of noise and stable by themselves. The only exception is the ambient occlusion, which has a history of its own.

* \[ \] **Visibility TAA (later, as an alternative to MSAA):** a hybrid of MSAA and TAA after [Visibility TAA and Upsampling with Subsample History](https://filmicworlds.com/blog/visibility-taa-and-upsampling-with-subsample-history/). The visibility buffer keeps its samples, but each pixel shades only one surface. Its other samples take their color from neighbors that have shaded the same surface, now or in the last frame.

  * **Why:** it replaces the pass that shades edges (0.75 ms with 4x MSAA), and its history also calms what MSAA cannot: shimmering highlights, textures and edges of shadows. Ordinary TAA takes only 0.2 ms, but blends whole pixels, so one object ghosts onto another. Here, the samples tell which part of the history belongs to the same surface.

  * **Why not now:** in an early prototype at 4K it took 3.7 ms, when 4x MSAA took 0.9 ms. The author measured 0.9 ms for accumulating and 0.1 to 0.7 ms for resolving at 1080p, and calls that unoptimized, as every thread holds 4x4 pixels of history. Surfaces still ghost onto themselves when light or shadows change.

  1. **Surface IDs:** indices of visible clusters change every frame, so the history needs something stable, such as the instance and the material.

  2. **Reprojection:** from the depth and the last camera, as the ambient occlusion does already. Moving instances also need their last transform.

  3. **Without history first:** shade one surface per pixel. For every 2x2 pixels, store one mask per color of the samples it covers, and resolve each pixel from the colors of its samples. This is the author's [Decoupled Visibility Multisampling](https://filmicworlds.com/blog/decoupled-visibility-multisampling/). Surfaces that no neighbor has shaded need a fallback, such as the list of edge pixels. This may be worth keeping by itself, if it is faster than shading the edges.

  4. **History:** keep the colors and masks of the last frame, and blend only with samples of the same surface. Limit the history to the range of the colors around the pixel, against ghosting of light and shadows. Blend tone mapped colors, and draw transparent surfaces afterwards, as they have no samples.

  5. **Debug UI:** a further `AntiAliasingMode` with the sample count, the weight of the history and its limit, and a view of the rejected history.

  6. **Upsampling (optional):** 8 samples per pixel at 1080p have about as many edges as 2 at 4K, for a quarter of the shading. Only the edges gain from it, so the insides of surfaces would need another upsampler.

  * **Keep it if** it looks better in motion than 4x MSAA on railings, leaves, cables and highlights, without visible ghosting, and the whole frame stays below 6.94 ms. Stop after step 3 if the samples alone already cost more than they save. Until then, MSAA stays the default, and other techniques must be stable without any history in the image.

* \[x\] **Shadows of Local Lights:** one cube shadow map per light, all in one atlas that is rendered in the first frame of a scene and then kept. Cached maps cost nothing per frame besides sampling, and do not flicker.

  * 16-bit depth and 256x256 texels per face take 75 MB for the 96 lights of the Bistro. 512x512 texels look almost the same there. Rendering all of them takes about 30 ms, once. Sampling adds 0.6 ms per frame at 4K.

  * Emissive materials cast no shadows, as they would enclose the light they stand for. Neither do transparent ones.

  * Filtering averages 3x3 texels in the shading pass. The depth to compare each texel with follows from the plane of the shaded triangle, so the bias only has to cover LOD errors. This replaces the "Oriented Depth Bias" of [Shadow Techniques from Final Fantasy XVI](https://www.jp.square-enix.com/tech/library/pdf/2023_FFXVIShadowTechPaper.pdf): triangles that face away from a light get none of it.

  * \[ \] Render the maps of a light again when a caster in its range moves. Nothing moves in scenes yet.

* \[x\] **Sun Shadows on the Frustum Planes:** instead of cascades, the scene is projected along the sunlight onto the planes of a hull around the camera frustum, all in one 8192x8192 depth atlas ([Crosslight Hull](https://firstfinal.studio/media/demos/crosslight-hull/index.html)). Each ray of light belongs to exactly one plane, so there are no seams.

  * The texels follow the camera, so rendering the map every frame makes the edges of shadows crawl. The hull is 1.5 times as wide as the view instead, starts 1 m behind it, and is kept until the camera leaves it: after 1 m, or after turning by about 11 degrees sideways or 9 degrees up or down. Edges may shift slightly at that moment.

  * Prototypes with the same 64 MB of memory, averaged over five views of the Bistro: 3.9% of the sunlit side of the image was clearly wrong with this method, 3.9% with four cascades rendered every frame, and 11% with one map of the whole scene. On a walk of 0.9 m, 0.2% of the pixels changed visibly; with a hull rendered every frame, 3.6% did.

  * Compared with a 16384x16384 map, 0.6% of the pixels miss a shadow in a view of a street. With 4096x4096 it was 2.3%, and adding [Bend Studio's contact shadows](https://www.bendstudio.com/blog/inside-bend-screen-space-shadows/) to that left 1.4%, for 0.25 ms per frame. They may still be worth it for moving characters.

  * Rendering the map takes 2 to 3 ms at 4K, in single frames. Cascades that are kept in the same way are the fallback if this or the shifting edges turn out to be a problem.

  * The depth slope for filtering comes from the plane of the shaded triangle, as for local lights.

  * Sunlight fades out on triangles that it hits at less than 6 degrees. At 0.9 degrees, it stretches texels and the bias 64 times, so 5 mm of bias let light leak 34 cm below a ledge, in the shape of saw teeth. Finer maps and wider filters leak as well, and less bias leaves dark spots on sunlit walls.

* \[x\] **Shadow Debugging:** the Shadows tab of the debug UI has the parameters of both techniques, and answers why a surface is or is not in shadow.
  * The shadow probe (`P`) runs the lookup of the shading pass on the surface under the pointer, on the GPU, and reads back the result: the state for the sun and for each lamp in range, the blocker, and the size of a texel on the surface. Click to pin the point, e.g. to watch it while changing a parameter.
  * The lamp inspector lists all lamps and unfolds the cube map of one. The sun inspector shows the atlas with its planes, how far the camera is from the next redraw, and why the last one happened; freezing the map allows looking at its hull from outside. Hovering a texel marks its surface in the scene, and both magnify the texels that the probed point is compared with.
  * Shadow views replace the lit scene by the result of the filter, the planes of the sun, or the texel size on the surface.
  * Tooling that is not in use costs about 0.02 ms at 4K, for reading the filter size and the biases from parameters.

* \[x\] **Ambient Occlusion:** our version of [CORTAO](https://github.com/theagentd/CORTAO), which traces 16 rays per pixel against discs that stand for the surfaces around it. It dims only the light of the sky, as the sun and lamps have shadows.
  * The original leaves most of its noise to temporal anti-aliasing. Ours traces at half the resolution with a pattern that repeats every 16x16 texels. Two filters average as many on the surface of each pixel: one reads every 4th texel, and the upsampling those in between. This takes 1.0 ms at 4K with 16 samples. The original took 2.2 ms in a prototype, with more noise.
  * A pattern and filter of only 4x4 texels left visible tiles that flickered in motion. The larger ones removed the tiles, but soft clouds of noise still seemed to boil while walking.
  * So each frame blends 10% of new occlusion into that of the last frame, found again through its depth. This cuts the change of a point per step to a fifth. The original is not stable without a temporal filter either. Moving objects will need motion vectors here.
  * There is no G-buffer, so the first pass derives normals from the visibility buffer.

* \[ \] **Deferred Shadow Pass (if it is faster):** the paper from Final Fantasy XVI filters shadows in a pass of their own, before lighting. Per `8x8` tile it drops lights that are fully in shadow, flags those that are fully visible, and stores one byte per pixel only for the others. The light clusters replace its search for lights. Transparent surfaces, and pixels with several surfaces, still need to filter in place. Its high quality shadows for characters are not needed.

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

  1. **Mark Pass:** Read `R32_UINT` visibility buffer, map `(instance_id, local_cluster_idx, bary)` to a per-cluster patch/grid ID (no UV unwrapping required in cooker), and append uncached/dirty patches to a GPU request buffer.

  2. **Shade Pass:** Dispatch compute over visible dirty patches using the clustered light lists and write results into a pooled VRAM shading atlas.

  3. **Resolve Pass:** Screen-space compute reads `vis_buffer` and fetches cached radiance from the shading atlas.

* \[ \] *(Optional RDNA 4 Optimization)*: Add a compute software rasterizer (64-bit atomics) for sub-pixel clusters to eliminate hardware 2×2 quad overshading on dense Caldera geometry.