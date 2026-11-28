# EditCore (`libeditcore`)

A portable, zero-dependency **C99** library providing the headless essentials for building fast, memory-efficient text editors anywhere your bindings allow.

## Design Goals

- **Pure C99, Zero Core Dependencies:** Compiles cleanly with `-std=c99 -pedantic -Wall -Wextra -Werror` and exposes a flat C ABI (`include/editcore.h`).
- **Headless Essentials Only:** Document storage, UTF-8 navigation, multi-cursor selections, atomic transactions & undo/redo, edit deltas, extmarks, streaming search, and headless viewport/damage tracking. Keymaps, modal editing, commands, rendering, and I/O stay in your host or scripting layer.
- **Built for Huge Files:** Backed by a cache-friendly **B-Tree Piece Table** with zero-copy original buffer support, append-only arena pages, and `O(log N)` byte/line indexing.
- **Embeddable & Bindable:** No global mutable state, caller-provided allocator hooks (`ec_allocator`), and first-class Lua C API bindings (`bindings/lua`).

## Building & Testing

```sh
make test     # Build libeditcore and run unit + differential fuzz tests
make san      # Run tests with AddressSanitizer + UndefinedBehaviorSanitizer
make bench    # Run huge-file performance and memory benchmarks
make lua      # Build and test the LuaJIT / Lua C API binding
```

Or with CMake:

```sh
cmake -B build && cmake --build build && ctest --test-dir build --output-on-failure
```

## License

MIT — see [LICENSE.txt](LICENSE.txt).
