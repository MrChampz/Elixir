# Neural simulation and tinyNeDO examples

The `codex/nedo-integration` branch adds native Tiny-NeDO v3 simulation to Elixir.
The **NeDO Examples** tab provides all fifteen examples, including soft solids,
rigid coupling, rods, tearing, learned folding, and smoke. See the catalog below.

## Dense cloth playground
Open **NeDO Cloth** in the Editor or launch `Editor --nedo`. The playground runs a
9,409-vertex sheet (97 × 97 vertices, 18,432 triangles) with two fixed corners, gravity,
wind, a sphere, and a ground plane. A render-only 193 × 193 grid adds a smooth
surface with 37,249 vertices and 73,728 triangles. The cloth uses a solid blue
material without a checker pattern. The Editor uses two substeps, two learned
V-cycles per substep, and 32 strain sweeps at the end of each substep, with a 1.05
stretch target.
Use **Pause / Play**, **Reset cloth**, and **Wind on / off**. Drag to orbit the camera
and use the wheel to zoom. Inactive tabs do not advance the simulation.

## Implementation

`Engine/Nedo/ClothMesh.h` prepares arbitrary manifold triangle meshes. It computes
surface masses, membrane rest metrics, rest dihedral angles, per-vertex gradient
incidence lists, sorted fine adjacency, and two deterministic BFS clustering levels.
Clusters contain at most 16 nodes and retain self-loops at each graph level.

`Engine/Nedo/Solver.h` uses the existing graphics context, shader loader, buffers,
compute pipelines, and command buffers. It runs the published width-32, three-level
Tiny-NeDO v3 network using the bundled pretrained FP32 weights. No Python, PyTorch,
CUDA, FP16 arithmetic, cooperative matrices, or new runtime packages are required.
The model is inference-only; training is not part of the engine.

Each substep predicts damped motion, evaluates membrane and rest-angle bending
energies, gathers gradients, and performs learned V-cycles with persistent gradient,
accepted-displacement, and log-scale history. The network uses both coarse levels,
residual message passing, normalization, nonlinear decoding, and its learned scale
controller. Accepted displacements are bounded by both the configured meter limit and
one quarter of the shortest incident rest edge. This trust radius scales with mesh
resolution. After the learned iterations in each substep, mass-weighted edge
projections limit tensile
strain toward `MaximumStretch` (1.1 by default). Edges are colored into independent
batches, with barriers between colors to avoid vertex read/write races. Rest-geodesic
tethers to the nearest fixed anchor prevent accumulated extension over many edges;
unanchored components have no tethers. These sweeps also update the accepted-
displacement history and preserve pins and analytic sphere/ground contact.
`StretchIterations` controls convergence (32 sweeps per substep by default); the strain limit is a
projection target, not an exact one-sweep guarantee. The neural forward pass itself
is unchanged. Pin positions and vertex masses remain unchanged. Reset clears velocity
and neural history as well as restoring rest positions.

FP32 gradient gathers replace scatter atomics. Neural restriction and global pooling
retain the reference's fixed-point integer reductions. Buffers transition once at the
start of each compute sequence. One global memory dependency separates each dependent
stage, replacing a barrier for every buffer at every dispatch.

The encoder computes its global gradient RMS once per learned V-cycle. A parallel
64-thread reduction writes that scale to one extra float4 after the reduction parts;
all encoder groups reuse it. The update kernel uses 256 threads per group to reuse
its weight tile across more vertices. Four-channel pooling tiles keep shared memory
below 32 KiB and retain the original 64-vertex fixed-point sums and rounding. The
checkpoint, FP32 arithmetic, hierarchy, substeps, and iteration counts are preserved.

The Editor uses `RecordStep` to record compute and drawing into the same frame command
buffer. It performs no CPU readback, device-idle wait, or fence wait in the per-frame
solver path. Queue ordering and compute/vertex dependencies protect shared positions
across frames. Keep the solver and context alive until those commands complete.
`RecordStep`, `Step`, `Infer`, and `Reset` run on the rendering thread;
`GraphicsContext::RunRenderTaskAndWait` can marshal calls there. `Step` remains a
synchronous convenience API for tests and offline use; it submits and waits for its
own command buffer. `Infer` and `Reset` are synchronous diagnostic/control operations.
Run reset before recording steps that will use its result.

