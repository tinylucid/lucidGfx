# C++ Coding Specification (`/runtime` & `/shared`)

> **Scope:** This specification is strictly enforced for `/runtime` and `/shared`. `/kitchen` tools follow the same spirit where practical, but may use C++ namespaces, classes, and STL at third-party library boundaries (OpenUSD, Slang, `meshoptimizer`, ImGui).
> **For LLMs / Contributors:** Follow these rules strictly—especially regarding abstractions, ownership, and data layout. Do not write obvious or redundant comments. Idea is to generate code of my style, not machine generated one where everything is inlined with short unreasonable variable names (x, y, x_xx, y_yy, weird abbrevs, etc etc).

## 1. Core Philosophy & Language Subset

* **Target Standard:** C++20 compiled with `-fno-exceptions -fno-rtti`.

* **C-like C++ First:** Code must be readable to anyone who knows C. Do not add C++ complexity unless it measurably improves safety, clarity, or performance.

* **No Hidden Work:** No implicit allocations, no hidden temporaries beyond trivial scalars, no dynamic dispatch, no exceptions, no RTTI.

* **Zero STL / EASTL:**

  * No C++ standard library containers, algorithms, strings, streams (`iostream`), smart pointers, `std::function`, or `<thread>`.

  * Implement first then use project-owned `Span<T>`, `Array<T>`, `StringView`.

  * In `/runtime`, include only freestanding C headers (`<stdint.h>`, `<stddef.h>`). Do not call `libc` allocation, string, or file I/O functions in engine code (`libc` is linked solely for RADV/WSI and Dear ImGui).

* **Dear ImGui:** Third-party code, so these rules do not apply to it, but its types and calls stay inside the modules of the debug UI: `debugUi`, `shadowUi` and `uiWidgets`. Only `uiWidgets.h`, which no other module includes, may expose them in a header. It allocates only from the arena that `debugUi` gives it, and its own file, shell, and allocator functions are disabled in `imguiConfig.h`.

* **Math Library (`glm` Mandatory on Host Side):** Use `glm` (`glm::vec2/3/4`, `glm::uvec2/3`, `glm::ivec2`, `glm::dvec3`, `glm::mat4`, etc.) for all host-side vector, matrix, color, and extent math in `/runtime`. Do **not** define custom host-side vector/tuple/color wrapper structs (e.g., `GfxUint2`, `GfxUint3`, `GfxClearColor`). `shared/` stays zero-dependency POD scalars so Slang shaders include it cleanly without `glm`. Operator overloading is **banned** on engine types, with an explicit exception for `glm`.

* **Templates & Lambdas:**

  * Templates only when they cheaply remove duplication (e.g., `Span<T>`, `Array<T>`, arena helpers). No metaprogramming, SFINAE, or complex concepts.

  * Lambdas discouraged; allowed only if non-capturing, tiny ($\le 3$ lines), and passed directly to a local helper. Never store lambdas.

* **Banned Features:** `class`, inheritance, `virtual`, `override`, `final`, `protected`, namespaces (`namespace`, `using`), `goto`, inline assembly, C++ modules, conversion operators, function-local statics, static variables in headers.

## 2. Types: Data Structs vs. Object Structs

All types are declared with `struct`. `class` and `typedef struct` are banned.

1. **Data Struct (POD Record):**

   * Trivially copyable and `memcpy`-safe. No user-declared constructors, destructors, methods, access specifiers, or owned resources.

   * Members have **no** `m_` prefix.

   * Use for GPU ABI structs (`shared/gpuAbi.h`), binary asset headers (`shared/baseTypes.h`), pass parameters, and SoA elements.

   * Initialize with aggregate initialization (`Type x{}`) or designated initializers.

2. **Object Struct (Resource / System Owner):**

   * Holds owned resources, Vulkan handles, or invariants.

   * Members have **no** `m_` prefix (public plain structs).

   * Copy and move are **deleted by default** via `DISALLOW_COPY_AND_MOVE(Type);`. Opt in only with a one-line justification comment.

   * Members are **public by default**. Use `private` only for a genuine invariant (with a comment explaining why).

   * Lifecycle is managed by explicit free functions (`createXyz` / `destroyXyz`), not heavy constructors or `delete this`.

## 3. Encapsulation & File Organization

Headers are the public API; `.cpp` files are the encapsulation boundary.

* **Module Layout:** One module = one `moduleName.h` + one `moduleName.cpp`.

* **Headers (`.h`):**

  * Start with `#pragma once` and must be self-contained.

  * Declare only public types, enums, `constexpr` constants, and public function prototypes.

  * Only `constexpr` constants, small POD helpers, and short `inline` API functions (3–4 statements) may be defined in headers.

  * Never expose mutable globals through a header; operate on caller-provided data (`(T* pItems, uint32 count)` or `Span<T>`).

* **Sources (`.cpp`):**

  * All internal helpers and file-scope state must be `static` (internal linkage).

  * Group `static` function prototypes near the top of the file in call order.

  * Public functions act as thin dispatchers: validate (if cold), then call `static` implementation helpers.

* **Polymorphism:** Expressed via tagged unions + `switch` / lookup tables, or a struct holding a function pointer + `void* pUserData`. Never store pointers to "base-like" objects.

