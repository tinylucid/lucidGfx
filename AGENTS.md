# AGENTS.md — lucidGfx

`lucidGfx` is a high-performance, single-threaded, GPU-driven Vulkan 1.4 renderer targeting Linux / AMD RADV (RX 9070 XT).
It uses a strict two-part split: `kitchen/` (offline CLI asset cookers) and `runtime/` (thin Vulkan renderer consuming pre-cooked binary blobs).

## Performance Target

- **Baseline:** **4K (`3840×2160`) @ `144 FPS`** (`6.94 ms` total frame budget).
- All performance evaluations and technique trade-offs must be judged against this target resolution and frame rate.

## Source-of-Truth Docs (Read Before Editing)

Read the relevant document in `docs/` before making architectural, build, or code changes:

- `docs/vulkan_1_4_gpu_driven_renderer_development_plan.md` — Active phase roadmap, rendering pipeline, and streaming architecture. Check the current phase before adding features.
- `docs/cpp_coding_specification.md` — **Mandatory** C++ rules for `runtime/` and `shared/`.
- `docs/project_build_organization.md` — Monorepo layout, dependency firewall, and CMake/Ninja presets.

Do not duplicate or contradict these docs. If an architectural decision changes, update the doc in `docs/` first.

## Build & Verification Commands

Unified CMake + Ninja build via `CMakePresets.json`:

```bash
# Configure once
cmake --preset all-debug          # Builds runtime + kitchen CLIs
cmake --preset runtime-debug      # Builds runtime only (verifies firewall)

# Incremental builds
cmake --build --preset all-debug
cmake --build --preset runtime-debug
```
