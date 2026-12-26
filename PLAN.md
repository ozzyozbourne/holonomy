# Milestone 1: fly through a hyperbolic dodecahedron world

**Shape:** one program in C, with Objective-C only for the window and Metal 4. No editor, no plugins, no engine/game split. Apple Silicon, macOS 26 or later.
**Location:** `/Users/ozzy/project/holonomy`, built with one `build.sh` that calls clang directly.
**Look:** glowing frames on a dark background.

## Build order (each step lands with its tests)
1. **Slot map and arenas:** the `Allocator` interface, a permanent arena, a per-frame arena, and the slot map with its misuse problems fixed.
2. **Window and one room:** window, input, Metal, live shader reload, and a dodecahedron with see-through walls. The same renderer can also draw offscreen for tests.
3. **Geometry and flying:** 64-bit points and matrices, `game_step`, camera, wall crossing. Hegel is set up here.
4. **The world:** every room in view, with fog.
5. **Markers and the holonomy arrow:** drop a glowing marker in a room, fly a loop, and find it again. Markers live in the slot map. Home is the first marker.

## The world needs no stored rooms
- Every room is identical, so the rooms around you always form the same pattern. We compute that table once (about 13,000 matrices for view distance 4) and reuse it from every room.
- A marker's room is named by its path of faces **from the room you are in**. Each crossing updates and shortens that path. Paths are exact whole numbers, so the same room always gets the same name.
- A path is limited to 64 faces. A marker beyond that is removed, and its handle safely fails. If home is lost this way, the current room becomes home and the arrow resets.
- Rooms with their own contents, stored in a slot map, come later.

## Rules
- The camera is stored relative to its room, and its matrix is corrected after **every step**.
- Crossing a wall reflects through it, then flips the room through its centre. Face labels swap to their opposites at each crossing.
- Room-to-screen matrices, projection included, are computed in 64-bit on the CPU, then sent as 32-bit.
- A room is drawn if its centre is within view distance 4 (about 1,100 rooms). Fog is solid by 2.7, so rooms never pop in. There is space for 2,048 rooms, and going over is a checked error.
- `game_step(Game *, const Input *, double dt)` never reads the clock, devices or system randomness, and runs on one thread. A `dt` that is zero, negative or not a number changes nothing; above 0.1 s it is clamped. Moves are split into pieces of at most 0.05.
- The frame arena is CPU-only and reset every frame. GPU data is copied into one of 3 Metal buffers, one per frame in flight.
- Important checks stay on in release builds. Simulation code uses `-ffp-contract=off` and never fast-math.
- The arrow shows the starting direction carried back along the straight line from home. It says "too far" beyond 20 radii, where 64-bit accuracy runs out.
- GPL projects are for reading only.

## Testing
Operations and rules are written once, on top of one `choose(n)` function. Four things can drive it: every combination (exhaustive), a printed seed (DST), Hegel, or a saved list that replays a failure.

- **Files:** `test/pt.h` (the drivers), `test/test.c` (models, rules and simulations), `test/mutants.sh`.
- **Slot map:** compared after every step with a plain list of every handle ever issued, plus a check of the free list from inside. Steps include running out of memory and recycling live, recycled, stale and forged handles. Tests use the typed functions, tiny first chunks and one item over 1 KB.
- **Exhaustive:** every sequence of up to 8 slot map steps, and every path of up to 5 rooms, checked against separate exact whole-number maths.
- **Arenas:** alignment, exact fill, overflow, reset, and blocks never overlapping.
- **Flying:** each step is compared with a separately computed answer for distance, direction and turn. The camera must stay inside its room and never be mirrored, and a landmark must not move on screen when you cross a wall.
- **Pentagon:** flown through `game_step` from 50 random poses without turning, sides of 1.0613. It must return to the same room turned by 90°, within 1e-12 radians.
- **Pixels:** three fixed views drawn offscreen by the real renderer, compared with a small CPU ray tracer for frames, colour and fog. Metal validation alone passes even on a black screen.
- **Mutation:** the unbroken code must pass first. The script fails if a bug survives, doesn't apply or doesn't compile. Start with the 11 slot map bugs, then add bad recycling, a mirrored crossing, unswapped faces, half speed, an upside-down picture, wrong fog and a transposed matrix.
- **ASan poisoning:** ASan can't see inside our own allocators, so we mark memory ourselves. Arenas poison everything on reset and unpoison each piece as it's handed out, with a small gap between pieces. The slot map poisons an item once it's recycled. Item sizes are rounded up to 8 bytes, because ASan can miss the tail of smaller ones. Tests touch freed memory on purpose and require ASan to stop them.
- **Hegel is optional:** every test also runs without it, using seeds and simple step deletion. `get_hegel.sh` downloads version 0.53.10, checks its SHA-256, then fixes its library path. Hegel tests are built with `-fsanitize-recover=address -fsanitize-trap=undefined` and have a timeout.
- **Replay:** the game saves its build ID, start state and every step's input, so `holonomy --replay FILE` can repeat a crash.
- **What repeats:** slot map tests and room paths chosen by whole numbers repeat in every build. Anything that flies repeats only with the same program on the same macOS version.
- Every real bug we fix becomes a regression test, and a mutant if it can be planted.

## Commands
- `build.sh debug | release`: build the game.
- `build.sh test`: everything except mutants and soak, with memory checkers, in under a minute.
- `build.sh mutants`: run before committing changes to tested code.
- `build.sh soak`: optimised build, long random flights until stopped.

## Done when
- `test` and `mutants` both pass.
- Over 10 million steps the camera matrix error stays below 1e-13 and the camera stays in its room. Flying 10 radii out and back lands within 1e-9.
- The game runs clean with memory checkers and Metal's API and shader validation on.
- 60 seconds of flight on your M2 misses at most 5 frames.
- You can drop a marker, fly a loop, and find it again with the arrow turned.

## Housekeeping
- `.gitignore`: add the Hegel folder, `.hegel/` and recordings.
- README: say the game has no third-party libraries and that Hegel is an optional test tool.

## Later
- Rooms with their own contents and GPU resources that get freed. Freed slots then wait for the frame **being recorded**, not the last one submitted, tested with the fake GPU.
- Spherical 120-room world, collision and walking, then UI, sound and models. Fuzzing starts when we load files.
