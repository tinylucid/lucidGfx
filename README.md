# lucidGfx

GPU-driven Vulkan 1.4 renderer for Linux and AMD RADV. `kitchen/` cooks assets offline, and `runtime/` is the renderer.

## After Cloning or Pulling

Run these from the repository root:

```bash
git submodule update --init --recursive
cmake --preset all-debug
cmake --build --preset all-debug
build/all-debug/bin/shadercook --all
build/all-debug/bin/meshcook --input assets/objs/NYMPH.OBJ --output cooked/nymph.meshbin
```

`assets/` and `cooked/` are not in git, so bring your own `.obj` files into `assets/`. The first build also compiles the Slang compiler, which takes a few minutes.

Meshes only need recooking when the `.meshbin` version has changed. The runtime then rejects older files with "Invalid or outdated .meshbin; recook it with meshcook."

## Running

```bash
build/all-debug/bin/lucid_runtime [cooked/nymph.meshbin cooked/other.meshbin ...]
```

| Input | Action |
| ----- | ----- |
| `W` `A` `S` `D` | Move; dragging then turns in place |
| Drag | Orbit |
| Right-drag or middle-drag | Pan |
| Scroll | Zoom; moving is faster when zoomed out |
| `R` | Reset the camera |
| `M` | Next shading mode |
| `P` | Shadow probe: explains the shadow under the pointer, click to pin |
| `V` | Next present mode |
| `F1` | Debug text (debug builds only) |
| `F2` | Debug UI |
| `Esc` | Quit |
