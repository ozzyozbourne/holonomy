# Holonomy

A small game and engine set in curved 3D space, written in C and Metal 4 for Apple Silicon Macs.

In curved space, walking in a loop can leave you facing a different way from when you started, even if you never turned off course. That effect is called *holonomy*, and it's the idea this game is built around.

> **Status:** just getting started. The memory arenas and slot map are done and tested, but there is no game to run yet.

## The idea

- **Truly curved worlds.** Hyperbolic space first, then spherical. No portals or tricks.
- **The engine is the game.** One program, all in code, with no editor.
- **Small and direct.** Plain C, a thin Objective-C layer for the window and Metal, and no third-party libraries.

## First milestone

Fly through an endless hyperbolic world made of dodecahedral rooms.

- [ ] Metal window and fly camera
- [ ] One dodecahedron with 90° between its walls, which is impossible in flat space
- [ ] Neighbouring rooms that fit together exactly, four around every edge
- [ ] Rooms out to a set view distance, with fog
- [ ] A loop around a pentagon that turns you by exactly 90°

After that comes a spherical world made of exactly 120 rooms.

## How it works

- Points are 4D vectors, and movement is a 4×4 matrix.
- Straight lines in curved space still look straight to the camera, so the GPU can draw ordinary triangles.
- Positions are stored relative to the current room, in 64-bit, so precision holds up far from the start.

## Requirements

The target is an Apple Silicon Mac running macOS 26 or later, with Xcode or its Command Line Tools.

## Tests

- `./build.sh test` runs everything.
- `./build.sh mutants` plants bugs in copies of the code and checks that the tests catch each one.
- `./build.sh soak` runs random tests with new seeds until you stop it.

## Further reading

- [Real-Time Rendering in Curved Spaces](https://page.math.tu-berlin.de/~sullivan/L/03W/Vis/curved-sp.pdf), Jeff Weeks, 2002
- [Adapting Game Engines to Curved Spaces](https://doi.org/10.1007/s00371-021-02303-2), Szirmay-Kalos and Magdics, 2021
- [Numerical Aspects of Hyperbolic Geometry](https://arxiv.org/abs/2404.09039), Celińska-Kopczyńska and Kopczyński, 2024

## License

[MIT](LICENSE)
