# FLIP Fluid

An interactive 2D fluid simulation that runs in the browser. The solver is written in C++ with
[raylib](https://www.raylib.com/), compiled to WebAssembly with Emscripten, and hosted in a small
React + Vite page that provides live controls.

Browser version is available at https://daniel-klos.github.io/flip-fluid-browser/

You can push the fluid around, draw walls, spawn or delete particles, and change physical and
rendering parameters while it runs.

<p align="center">
  <img src="docs/smoothed.png" alt="Fluid rendered as a smooth shaded surface, coloured by diffusion, flowing around hand-drawn walls" width="800">
  <br>
  <em>Smoothed rendering: particles are splatted into a density field and shaded as one surface.</em>
</p>

<p align="center">
  <img src="docs/particles.png" alt="The same scene drawn as individual particles, coloured by diffusion, showing vortices in the fluid" width="800">
  <br>
  <em>Particle rendering: the same scene drawn as individual particles, with vortices visible in the colouring.</em>
</p>

## Features

- **PIC / FLIP / APIC hybrid** particle-in-cell solver on a staggered (MAC) grid, with adjustable
  FLIP and APIC blend ratios.
- **Pressure projection** with a multigrid-preconditioned conjugate gradient solver (default).
  Plain multigrid W-cycles and red/black SOR are also available.
- **Density correction**, so particles don't clump or drift apart over time.
- **Particle–particle collisions** through a spatial hash grid.
- **Vorticity confinement** and **surface tension**.
- **Temperature and fire mode**: heated particles become buoyant.
- **Interactive tools**: drag, attract, repel, spawn particles, delete particles, draw walls, erase
  walls, and zoom/pan.
- **Smooth surface rendering**: particles are splatted into a density field, blurred, and shaded
  with a bevel, lighting, an outline and foam. A plain particle-sprite view is also available.
- **Debug views**: colour by diffusion, velocity, vorticity, temperature or pressure.
- **Frame timing overlay** with optional GPU timing.

## Project layout

```
.
├── build.bat                  # Builds the simulation to WebAssembly (frontend/public/sim.*)
├── src/
│   ├── main.cpp               # Entry point and the C API exported to JavaScript
│   ├── assets/                # Particle and obstacle textures
│   ├── core/                  # Main loop, input handling, per-frame context
│   ├── simulation/            # Fluid state and solver stages
│   │   ├── simulation_state.hpp   # Particle and grid data (FluidState)
│   │   ├── fluid_handler.hpp      # One simulation step, tools, collisions
│   │   ├── transfer_grid.hpp      # Particle <-> grid transfers (PIC/FLIP/APIC)
│   │   ├── pressure_solver.hpp    # SOR / multigrid / multigrid-PCG projection
│   │   ├── density_projection.hpp # Density correction
│   │   ├── surface_tension.hpp
│   │   ├── collision_grid.hpp     # Spatial hash grid for particle collisions
│   │   └── obstacle_handler.hpp   # Drawing and erasing walls
│   ├── rendering/             # Fluid, obstacle and scene rendering
│   │   └── shaders/           # Fragment shaders (*_web.fs are the WebGL 1 versions)
│   └── util/                  # Frame timer, thread pool, helpers
└── frontend/                  # React + Vite page that loads the WebAssembly module
    ├── public/                # Build output from build.bat (sim.js, sim.wasm, sim.data)
    └── src/
        ├── Sim.tsx            # Creates the canvas and loads the module
        ├── Controls.tsx       # Control panel
        └── simModule.ts       # TypeScript types for the exported C functions
```

## How it works

Each frame, `FluidHandler::UpdateEnvironment()` runs one simulation step:

1. **Advect** the particles with their velocities.
2. **Resolve collisions** between particles, then against walls and obstacles.
3. **Classify grid cells** as fluid, air or solid, and compute the grid density used for density
   correction.
4. **Heat and buoyancy**, if fire mode is on.
5. **Transfer to the grid**: particle velocities are splatted onto the MAC grid with the correct PIC/APIC ratio.
6. **Body forces**: gravity, user tools and vorticity confinement.
7. **Surface tension.**
8. **Pressure projection**, which makes the velocity field divergence-free.
9. **Transfer back to the particles** with the correct PIC/FLIP ratio.

## Building

The build script expects this toolchain:

- **Emscripten**, installed at `C:/raylib/emsdk`, with `emcc` on your `PATH` (run `emsdk_env.bat`
  first).
- **raylib 5** source at `C:/raylib/raylib/src`, with the web library built at
  `C:/raylib/raylib/src/web/libraylib.a`.
- **Node.js** to run the frontend.

If your paths are different, edit them in `build.bat`.

### 1. Compile the simulation

From the repository root, run:

```bat
build.bat
```

This writes `sim.js`, `sim.wasm` and `sim.data` to `frontend/public/`. The `.data` file holds the
textures and the WebGL 1 shaders. `build.bat` gives each of them a plain name (for example,
`src/rendering/shaders/fluid_blur_web.fs` becomes `fluid_blur.fs`), and the C++ loads them by
those names.

### 2. Run the frontend

```bat
cd frontend
npm install
npm run dev
```

Then open the URL that Vite prints. The app is served under `/flip-fluid-browser/`.

For a production build, run `npm run build`. The output goes to `frontend/dist/`.

> **Note:** `main.cpp` includes the Emscripten headers unconditionally, so the code currently builds
> only for the web. A desktop build would also need the shaders and textures next to the
> executable, because they are loaded by bare file name.

## Controls

| Input             | Action                                                   |
| ----------------- | -------------------------------------------------------- |
| Left/right mouse  | Use the tool selected under **Pointer Action**           |
| `T`               | Toggle the frame timing overlay                          |

The control panel also has:

- **Pause / Step** to stop the simulation or advance it one frame at a time.
- **Fire** to turn on heating and buoyancy (in Temperature render mode).
- **Timing** to show the frame timing overlay.
- **Pointer Action**, **Brush Size** and **Force Strength** for the mouse tools.
- **Physics sliders**: vorticity, surface tension, viscosity (sets the APIC ratio to 1 − viscosity),
  liveliness (the FLIP ratio) and gravity X/Y.
- **Render Mode** (diffusion, velocity, vorticity, temperature or pressure) and **Render Type**
  (smoothed or particles).
- **Rendering sliders** for the smooth-surface shader: field resolution, threshold, bevel,
  lighting, outline, and water and foam colours.

## Configuration

Starting values are set in `main()` in [src/main.cpp](src/main.cpp):

| Setting             | Default | Meaning                                                  |
| ------------------- | ------- | -------------------------------------------------------- |
| `WIDTH`, `HEIGHT`   | 2400 × 1300 | Simulation size in pixels                            |
| `gridNumX`          | 258     | Horizontal grid cells; must be a power of 2, plus 2      |
| `numParticles`      | 30000   | Starting particle count                                  |
| `gravityY`          | 5500    | Downward gravity                                         |
| `flipRatio`         | 0.3     | PIC/FLIP blend (0 = PIC, 1 = FLIP)                       |
| `apicRatio`         | 1.0     | APIC blend                                               |
| `vorticityStrength` | 30      | Vorticity confinement strength                           |
| `surfTenStrength`   | 10      | Surface tension strength                                 |
| `maxFps`            | 120     | Target frame rate and simulation time step               |

The pressure solver method is set in `PressureSolver::method` in
[src/simulation/pressure_solver.hpp](src/simulation/pressure_solver.hpp).

## Adding a control

1. Add an `EMSCRIPTEN_KEEPALIVE` getter and setter inside the `extern "C"` block in `src/main.cpp`. This is a change to the C++ code so you will need to run build.bat after this as well.
2. Declare the method in `frontend/src/simModule.ts`, with a leading underscore (for example,
   `_setMyValue`).
3. Add a slider for it in `frontend/src/Controls.tsx`.

Rendering parameters work differently: they go through `setRenderParam(id, value)`. The order of
`FluidRenderer::RenderParam` in `fluid_rendering.hpp` must match the `P` table in `Controls.tsx`.