`ClothSurface.cs.hlsl` reads the solver positions on the GPU and evaluates a
Catmull-Rom surface with analytic derivatives. It writes render-only positions and
smooth normals to a device-local buffer, once per render vertex per frame. The
vertex shader then reads that buffer instead of repeating the interpolation for
indexed drawing. The viewport resolution cap preserves its aspect ratio. CPU copies
happen only through the explicit `ReadPositions` diagnostics and `Infer` output API. Mapped storage and
staging factories accept explicit transfer usages so diagnostic copies are valid on
Vulkan. The strain projection is an Elixir safeguard added after dense-mesh
trajectory tests exposed unbounded stretch; it is not part of the published neural
forward pass.

## Performance measurements

With the current 97 × 97 simulation and 193 × 193 smooth render surface, the
Debug Editor on Apple M5/macOS/MoltenVK measured approximately 59–60 FPS and the
same number of fixed simulation steps per second. Typical median frame intervals
were 16.6–16.8 ms and p95 was 17–19 ms. The 600-step regression averaged about 10.7 ms
per synchronous step and sampled a maximum edge stretch of 17.9%. Recorded and
synchronous trajectories matched exactly. These measurements retain FP32 inference,
wind, sphere/ground contact, and strain safeguards.

The Editor records at most one fixed physics step per rendered frame. After a delayed
frame, it retains at most one step of catch-up backlog to absorb timing jitter.
This prevents catch-up work from trapping presentation at a lower refresh rate. On
hardware that cannot render 60 frames per second, simulation also advances at fewer
than 60 steps per second; frame and simulation rates are reported together.

The original 65 × 65 performance baseline on Apple M5 with macOS/MoltenVK
sustained 60 FPS in the Debug Editor and 60 fixed
simulation steps per second with 4,225 simulated vertices and 8,192 triangles.
Five-second samples over two minutes showed a median frame interval near 16.67 ms
and a typical p95 near 17 ms. This is the frame cadence with presentation enabled,
not an isolated GPU timestamp. The frame rate is limited by the display/presentation
cadence; no uncapped-FPS claim is made.

At that resolution, the 600-step dense regression fell from about 30 ms to about
11 ms per synchronous step, including periodic readback and assertions. Physical settings stayed at two
substeps, two learned V-cycles per substep, and 16 strain sweeps per update. The
maximum sampled edge stretch remained about 20.3%. FP32 inference, mesh resolution,
wind, sphere/ground contact, and strain safeguards were retained.

To reproduce frame measurements, launch from the Editor runtime directory:

```sh
ELIXIR_NEDO_BENCHMARK=1 ./Editor --nedo
```

On Windows PowerShell:

```powershell
$env:ELIXIR_NEDO_BENCHMARK = "1"
.\Editor.exe --nedo
```

The optional log reports FPS, p50/p95 frame intervals, simulation steps per second,
and simulated vertex count every five seconds. Benchmarking is off by default.
The regression test records `MillisecondsPerStep` and `MaximumEdgeStretch` in Google
Test XML. `NedoRecordedStepsMatchSynchronousTrajectory` compares every dense-mesh
vertex after 60 submitted frames against the synchronous execution of the same steps.
Windows performance and native compilation still require Windows validation; local
measurements do not establish performance on other GPUs or scenes.

## API example

```cpp
const auto mesh = Elixir::Nedo::ClothMesh::Grid(97, 2.0f, 2.2f);
Elixir::Scope<Elixir::Nedo::Solver> solver;
if (mesh)
{
    context.RunRenderTaskAndWait([&]
    {
        solver = Elixir::Nedo::Solver::Create(
            context,
            loader,
            *mesh,
            "Assets/Nedo/tiny_nedo_v3_w32.f32.bin"
        );
        if (solver) solver->Step(1.0f / 60);
    });
}
```

