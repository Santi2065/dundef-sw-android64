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

- 49,025 of 49,118 functions (99.8%) run as native code. What stays in the JIT: libgcc's C++
  exception unwinder (the game never throws), UGameViewportClient::Exec (two switch tables share
  one stack slot) and a few dozen functions with instructions the translator does not handle.
- Function prologues no longer store the caller's registers or the return address (211k store
  instructions gone from the code), and calls through the GOT to the game's own functions are direct.
- Calls into the loader's imports (GL, libc; about 1.15 million per second in the tavern) go
  straight to the handler: the thunk's address gives its id, with no hash lookup, no shared
  counter and no TLS lookup unless the call fails or re-enters the guest. memcpy, memmove,
  memset, memcmp, malloc and free (65% of those calls) run in place at the call site, which
  leaves about 400k calls per second, all GL. In the emulator this cut the import path from 16%
  of the game's CPU samples to under 3%.
- GL calls that would not change the context's state (rebinding the bound buffer or texture,
  setting a vertex attribute to what it already is) are skipped: about 50k of the 400k per second
  in the tavern. The cache is reset whenever the game creates or switches its EGL context.
- Emulator: menus, the tavern and The Deeper Well run correctly at 60 fps; the game's two busiest
  threads use about a third of a core instead of 71% with the JIT.
- OnePlus Pad 3 (arm64): runs well and the device stays cool.

Next:

1. Longer play sessions and full waves of combat on more devices.
2. A profile on a phone (simpleperf) to find what else is worth translating differently. In the
   emulator the rest of the time is mostly the emulator's own GL transport, which a phone does
   not have.

## Phase 2: graphics

- **Shaders**: the game's GLSL passes through `glShaderSource`, so it can be rewritten there:
  tone mapping, bloom, FXAA/SMAA, better lighting.
- **Texture packs**: textures are identified by hash at upload time and replaced by higher
  resolution versions. Packs are generated locally from the user's own APK (for example by an
  AI upscaling script), so nothing from the game is distributed.
- **Filtering and antialiasing**: anisotropic filtering, MSAA.
- **Vulkan**: only if measurements on a phone show the GL driver as a bottleneck. None of the
  visual work above needs it.