## 4. Naming & Formatting

Consistent `camelCase` throughout. Module prefixes replace namespaces on all public symbols (`GfxDevice`, `GfxFormat`, `gfxCreateDevice`). Internal `static` helpers need no module prefix.

| Entity | Convention | Example | 
| ----- | ----- | ----- | 
| Struct, enum, enumerator, `constexpr` | `UpperCamelCase` | `GfxDevice`, `MaxFramesInFlight` | 
| Function / method | `lowerCamelCase`, verb-first | `gfxCreateDevice`, `findCluster` | 
| Variable, parameter, Data-struct member | `lowerCamelCase` | `lightDirection`, `clusterCount` | 
| Pointer / Pointer-to-pointer | `p` / `pp` prefix (camelCase) | `pDevice`, `ppMappedData` | 
| Handle (OS / Vulkan / opaque) | `h` prefix (camelCase) | `hFile`, `hShader` | 
| Object-struct member | `lowerCamelCase` (no `m_` prefix) | `pArena`, `hDevice` | 
| File-static / Global / Thread-local | `s_` / `g_` / `tls_` | `s_pAllocator`, `g_frameIndex` | 
| Macro / define | `UPPERCASE_UNDERSCORE` | `DISALLOW_COPY_AND_MOVE` | 

* **Types:** Use fixed-width types (`i8`..`i64`, `u8`..`u64`, `usize`) instead of `int`/`unsigned`. Use intrinsic types only for `char`, `bool`, `f32`, `f64`, `void`.

* **Acronyms:** Do not capitalize acronyms (`lodLevel`, `hzbMipCount`, not `LODLevel`).

* **Formatting:**

  * Max 120 characters per line, 4-space indent, no tabs, no trailing whitespace.

  * Pointer/reference attaches to the variable name not type: `const Type *pData`, `const Type &item`.

  * One statement, one declaration, and one assignment per line (`a = b = c` banned).

  * Local init by assignment (`u32 count = 0u;`), not parentheses (`u32 count(0u);`).

  * Float literals suffixed with `f`; unsigned integer literals suffixed with `u`/`ull`.

  * Mandatory braces on all `if`/`else`/`for`/`while`/`do` blocks; opening and closing braces aligned.

  * Use `nullptr`, never `0` or `NULL`.

  * Avoid `auto` unless the type is explicitly named on the right-hand side.

## 5. Control Flow, Casts & Error Handling

* **Flat Control Flow (Early Returns):** Prefer flat error-checking with early returns over deeply nested `if` pyramids. Keep cleanup explicit and localized (e.g., helper `destroyXyz` on failure paths).

* **Conditionals:**

  * Booleans: `if (isReady)` / `if (!isReady)`.

  * Non-booleans: explicit comparisons (`if (count != 0u)`, `if (pData != nullptr)`).

  * No Yoda conditions (constants on the right).

  * `switch` on enums: omit `default` so the compiler warns on unhandled cases; mark intentional fallthrough with `[[fallthrough]]`.

* **Parameters:** Inputs before outputs; output parameters are pointers (`Type *pOutValue`). Non-const references are banned; `const Type &` is allowed for large read-only structs.

* **Casts:** C-style casts are banned. Use `static_cast` for arithmetic/enum conversions. Wrap `reinterpret_cast` (byte/ABI boundaries only) in small named helpers with a comment. `const_cast` is banned.

* **Enums:** Prefer `enum class` with an explicit underlying type (`enum class GfxResult : u32`). Use plain `enum` with explicit underlying type for bitmasks. Keep values contiguous from `0` when indexing lookup tables.

* **Errors & Asserts:**

  * Return explicit `Result` enums for fallible operations (Vulkan calls, `io_uring`, out-of-memory).

  * `ASSERT` verifies programming invariants only (never mutates state, never guards OS/allocation failures).

  * Expected runtime failures (allocation, I/O, device lost) must be handled cleanly at runtime.

  * Prefer `static_assert` for struct sizes, alignments, and ABI checks.

## 6. Memory, Data-Oriented Design & SIMD

* **Arena & Pool First:** All runtime memory comes from startup `mmap` arenas and fixed-size slab/pool allocators. No per-element heap allocations in hot paths; no `malloc`/`free` or `new`/`delete`.

* **Layout & Alignment:**

  * Group fields by access pattern (hot together, cold separate) and order size-descending to minimize padding.

  * Align hot arrays and GPU-shared structs explicitly (`alignas(16)`, `alignas(64)` for cache lines, 4096 for `O_DIRECT` I/O).

* **SoA & Contiguous Loops:**

  * Prefer Struct-of-Arrays (SoA) for hot iterated data and contiguous index/pointer walks over `(const T *pItems, u32 count)`.

  * Avoid pointer chasing, linked lists, and node-based trees.

* **Lookup Tables:** Replace finite `switch` ladders and branchy mappings with `constexpr` POD lookup tables indexed by enum/ID. Assert bounds in debug only.

* **SIMD Discipline:**

  * Design hot loops to be branchless (masks, `min`/`max`, selects, LUTs) and free of pointer aliasing.

  * Pad counts to lane width or handle remainders with an explicit scalar tail.

  * Measure and inspect generated assembly before forcing inlining (`FORCE_INLINE` discouraged).