The context and loader must be initialized. Mesh lengths use meters, time uses
seconds, and masses use kilograms. `SSettings` documents the physical coefficients.
Step duration must be between 0.00001 and 0.1 seconds; the Editor uses fixed 1/60-second
steps, at most one step per rendered frame. Iteration and substep counts are
bounded to prevent unbounded command recording. Invalid geometry, settings, model
files, resource limits, and shader creation failures stop safely with engine errors.

## Provenance and reference validation

- [NeDO](https://github.com/zhojyu/nedo), commit
  `50b39c715a5ccbe2599a58eaea6a425e58de780c`, provides the original algorithm.
- [tinyNeDO](https://github.com/wrong-nebula/tinyNeDO), commit
  `f75915d6b3a58e9aceff3924bcd55795c2e20c84`, supplies the compact v3 architecture,
  pretrained checkpoint, Slang kernels, cloth energy formulas, and published goldens.
- `Shaders/Nedo/Network.hlsl` adapts `shaders/slang/tiny_nedo_v2.slang` plus
  `tiny_nedo_v3_super.slang` to baseline FP32 HLSL and ordinary integer atomics.
- `Shaders/Nedo/Physics.hlsl` adapts the membrane and dihedral derivatives from
  `native/vulkan/shaders/physics_cloth_grad.comp`, with per-element storage and gathers.
- The checkpoint and tensor layout are in `Assets/Nedo`. The upstream Apache-2.0
  license and NOTICE are retained in `Elixir/Vendor/tinyNeDO`.

`NedoMatchesPublishedTinyV3ForwardPasses` compares all vertices of two complete
V-cycles against the upstream `cloth_hang` FP32 goldens, including pin masks and
learned next log scales. The network tolerance follows upstream's 0.5% relative
maximum update error. This checks against an external implementation rather than
another copy of the engine's own shader formulas.

The fixture is a little-endian `NED3` header, vertex/index/set counts, rest xyz,
triangle indices, pins, and two sets of gradient/history/log-scale inputs followed
by published update/log-scale outputs. Regenerate it from the pinned upstream checkout:

```sh
node Tools/Nedo/ExportTinyReference.mjs /path/to/tinyNeDO \
  Elixir/Tests/Assets/Nedo/ClothHang.reference.bin
```

The FP32 checkpoint SHA-256 is
`72b518e2f42c788a4bb2090f354611052b607dc972e4bbea0f942b801737a9b1`.
The exporter reads published outputs; it does not bless engine-produced results.
A dense-cloth regression advances the 9,409-vertex Editor mesh for ten simulated
seconds, samples edge lengths every ten frames, and requires the maximum edge
stretch to remain below 25% while the cloth moves and retains pins and contacts. A render-surface test checks exact interpolation at simulation-grid samples and
finite, unit-length normals. Additional tests cover masses, adjacency,
invalid meshes, fixed pins, finite motion,
sphere/ground constraints, reset, steps inside a recording frame, recorded/synchronous
trajectory equivalence, and rejected settings
and model paths. GPU tests are under `VulkanShaderTest` and inherit the project's existing `gpu` CTest label.

## Complete example catalog

The **NeDO Examples** tab runs all thirteen native presets and both browser smoke
examples. The earlier **NeDO Cloth** tab retains its dense, smooth cloth playground.
Open a specific example with `Editor --nedo-examples sphere3` (or another ID below).
Resources load when selected; switching examples retires submitted GPU work before
releasing the previous scene.

| ID | Behavior |
| --- | --- |
| `sphere3` | Three cloth layers, spinning sphere, friction, VT/EE self-contact |
| `trampoline` | Pinned cloth supporting a tetrahedral soft body |
| `jelly` | Volumetric elastic tetrahedra and analytic box contact |
| `abd_box` | Cloth layers over a translating and rotating box |
| `curtain` | Hanging cloth with a swinging sphere |
| `pull` | Cloth on a table with Gaussian pinch-pull interaction |
| `cape` | Pinned cape with capsule collisions and wind |
| `hammock2way` | Cloth and rigid bodies exchanging contact forces |
| `torusknot` | Cloth against a baked 3D torus-knot signed-distance field |
| `tear` | Falling sphere, plastic deformation, torn faces and disabled hinges |
| `rl_fold` | Published PPO actor controlling two grippers, then holding and restarting |
| `hair_rods` | Stretch and bend rod energies, animated roots, wind, camera-facing ribbons |
| `stress` | 193-by-193 physical cloth with a subdivided render surface |
| `smoke2d` | 192-by-192 Eulerian smoke with a movable circular obstacle |
| `smoke3d` | 40-cubed Eulerian smoke with a movable sphere and volumetric rendering |

Use **Pause / Play**, **Reset**, and **Wind** for playback. **Change tool** cycles
between orbit, pull/smoke injection, and collider dragging; the status shows the
current tool. Shift-drag also activates pulling or smoke injection. Dragging an
analytic sphere or box disables its scripted animation, and releasing it applies
the throw velocity. Reset restores scripted motion, topology, material state,
rigid state, root targets, and the folding episode. The smoke collider tool moves
the obstacle; the injection tool adds density, heat, and a pointer velocity impulse.
Middle drag pans the camera and the wheel changes distance.

`ExampleSolver` ports the pinned upstream native physics kernels through Engine
buffers, pipelines, barriers, and indirect dispatch. It retains membrane/bending,
tetrahedral elasticity, deterministic fixed-point scatter, VT/EE broadphase and
Planar-DAT, friction, rigid coupling, SDF contacts, plasticity, tearing, and rods.
No per-frame position readback is needed for simulation or rendering. Picking does
one synchronous position readback at the beginning of a pull gesture.

The native preset geometry, materials, hierarchies, and render cages are exported
as validated little-endian `TNEX` assets. The folding example uses the browser's
trained `18 -> 64 -> 64 -> 6` tanh policy instead of the native demo's scripted path.
Its gripper IDs are adapted to the cloth's negative-Z edge. Policy evaluation
matches independently exported JavaScript outputs; no training framework is needed.

The dense preset export doubles cloth edge intervals, increases soft solids to
9-cubed (trampoline) and 13-cubed (jelly), and uses 192 hair strands with 32 nodes
each. The stress scene has 37,249 physical vertices and 294,912 render triangles.
Cloth masses and hair mass/length are preserved as sampling increases; pinned
regions keep their physical width. The coupled rigid-body hammock uses a 105-by-105
physical grid (11,025 vertices and 21,632 triangles), with its mass and pin footprint
preserved. It uses two substeps and four learned iterations per substep. The visual
surface retains 2,772,225 vertices and 5,537,792 triangles through three additional
contact subdivisions. This reduces physical detail while preserving visual density.
Vertex-triangle self-contact retains the existing contact envelope without the extra
edge-edge pass. Analytic spheres use 64-by-32 tessellation,
capsules use 64 sides, and the torus obstacle uses a 96-cubed SDF with a denser mesh.

Cloth contact correction runs before committing each substep's positions and velocity.
Layered scenes also project cloth against the preceding layer after learned updates, using
ray-triangle contacts along the support normal to preserve separation near shared
obstacles without alternating corrections from folded face normals. Rigid-body projection
uses the body's final integrated pose. Floor support uses the box's actual oriented
extent in that pose, so an approximate bounding radius cannot hold it above the cloth.
Colored edge constraints bound stretch in layered cloth and the swinging-sphere curtain
without shared-vertex writes inside a dispatch. The curtain uses the same eight projection
sweeps per substep to prevent repeated sphere contacts from stretching its pinned edges.

Render refinement bounds smoothing displacement and projects generated vertices
against current analytic and rigid colliders. Analytic box scenes use one extra edge
subdivision. Coupled rigid scenes choose one to three ordered subdivisions from the
rest edge length and visual contact envelope. The optional `rigidSurfaceRadius` scene
record is measured in meters; the dense hammock sets it to 1 mm. The solver retains
its original 11 mm numerical envelope. Initial cage refinement removes that numerical
gap with a continuous distance mapping and slope, blended out away from the body.
Later subdivisions preserve the thin contact around corners. Generated edge vertices
receive a small extra clearance near rigid box edges so triangle chords do not cut
through sharp corners. Original cage samples retain their thin contact target.
Legacy assets without that record retain their existing surface behavior. Surface collider
uniforms have their own retired-frame slots, including when the simulation is paused or reset.

Non-tearing surfaces use indexed drawing so shared vertices can reuse vertex shading.
Tearing retains the triangle-pulling path and per-face visibility. All deformable mesh
examples request interpolated smooth normals. Cloth and soft solids without extra
contact subdivisions gather area-weighted normals on their physical surface and
interpolate them with the render mesh's existing binding weights. Meshes with contact
subdivisions gather normals on the first render mesh, then interpolate them through
each contact subdivision. Both paths share the position-refinement dispatches.
The dense hammock gathers normals at 43,681 base vertices instead of 2,772,225 final
vertices, while retaining smooth per-vertex lighting on the full visual mesh. Geometry,
simulation, and contact projection are unchanged. Tearing and unrefined meshes retain
full-resolution normals, and hair retains its camera-facing ribbon normals. Smoke uses
its separate volume renderer.
The three-argument `RecordSurface` overload selects full-resolution or interpolated
normals; the original two-argument overload retains full-resolution generation.

`SmokeSolver` ports the browser's RK2 semi-Lagrangian advection, plume emitter,
buoyancy, vorticity confinement, boundary masks, Poisson residual, learned pressure
updates, and velocity projection. It reuses the same FP32 neural V-cycle with the
published joint smoke checkpoint. Rendering uses a lit 2D density field or a
53-step volume march with three light-shadow samples at the 40-cubed grid.
The ray sample count follows the grid width. The Editor uses six pressure iterations
for 2D smoke and four for 3D smoke, within the upstream supported range. Grid-scaled
forces preserve world-space plume speed as cell density increases. The Editor applies
its shared HDR tone mapper.

Regenerate the examples, actor, actor goldens, smoke weights, and checksum manifest
from the pinned tinyNeDO checkout:

```sh
node Tools/Nedo/ExportExampleScenes.mjs /path/to/tinyNeDO Assets/Nedo/Examples
```

`Assets/Nedo/Examples/manifest.json` records the source revision and SHA-256 hashes.
The exporter is an offline development tool; neither Node nor the upstream checkout
is required to run the Editor. The imported physics GLSL and adapted smoke shaders
retain their upstream revision and Apache-2.0 attribution.

Validation includes 120 frames for every native preset, finite motion, exact reset,
animated hair roots and bounded segment stretch, supported rigid bodies, tearing
under pull and face restoration, actor gripper motion and episode restart, smoke
emission and reset, collider holding/throwing, and synchronous/recorded trajectory
agreement. Contact regressions check physical and rendered layer separation over
20 seconds and sample rigid contact at triangle vertices, edge midpoints, and centers
over 10 seconds. That regression also limits the visible rigid contact gap to 1.2 mm
and checks bounded cloth motion and contact below the box after settling. A separate
rigid-only floor regression drops aligned and rotated boxes, checking all eight corners
against the floor. A recorded-frame regression generates the render surface every frame
while checking bounded cloth stretch. The earlier validation passed all 937 CPU tests
and fifteen NeDO Vulkan tests locally.
The floor-support fix also passes its rigid-only regression and the coupled rigid-cloth
and recorded/synchronous regressions with synchronization validation enabled.
The normalization regression also checks strided reduction parts, an incomplete final
block, fixed vertices, zero gradients, and gradient scales from 1e-20 to 1e20.
The real-time configurations passed all 27 NeDO tests locally, including
19 Vulkan tests with synchronization validation enabled and no validation errors.
The coupled-contact regression also checks the physical budget, full visual density,
bounded edge stretch, and alternating full-resolution and interpolated smooth normals.
All thirteen mesh presets check finite unit normals through the same rendering path
used by the Editor, including solids with unused interior vertices. The coupled cloth
also checks normal variation across its bends. The final
600-step contact regression retains the 1.2 mm gap limit and 0.1 mm face-penetration
tolerance. A 720-frame curtain regression covers repeated sphere returns, bounds physical
edge lengths, preserves sphere clearance, and checks finite unit render normals.

The final coupled-hammock check sustained 60 FPS and 60 fixed simulation steps per
second in the Debug Editor on Apple M5/macOS/MoltenVK, at its default camera and
window size. Median frame intervals were about 16.6 ms, with p95 about 17–18 ms.
The interpolated smooth-normal path also retained 60 FPS in a closer inspection view.
These measurements retain the original visual mesh density, use the 105-by-105
physical cage, and use two substeps with four learned iterations each.

The three-layer sphere retains all 8,427 physical vertices and 33,075 render vertices
(64,896 triangles). It uses two substeps and three learned iterations per substep.
Its eight strain sweeps remain enabled. Ordered layer projection runs once, after the
last strain sweep, rather than four times per substep. Other presets retain their
existing layer-projection frequency. VT and EE self-contact remain enabled.

On the same Debug Editor setup, this raised the three-layer sphere from about 33 FPS
to 58–60 FPS, with median frame intervals near 16.7 ms in the 60 FPS windows. A
600-frame regression checks the original mesh counts, finite positions, sphere
clearance, bounded local edge stretch, and at least 6 mm of ordered layer separation
across rays above the sphere after settling. Lower iteration counts change the exact
wrinkle trajectories. The spinning sphere can eventually slide the cloth off in both
the original and optimized configurations.

Earlier contact-fix measurements recorded 57–59 FPS for ABD Box + Cloth and 26–27 FPS
for the 209-by-209 coupled hammock after neural scheduling optimizations. The
following historical comparison against commit `55585bed` used that denser physical
cage, two substeps, and six learned iterations per substep:

| Measurement | Before | After |
| --- | ---: | ---: |
| Sum of simulation GPU pass times at step 120 | 28.7 ms | 21.8 ms |
| Encoder, including global normalization | 4.7 ms | 1.8 ms |
| Neural update and pooling | 12.2 ms | 8.0 ms |
| Median complete Editor frame interval | 45 ms | 37 ms |

GPU timestamps measure individual dispatches; their sum excludes gaps between passes.
The complete frame includes surface refinement, drawing, UI, and presentation. These
measurements use the Debug Editor on Apple M5/macOS/MoltenVK. CPU worker threads were
not added because the measured hot stages execute on the GPU. Preview edges are
capped at 2048 pixels, or 1536 pixels for volume ray marching. These measurements
include presentation and Editor rendering;
they are not a hardware-independent frame-rate guarantee. Enable
`ELIXIR_NEDO_BENCHMARK=1` for logs and `ELIXIR_NEDO_EXAMPLE_SWEEP=1` to cycle through
the catalog after each measurement window.

## Remaining scope

Runtime mesh import from the asset browser, training, FP16/cooperative-matrix
acceleration, and full trajectory parity with upstream are outside this integration.
The mesh examples use six learned iterations, the browser demo's default budget,
except for the coupled hammock's four-iteration budget and the three-layer sphere's
three-iteration budget. The earlier dense-cloth
tab uses its existing bounded strain-projection settings. Broadphase pair buffers use the
native initial-capacity policy, bounded by the device storage-buffer limit.

Public out-of-line engine APIs use `ELIXIR_API`. The GLSL/HLSL kernels use baseline
FP32, ordinary integer atomics, and indirect dispatch on macOS Vulkan (MoltenVK) and
Windows Vulkan. No geometry-shader capability is required for tear visibility.
Windows DLL export/import and shader-build implications were reviewed; a native
Windows compile and link still require Windows CI.
