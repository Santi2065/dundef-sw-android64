# Static recompiler

`recomp.py` translates the game's 32-bit ARM library (ARMv5TE, Thumb-1, built by GCC 4.x) to
C++, which `build.py --recompile` compiles into the loader. The engine is the original one; it
just runs as native arm64/x86_64 code instead of through the JIT. The output is generated on
your machine from your own APK and is never distributed.

```bash
python3 build.py path/to/com.trendy-7.6.apk --recompile   # needs the Android NDK, cmake, ninja
```

## How a function is translated

- One C++ function per guest function: `u64 F_<addr>(r0, r1, r2, r3, sp, lr)` returning r1:r0.
  That is everything that crosses an AAPCS call in this library (GCC 4.x has no interprocedural
  register allocation): other registers are callee-saved, so they are plain locals.
- Registers are C locals and the flags four 0/1 locals; clang removes the flag work nobody reads.
  Memory is the identity-mapped guest arena, the stack is the guest stack.
- A load or store whose offset is an immediate, or a register the analysis knows holds a small
  constant (the GOT offsets of PIC code), adds it in 64 bits: the host instruction takes the
  offset itself. Guest memory ends below 4GB, so the address is the same.
- Code is found by recursive descent from each symbol. GCC's far jumps (`bl` inside the function,
  including to the cold blocks GCC moves past the end of a static function) become gotos; the
  literal pool after a call that never returns is data, and becomes a breakpoint.
- A small dataflow analysis tracks constants, library addresses, stack addresses and spilled stack
  slots. It finds switch tables (GCC's Thumb-1 PIC form, `target = table + table[i]` with the
  table addressed off the GOT base, often spilled to the stack), which become a C `switch`; a
  switch-shaped jump it cannot resolve leaves the whole function to the JIT.
- The prologue's saves of the caller's r4-r11 are dropped (in a translation they are dead locals),
  and so is the saved return address when the analysis accounts for every stack read that could
  see it: the epilogue then returns directly.
- Calls: direct `bl` goes through `rc::T[i]`. Calls through a GOT slot that holds one of the
  library's functions call it directly, guarded by a check that the slot still holds it; calls
  through the slot of `memcpy`, `memmove`, `memset`, `memcmp`, `malloc`, `free`, `sqrtf` or
  `fmodf` run the host function in place, guarded the same way against the loader's thunk for it.
  Other calls through the GOT and function pointers use a per-site cache that holds the host
  function, backed by a small table of recent targets for sites that call many (virtual calls, the
  script VM's natives). Imports the loader wraps with `IMPORT` (all of GL, most of libc) are found
  there like translations, so their calls skip the thunk; anything else reaches an import's
  handler from the thunk's address, or falls back to the JIT.
- The libgcc soft-float, comparison and division helpers are replaced at each call site by the
  native operation, with libgcc's results (saturating conversions, NaN to 0, division by zero to 0).
- ARM code: only the C++ `this`-adjusting thunks are translated. The rest is libgcc's C++
  exception unwinder, which the game never runs (it has no `throw`).

## At run time (`port/src/recomp.cpp`)

Each translation carries a checksum of the bytes it was made from. After the loader has applied
its own patches (soft-float hooks, HUD alignment, gamepad gate) it enables every translation whose
bytes still match and marks the function's entry with `svc #255`, so the JIT jumps into native
code whenever it reaches one. Everything else keeps running in the JIT.

- `adb shell setprop debug.ddport.recomp 0` turns translations off (same APK, JIT only).
- `debug.ddport.recomp N` enables only the first N functions: bisecting a broken translation.
- A jump into a function's own body that the translator did not resolve stops the game with a
  message naming the function, instead of carrying on wrongly.
