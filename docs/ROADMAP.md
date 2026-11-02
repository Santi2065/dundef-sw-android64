# Roadmap

Long-term goal: a remaster of the original game *in place*. The untouched 2012 engine keeps
running; performance and graphics are modernized around it. Everything stays "bring your own
APK": the repository only ships tools, and anything derived from the game is generated on the
user's machine.

Not planned:

- **A remake in Unreal Engine 5.** Chromatic Games already sells a remake of the first game
  (*Dungeon Defenders: Awakened*, UE4), the game's assets can't be distributed, and UE5 bakes
  assets in at build time, so every user would need the 100+ GB editor.
- **A desktop port.** Dungeon Defenders already runs natively on PC.
- **Internet play through OpenSpy.** It is unknown whether OpenSpy supports this game, and the
  game would send the player's GameSpy login to a third-party server.

## Phase 1: static recompilation (performance) — working, experimental

`build.py --recompile` translates the game's ARM code to C++ on the user's machine and compiles
it into the loader (see `port/recomp/README.md`). State on 2026-11-01:

- 49,051 of 49,125 functions (99.85%) run as native code. What stays in the JIT: libgcc's C++
  exception unwinder (the game never throws), UGameViewportClient::Exec (two switch tables share
  one stack slot) and a few dozen functions with instructions the translator does not handle.
- Function prologues no longer store the caller's registers or the return address (211k store
  instructions gone from the code), and calls through the GOT to the game's own functions are direct.
- Calls into the loader's imports (GL, libc; about 1.15 million per second in the tavern) skip
  the thunks: memcpy, memmove, memset, memcmp, malloc, free, sqrtf and fmodf run in place at the
  call site, and every import wrapped with `IMPORT` (all of GL, most of libc) has a direct entry
  that the call-site caches reach like a translated function. About 18k calls per second still
  go through a thunk (atomics, clock_gettime, pthread). In the emulator the call path went from
  16% of the loader library's CPU samples to 2%.
- Call sites with many targets (virtual calls, the script VM's natives) find them in a small
  table of recent targets before the full one.
- Loads and stores with a constant offset (1.36 of the 1.45 million in the code) add it in 64
  bits, so the host instruction takes it, and the loader exports only JNI_OnLoad, so generated
  code reaches its globals without the GOT. With the direct imports: 8% less CPU in the loader's
  library than the build before them (emulator, tavern, alternating runs).
- GL calls that would not change the context's state (rebinding the bound buffer or texture,
  setting a vertex attribute to what it already is) are skipped: about 50k of the 400k per second
  in the tavern. The cache is reset whenever the game creates or switches its EGL context.
- Emulator: menus, the tavern and The Deeper Well run correctly at 60 fps; the game's two busiest
  threads use about a third of a core instead of 71% with the JIT.
- OnePlus Pad 3 (arm64): runs well and the device stays cool.
- Tried and dropped: keeping the frames' stack slots in C locals (an escape analysis, checked
  against memory for 17 minutes of play). clang already forwards the translated code's stack
  stores to its loads within a function; promoting whole frames only added register pressure
  (FBox::TransformBy grew from 8,050 to 9,724 arm64 instructions) and no measurable speed.
- Galaxy S23 Ultra (arm64, Android 16), profiled with simpleperf: 120 fps in the tavern and in
  combat. In the tavern the game uses about 1.1 cores: 75% of it in the loader's library (the
  translated engine), 16% in the Adreno GL driver. In combat the game thread uses about 0.6 of a
  core, spread over the script VM (CallFunction, FindFunction, exec*), skeletal animation,
  collision and matrix math, none above 2.6%. Startup to the title screen went from about 14 s to
  9 s once clock_gettime (3 million calls a second while loading) and StaticAllocateObject stopped
  going through thunks and the JIT.

Next:

1. Longer play sessions and full waves of combat on more devices.

## Phase 2: graphics

- **Shaders**: the game's GLSL passes through `glShaderSource`, so it can be rewritten there:
  tone mapping, bloom, FXAA/SMAA, better lighting.
- **Texture packs**: textures are identified by hash at upload time and replaced by higher
  resolution versions. Packs are generated locally from the user's own APK (for example by an
  AI upscaling script), so nothing from the game is distributed.
- **Filtering and antialiasing**: anisotropic filtering, MSAA.
- **Vulkan**: only if measurements on a phone show the GL driver as a bottleneck. None of the
  visual work above needs it.
