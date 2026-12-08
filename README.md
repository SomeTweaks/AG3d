# AG3d

A lightweight 3D game engine I'm building from scratch in C++.

I started AG3d because I wanted to try making my own game engine instead
of relying on something like Unreal or Unity. I like having control over
how things work, so I'm experimenting with procedural generation,
rendering, physics, and editor tools.

The idea is to generate more of the world and its geometry through code
instead of depending on huge amounts of ready-made assets. It's still a
work in progress, and I'm adding and changing things as I go.

## What it has so far

-   Custom C++ engine loop
-   [x] 3D rendering pipeline
-   Basic physics and projectile systems
-   [x] `PhysicsVehicles` --- experimental vehicle physics
-   [x] `PhysicsWater` --- experimental water physics
-   ImGui-based editor with a viewport and parameter inspector
-   Procedural generation systems in development

## Repository structure

  -----------------------------------------------------------------------
  Directory                           What's inside
  ----------------------------------- -----------------------------------
  `AG3dC++/`                          Main engine code, rendering, math,
                                      and procedural systems

  `game/`                             Gameplay code, weapons,
                                      projectiles, and entities

  `Projects/`                         Test scenes and sandbox projects

  `TestMat/`                          Material and shader tests
  -----------------------------------------------------------------------

## The idea

I want AG3d to rely less on ready-made assets and more on things that
can be created directly by the engine.

For example, instead of manually making every object or part of an
environment, I'd like to be able to generate more of it at runtime using
procedural systems. I'm also experimenting with physics systems like
`PhysicsVehicles` and `PhysicsWater`.

The project is mainly a way for me to learn, experiment, and see how far
I can take a custom engine written in C++.

## Roadmap

-   [x] Core engine loop
-   [x] 3D rendering pipeline
-   [x] Basic physics and projectiles
-   [x] `PhysicsVehicles`
-   [x] `PhysicsWater`
-   [x] ImGui editor viewport
-   [x] Parameter inspector
-   [ ] More procedural mesh generation
-   [ ] Draw-call optimization

## Building

Currently developed and tested on **Windows with MSVC**.

Build instructions and dependencies may change while I'm working on the
engine. Compiled binaries, local build folders, and large test assets
are not included in the repository.

## Development

AG3d is a personal project, so things are still changing quite often.
Some systems work, others are experimental, and there's still a lot I
want to improve.

I'm building it step by step and using it to experiment with engine
architecture, procedural generation, graphics, and physics.

## Feedback

If you're interested in custom game engines or low-level C++
development, feel free to check out the code or open an issue.
Suggestions and feedback are welcome.

------------------------------------------------------------------------

*AG3d --- built from scratch in C++.*
