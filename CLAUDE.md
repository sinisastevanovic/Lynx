# LynxEngine

A hobby 3D game engine in C++23: Vulkan 1.3 through a thin layer of its own, EnTT, Jolt physics, Lua through sol2, an ImGui editor.
One developer. The engine was reviewed in November 2026 and is being refactored step by step, not rewritten.

Current state, open problems and the order of work: https://claude.ai/artifact/8UigvboHdEzfD3iVqeeeyy
Read its "Status" section before starting anything larger. Its "Target design" section describes where the
structure is heading, and "Toward the target design" the order of the steps.

Renderer work follows its own plan, Renderer V2: https://claude.ai/artifact/SShPW5mVGsxRJYgqVdASKj
It is the main line of work. Read its "Decisions" and "Status" sections before touching the renderer, and tick off
the steps of the stage in work as they land. Stages 1 to 3 are complete (stage 3 on 30 November 2026). The non-renderer steps of the review are paused meanwhile.

## Repositories

- `D:\LynxEngine` (this one): engine and editor. Work happens on the `development` branch.
- `D:\LynxSandboxGame`: the game used to exercise the engine. It builds the engine as a subdirectory.

## Layout

- `engine/src/Lynx/` engine library, built as `engine.dll`
  - `Engine.cpp` startup, main loop, play lifecycle
  - `Core/` `ContentPaths` (all file locations), `WorkerPool`, `DllLoader`
  - `Project/` the `.lxproj` project file
  - `Reflection/` field lists for components
  - `Scene/` scene, entities, components, serializer. Engine components are registered in `Scene/Components/CoreComponentRegistration.cpp`
  - `Asset/` asset registry and manager
  - `Renderer/` renderer and `Passes/`. `Renderer/Vulkan/` is the engine's own thin layer over Vulkan
  - `Physics/`, `Scripting/`, `UI/` (the in-game UI), `ImGui/` (editor widgets, `LXUI`)
- `engine/resources/` shaders, default textures, the default editor layout
- `engine/launch/` sources compiled into every game: module exports and the standalone `main`
- `editor/src/` the editor: `EditorLayer`, `Panels/`, `Inspectors/`
- `cmake/LynxGame.cmake` `lynx_add_game()`, which builds a game
- `samples/RenderBench/` the project the renderer is measured with: benchmark scenes, and one file per benchmark in `bench/`.
  Its code hands out asset IDs of its own, meshes from 7300000000000000000, materials from 7400000000000000000, and a terrain with its layers from 7600000000000000001:
  an asset file in that project must not use one of those. The files it writes itself, the forest terrain
  below, have handles from 7700000000000000001.
- `tools/` scripts for verifying changes

## Build and run

Day to day, build from the game project. Its solution contains the engine and the editor.

```
cd D:\LynxSandboxGame
cmake --preset default            # only after adding or removing files, or changing CMake
cmake --build --preset debug
build\bin\Debug\editor.exe        # run from the project folder, or pass the .lxproj path
build\bin\Debug\LynxSandboxGame.exe
```

- vcpkg provides the libraries. Its version is pinned by `builtin-baseline` in `vcpkg.json`. `VCPKG_ROOT` must be set.
- The log is written to `<project>\temp\engine.log`. The shader cache, the mesh cache and editor layout are in the same folder.
- Only Debug and Release exist. Release has not been tested recently.

## How things work

- **Paths.** Nothing depends on the working directory. Ask `ContentPaths` for a location, and use
  `AssetManager::GetEngineAsset` or `GetProjectAsset` for assets.
- **Components.** Register a component with a field list (`Reflection/Field.h`). Saving, loading, the inspector and
  Lua access come from it. The first argument of `fields.Add` is the key in saved files: never rename it without
  migrating the scenes. Only components with real custom logic keep hand-written save and load code.
- **Change notification.** Nothing scans the scene for changes. Position, rotation and scale of an entity, its
  mesh and its materials are private and written through setters on the component: `transform.SetTranslation(v)`,
  `SetRotation`, `SetScale`, `SetTransform`, `mesh.SetMesh(handle)`, `mesh.SetMaterial(index, handle)`.
  `entity.SetTranslation(v)` is short for the first. A write that tells nobody does not compile. The two components
  know the scene and the entity they belong to, which the scene sets when they are added. The scene keeps a list
  of written transforms and works out world matrices for those only (`UpdateGlobalTransforms`). The renderer
  listens for EnTT's `on_update<MeshComponent>`. Code that sets a field through the field system (loading, the
  generic inspector, Lua) calls `ComponentInfo::notifyChanged` afterwards, which is `registry.patch<T>(entity)`.
  A component with private members describes its own fields in a static `DescribeFields`.
- **Inspectors.** Component UI code belongs in the editor (`editor/src/Inspectors`), not in the engine.
- **Editor camera.** The camera a scene is looked at through while it is not played belongs to the
  editor (`editor/src/Camera/EditorCamera`), owned by the viewport panel. The engine knows only a view
  to draw from (`EditorView`, `Engine::SetEditorView`), which the panel hands over every frame. The
  camera is a place and two angles and reads no input: the panel fills an `EditorCameraInput` from
  ImGui, and the mouse's movement from `Input::GetMouseDelta`, because ImGui sees none while the mouse
  is hidden. It is steered as Unreal's viewport: the right mouse button looks around and, held, lets
  W, A, S, D, E and Q fly, with Shift faster and the wheel setting the speed. The wheel alone steps
  forwards or back by the same step anywhere, the middle button slides, Alt with the left button
  circles the point ahead, Alt with the right moves towards it, and F brings the selected entity into
  view. While a button steers, the mouse is hidden and locked (`HoldsMouse`), and while the camera
  flies the keys that pick a gizmo mean nothing. It circles no point of its own: the camera before it
  did, and its wheel slowed to a crawl near that point.
- **Play.** The engine starts in Edit state. `StartPlay` and `StopPlay` are the only way in and out. A copy of the
  scene is played, never the loaded asset itself.
- **Assets.** Reading a file may happen on any thread. Creating GPU resources happens on the main thread only.
  The asset registry may be asked from any thread and hands out copies, never references into itself:
  what `Get` returns is as things were at that moment, and null if the asset has gone since `Contains`.
  An asset's settings are replaced as a whole (`UpdateMetadata`), never changed in place.
  `AssetManager::ReloadAsset` is for the main thread. A texture is read, cooked and compressed anew on a worker
  thread and used as it was until that is done (`Asset::BeginReload`, `AssetReload::Read`, `FinishReload`,
  `AssetManager::IsReloading`): asked again meanwhile, it is read once more afterwards. Every other kind of
  asset still reloads at once, on the main thread, and can take the same road by overriding those two.
- **Shutdown order matters.** Scenes go before the script engine, assets before the renderer. See `Engine::Shutdown`.
- **Shaders.** Shaders are written in Slang (`.slang`) and compiled once into `temp\ShaderCache`. Mark entry points
  with `[shader("vertex")]`. Shared code lives in modules (`Scene`, `Textures`, `Mesh`, `Material`, `Atmosphere`, `StandardShading`, `FoliageShading`) that a
  shader imports. There is no GLSL any more.
- **Passes.** Every pass of a frame is a `VulkanPass` in the render graph (`Renderer/Graph`). A pass declares what it
  reads and draws into, and records draws. The graph does layouts, begins rendering and binds the shared set.
- **Compute.** A pass that sets `PassResources::Computes` draws nothing and dispatches compute shaders
  (`Vulkan/ComputePipeline`). It reaches its buffers through their addresses in push constants, like every shader.
  The graph binds the shared set for compute and, after the pass, makes later passes wait for what it wrote.
- **Shared bindings.** Passes bind nothing themselves. One descriptor set (`Vulkan/SharedBindings`) holds the scene
  constants and tables of all textures and samplers. A shader gets texture indices, buffer addresses and everything
  else through push constants (128 bytes at most). Slang pads push constants to a multiple of their largest member:
  the struct in C++ needs the same padding, and `SharedBindings::Supports` reports both sizes if they differ.
- **Lifetimes.** A frame is still on the GPU while the next ones are recorded. `GpuBuffer` and `GpuTexture` are
  released a few frames after they are given up, so nothing has to wait for the GPU. `TextureSlot` does the same
  for a texture's place in the texture table.
- **Layouts.** A `GpuTexture` remembers the layout it is in. `Transition` changes it. The render graph does that
  for everything a pass declares.
- **Materials.** All drawn materials are in one buffer on the GPU (`Renderer/MaterialTable`). An instance carries the
  index of its material and the shader reads the material from the table. A mesh pass sets its push constants once,
  and a draw passes only where its instances start (`firstInstance`, read in shaders as `SV_VulkanInstanceID`).
  Textures picked through the table need `NonUniformResourceIndex`.
- **Occlusion maps.** A material can keep, in the red channel of its metallic-roughness picture, how
  deep every place sits in the surface's own cracks and grooves: baked from the shape the surface was
  scanned or modelled with, far too fine for the depth buffer to show. `Material::Occlusion` says how
  strongly it counts, zero for a picture that holds no such thing, which nothing can tell from the
  picture. A glTF says so by naming the same picture as its occlusion picture (one of its own is not
  read, there is no place for a further picture), and the material's panel has the number.
  `shadedFragment` multiplies `LitSurface::openToSky` by it, so it dims the light of the sky like
  ambient occlusion does, and never the sun. Terrain layers do not read theirs yet.
  It is a number per material only because there is no material system: with one, a kind of material
  says what each channel of each of its pictures holds, and this, the alpha of a painted plant's
  picture and the roughness factors the tree converter works into a picture all go into it.
- **Material overrides.** A mesh comes with a material per submesh, made from its file. A mesh component can name
  material assets (`.lxmat`) that take their place for that entity (`MeshComponent::Materials`, one per submesh, an
  empty reference keeps the mesh's own). So many entities share one mesh and its geometry and still look different.
  The list is saved through the field system as an `AssetList` field.
- **Geometry.** The vertices and indices of all meshes are in one pair of buffers (`Vulkan/GeometryPool`). A submesh
  is a range in them (`MeshGeometry`). A pass binds the pool once and draws ranges. The buffers grow when they fill up.
- **Cooked meshes.** A model file is cooked once (`Asset/MeshCooking`): triangles and vertices are put into the order
  the GPU draws fastest, with meshoptimizer, and vertices are packed from 64 into 28 bytes (`Renderer/MeshVertex.h`).
  The result is kept in `temp\MeshCache` and used until the model file or its `.bin` changes. A change to cooking or
  to `PackedVertex` needs the version in `MeshCache.cpp` bumped. Texture coordinates stay exact on purpose.
- **Scene on the GPU.** Every submesh of every mesh in the scene is an instance in one buffer that stays on the GPU
  (`Renderer/GpuScene`). `SceneRenderer` keeps it in step with the scene and passes on only what changed: mesh
  entities that came, went or got another mesh or material (EnTT signals), entities that moved
  (`Scene::GetMovedEntities`), meshes that were reloaded. What it keeps per entity is a component of its own in the scene's registry (`MeshInstances`), which is
  never saved. A frame draws a list of places in the instance buffer, which culling writes.
  Where an instance is in the world is not part of it: transforms are 3 by 4 matrices in two buffers of their
  own (`InstanceTransform`, `MeshTransform` in `Mesh.slang`), one for this frame and one for the last, which
  change roles every frame. A moved instance costs one transform of 48 bytes a frame, and a shader builds
  the matrix with `meshModel`.
- **Motion.** Next to the colour, the scene passes write how far every pixel moved on screen since the last
  frame, in texture coordinates, where it is minus where it was (`RenderData::SceneMotion`, two half floats,
  `screenMotion` in `Scene.slang`). Meshes take it from last frame's transform and last frame's camera
  (`scene.previousViewProjection`), terrain and sky from the camera alone. A pass that writes it sets
  `PassResources::MotionTarget` and its pipeline `MotionFormat`. A pipeline that blends leaves the motion
  alone. The temporal pass and the view mode "Motion" read it. What stands still has a motion of exactly zero.
- **See-through mask.** What blends writes no motion, so its pixels carry the motion of what lies behind.
  It marks them instead: a further target (`RenderData::SceneReactive`, one byte a pixel, elsewhere called
  the reactive mask) that only pipelines that blend write, with the alpha of what they draw
  (`ReactiveFormat`, `PassResources::ReactiveTarget`). The forward pass's see-through draws and the particle
  pass write it and set `RenderData::WroteReactive`. The temporal pass lets a frame count for up to 0.9
  there. It is emptied and read only around a frame that drew into it. A new pass that blends into the
  scene should write it too. A fragment shader's outputs are numbered colour, motion, mask, entity IDs,
  each only if the pass has it.
- **Jitter.** While anti-aliasing over time is on, which is the default, or with `TemporalSettings::Jitters`
  (`Renderer::GetTemporalSettings`), the camera is
  shifted by a part of a pixel, differently in every frame, along the Halton sequence of bases 2 and 3, by a
  count of frames so that runs repeat. `scene.viewProjection` holds the shift, so everything drawn with it is
  shifted. `scene.unjitteredViewProjection` and `scene.previousViewProjection` do not, and motion is worked
  out with those two alone. `scene.jitter` is the shift in texture coordinates.
- **Pictures written by compute.** A compute shader writes a picture pixel by pixel through a table of its
  own, `writableTextures[index][pixel] = colour` in `Textures.slang`. The texture is made with the storage
  usage and added with `SharedBindings::AddWritableTexture` (a `TextureSlot` with `TextureTable::Writable`),
  and the pass names it with `PassResources::Write`, which brings it into the general layout. To be read
  afterwards it is in the table of textures as well. Each size of a texture with several is added on its
  own (`MipView`), and one dispatch can write them all. A texture made with `ReadAsGrey` is written through
  `MipView(0)`: a view that moves channels about cannot be written. A pass that reads what it wrote itself
  is split into passes, one per step, so that the graph does the waiting and the layouts.
- **Temporal pass.** `Passes/TemporalPass` (`Temporal.slang`) runs after everything of the scene is drawn and
  before exposure, bloom and the composite pass, which then work with its result (it points
  `RenderData::SceneColor` at its own picture). It is the renderer's anti-aliasing, see step 3.10 of
  Renderer V2 and `docs/High-Quality TAA Implementation Brief.md` for why it works as it does.
  With `TemporalSettings::Resolves` (on by default, "Temporal anti-aliasing" in the render settings panel,
  `TAA=0` in a benchmark; FXAA stands in while it is off): a pixel takes the motion of the nearest thing around it, reads the history there with
  the Catmull-Rom curve, pulls it into the box of the colours around the pixel (in YCoCg, rounded as Karis
  does, `BoxGamma` for variance clipping), and mixes it with the frame, weighted by brightness after exposure.
  The history's alpha counts the frames it is made of, and `HistoryTime` sets the least a frame counts.
  The history is dropped off screen and where the depths around the pixel now and around its place then
  have nothing in common: single depths cannot be compared, the jitter moves every edge. The pass keeps
  last frame's depth itself. Two things keep it sharp in motion. A frame counts for more where the history
  is read between pixels (`BetweenPixelsShare`), because that read blurs and the blur adds up. And colour
  textures are read where the pixel would be without the jitter (`SteadyTextures`, `steadyUv` in
  `Scene.slang`), so their patterns stand still: a new shader that reads a colour texture should do the
  same, and read what decides a cut-out with the jittered coordinates. Terrain reads its layers and
  heights that way too.
  Where the colours around a pixel differ much, in grass, leaves and needles, half of that extra
  share of the frame is taken back (`BusyCalm`, "Calm in grass and leaves" in the panel,
  `TaaBusyCalm` in a benchmark): a frame is one sample of something finer than a pixel there, and
  counting it for half showed as noise all over a meadow while the camera moved. It is a trade of
  noise against blur in those places, see the numbers at the setting. The noise of a moving picture
  is measured as what differs between two runs whose jitter is a frame apart (`JitterLength=8` and
  `9`, with `taa-score.ps1 -Still`), with `Exposure=<number>` fixed: against a picture of 64 samples
  the automatic exposure settles elsewhere, and that difference drowns the rest.
  What is drawn by chance per pixel, like the grain in a soft shadow's edge, adds `scene.noiseShift` to the
  pixel's place: it changes every frame while frames are put together, so the grain averages away, and is
  zero otherwise, so that the grain at least stands still (`VariesNoise`).
  A pixel that stands still, with the same surface behind it as before, gets a wider box and a longer
  history (`StillBoxScale`, `StillHistoryTime`), or what is thinner than a pixel flickers at rest. Both
  fade out over half a pixel of motion a frame.
  The view modes "TAA: ..." show the share of the frame, where the history was dropped and how far it was
  pulled in: the pass draws them into a picture that the composite pass shows in place of the scene
  (`RenderData::ShownInstead`). The grid and debug lines are drawn after it, without the jitter.
  With `TemporalSettings::Accumulates` it averages the frames of a view that stands still instead: with
  jitter, the picture with as many samples a pixel as the jitter is long, which the resolve is measured
  against. FXAA is off while either is on.
  `Renderer::ResetHistory` says that the next frame shows something else than the last (another scene, a
  camera that jumped): call it, or what is put together from several frames smears across the change.
- **Mesh draws.** Meshes that are not see-through are drawn from a buffer of draw commands, one per submesh with all
  its instances that are seen (`RenderData::MeshDraws`). A pass draws a whole range of them with one call
  (`DrawMeshes`). Depth and shadow use a pipeline without a fragment shader for opaque materials and a second one
  for cut-outs. See-through meshes are culled and sorted on the CPU and drawn one by one.
  The commands of a view are grouped by kind (`MeshDrawKind`: cut-outs or not, two-sided or not, foliage or
  not) and a pass walks through the groups. A further way of drawing is a further member of the kind.
- **Two-sided materials.** `Material::TwoSided`, read from glTF's `doubleSided`. The mesh passes set which side is
  left out while drawing (`SetCulling`, a dynamic state), so no pipeline exists twice for it. Blender exports every
  material as two-sided unless backface culling is ticked: on closed surfaces that costs 20 to 30 % of the frame.
- **Culling.** The GPU decides what is drawn (`Passes/CullPass`, `Cull.slang`). The CPU lays out one draw command
  per batch (the instances of one submesh in one material) and view, drawing nothing, each with a run of the list of drawn
  instances long enough for the whole batch. The compute shader tests the sphere of every instance against the
  camera and the sun, counts those seen into the command and writes their places into its run. A command may end
  up drawing nothing, and the order of instances within a batch differs from frame to frame. The CPU learns what
  was drawn four frames later, from a copy of the commands, and only for the counters.
  A scene with many instances is culled in three steps per phase (`CullStep`, all in one `CullPass`): the
  shader counts what every command draws, `CullRuns.slang` gives every command a run of the list as long
  as its count, and the shader runs again and writes. The list of drawn instances then holds every
  instance at most once per view, 40 bytes per submesh, where a run per command for its whole batch is
  longer by the number of levels and views. The steps cost 0.015 to 0.04 ms a frame, so they are taken
  only when the list would otherwise pass 32 MB (`LongestListWithoutCounting` in `GpuScene.cpp`): below
  that the CPU lays the runs out as before. A benchmark forces either way with `CullCounts=1` or `0`.
- **Levels of detail.** Cooking makes coarser levels of every submesh of 1,024 triangles or more, each about half
  the one before, with meshoptimizer (`BuildLods`). A level is a further run of indices over the same vertices
  (`MeshLod`, `Submesh::Lods`) and knows how far it is off the original. The cull shader picks, per instance, the
  coarsest level whose error stays under `LodSettings::ErrorPixels` on screen, so a batch has a draw command per
  level and view. Shadows are drawn one level coarser. `LodSettings::ForcedLevel` shows one level everywhere
  ("Show level" in the renderer settings panel).
- **Foliage levels.** Simplifying leaves and needles makes trees visibly barer, so foliage gets its levels another
  way (`BuildFoliageLods`, after Pixar's stochastic pruning). Foliage is a submesh with cut-outs made of at least
  256 separate pieces. The cooker stores those "leaves" in a random order, so a level is the first part of the
  index list and costs nothing, and gives every vertex the centre of its leaf (`LeafVertex`, 8 bytes, in a buffer
  per submesh that an instance carries the address of). A coarser level draws half the leaves, and the vertex
  shaders grow the rest about their centres so the crown covers the same area (`leafPosition` in `Mesh.slang`).
  The level of foliage is picked in sixteenths and a leaf shrinks away before it is dropped, so nothing pops.
  A piece more than four times the usual leaf size, like a twig's stem, is kept until the leaves have
  grown to its size, and thinned out like them from there on. A piece is not grown as a whole: every vertex
  knows the level from which it moves outwards, which is when the usual leaf has grown out to where the vertex
  already is. Grown about its middle, a piece longer than a leaf stuck out of the crown as a spike.
  `LodSettings::LeafPixels` says
  how large a leaf may be on screen, 16 pixels (8 until 30 November 2026: at 16 crowns look the same
  from afar, needles a little coarser close by, and Trees went from 11.1 to 4.6 ms a frame, Alderwood
  from 11.2 to 8.9. The noise of a moving picture is the same at either). An entry of the list of drawn instances holds the level in the lowest
  byte of its second number. A surface with cut-outs of few pieces, like a sail or the moss on a trunk, is no foliage and gets
  levels like a solid mesh, with its texture coordinates counted in what a level may change
  (`keepsTextureInPlace`), because its shape is in its texture. Until 28 November 2026 it kept its one
  level: the moss and stubs of a Megascans alder were 4,500 to 19,500 triangles at any distance,
  half of all the Alderwood drew (19.1 ms a frame with, 11.1 without), and Dense is 45 % faster for it.
- **Foliage shading.** Leaves and needles, the submeshes that have foliage levels, are lit by shaders of
  their own (`Foliage.slang`, `FoliageEditor.slang`, `MeshDrawKind::IsFoliage`, a second pipeline of the
  forward pass). What only foliage does is a module of its own, `FoliageShading.slang`: `foliageSurface`
  makes a `LitSurface` one of foliage, and `lightOn` in `StandardShading.slang` does the rest. Three things differ from a solid surface. Light passes through
  from behind (`sunThroughLeaf`, after Unreal's two-sided foliage: most where the leaf faces away from the
  sun, and much more where the eye looks towards the sun), in a colour taken from the leaf's own, under
  the same shadow as the front. What a leaf scatters is lit by a normal turned 60 % towards the way the
  crown faces at its place (`LitSurface::diffuseNormal`, `crownNormalShare`): lit by their own normals, the
  cards of a crown are a noise of bright and dark that flickers under the jitter. And the sky's light is
  dimmed towards the middle of the crown (`openInCrown`). The crown is the sphere around the submesh.
  Roughness is kept at 0.5 or more. They are shaders of their own because of what was measured: the same
  code as branches in the one shader made the forward pass of Sponza 16 % slower, although next to
  nothing there is foliage. So a kind of surface is a struct that hands `shadedFragment` what it
  does differently at two places, its colour and its lit surface (`ISurfaceKind`: `SolidKind` for
  every other mesh, `FoliageKind`), and `shadedFragment` is compiled anew for each: what one kind
  does costs the others not even a comparison and cannot move a digit of what they draw. A further
  kind of surface is a further such struct in a module of its own, not a branch in the shared one.
  This is not a material system: what differs between two materials of one kind is still only
  what the material table holds. It costs a forest 6 to 8 % of its forward pass. There is no setting per material
  yet: how much light passes through is the same for every leaf.
- **Wind.** Trees and bushes move in the wind, in the vertex shaders alone (`windOn` in `Mesh.slang`, step
  3.13 of Renderer V2): nothing is simulated, and nothing about the wind is stored with a mesh. The wind is
  `WindSettings` in `Scene/Wind.h`, itself the component "Wind": a direction, a speed in metres a second
  and how gusty it is. The first enabled one counts, a scene without one has a light breeze of 3 m/s, and
  it reaches the shaders in the scene constants (`scene.wind`, `scene.windTime`). The motion has three
  parts, after Crysis and Horizon Zero Dawn, each worked out from where a vertex is in the plant: the whole
  plant leans and swings, more the higher up and with its length kept, branches move up and down, more the
  farther out from the trunk, and a leaf rocks about its own centre (`LeafPlace::pivot`) and takes the
  first two from there, so it moves in one piece. Gusts are waves that travel with the wind, read once
  per plant where it stands. Which mesh is a plant is a guess (`SwayOf` in `GpuScene.cpp`): one whose
  foliage makes up most of it, standing on its origin. Its instances carry its height and reach
  (`GpuInstance::SwayHeight`, `SwayReach`), zero for everything else, which then takes the early way out.
  The depth, shadow and forward passes all go through `meshPosition` or `meshWorld`, so a new shader that
  draws meshes does too, and the forward pass works the place out a second time at last frame's time
  (`scene.windTime.y`) for the motion. The time is the sum of the scene's frame times
  (`SceneRenderer`), so the wind stands still with a game that does, and a benchmark shows the same
  wind in every run. Beyond 220 units from the camera nothing moves, and leaves stop to rock beyond 60.
  Culling lets the sphere of a plant reach farther by what this wind can move it (`swayMargin`), for
  whether it is seen only: counted into its size, it drew everything in a finer level, 57 % slower.
  The shadow pass keeps its one multiplication for what stands still, or the last digits of every
  shadow's depth change. In still air it costs nothing. In a breeze the Forest is 1.7 % slower and
  Trees, 49 million triangles close up, 8 %, most of it the second place for the motion. A benchmark
  takes `Wind=<metres a second>`.
- **Painted wind.** A model can say itself how its vertices move in the wind, in place of the guess
  from where they are: a glTF attribute named `_WIND`, four numbers from 0 to 1 a vertex
  (`WindVertex` in `StaticMesh.h`, four bytes, in a buffer per submesh that an instance carries the
  address of, like the leaves': `Submesh::WindData`, `GpuInstance::WindData`). The first says how far
  a vertex goes along as the whole plant leans, the second how loosely it hangs: that one takes the
  place of the guess for the branches' motion and scales how far a leaf rocks. The third is not read.
  The fourth is how much light reaches the vertex inside the crown, and it lifts the colour of the
  leaves at the crown's rim (`paintedCrownLight`, `outerLeafLift` in `FoliageShading.slang`, after
  the "light influence" of Megascans' material: a leaf there is up to four times as light, which
  is most of what makes such a tree look rich, and shows in the unlit view too). Such a plant also
  keeps how much light passes through it in the alpha of its "arm" picture: a leaf lets light
  through, the twig on the same picture does not, and that tells the two apart for the lift. Only
  for painted plants: what that alpha holds in any other model nobody knows, and Sponza's plants
  hold something there. A painted plant is also taken to have leaves of real geometry: from close
  by (`leafCloseUp` in `FoliageShading.slang`, by what a pixel covers of the leaf, all of it under 2 mm and none of it over
  2 cm) a leaf is lit nearly as it faces (`crownNormalShareCloseUp`) and is as smooth as its
  picture says, where foliage is otherwise never smoother than 0.5. The converter works the
  roughness factors of the tree's material in Unreal into the picture, 0.3 for leaves and 0.9 for
  twigs. Dimming what a leaf mirrors of the sky inside the crown was tried and taken out: it did
  little, and the branch for it changed the last digits of every surface in Sponza. Such a mesh is a plant
  without any guessing (`SwayOf`). `leafPlace` reads the two numbers into `LeafPlace::painted`,
  negative for a plant without, and `windOn` is otherwise the same. These are the vertex colours of
  a tree made for Unreal Engine, whose "simple wind" reads red and green in the same two roles.
  Unreal's "advanced wind", every branch turned about where it is attached (pivot painter), is not
  done: the second texture coordinates that name a vertex's branch are kept in the file for it.
- **Megascans trees.** `tools/convert-megascans-tree.py`, run by Blender without its window, turns the
  trees of a pack exported from Unreal Engine (a folder of FBX files and their folder of textures, or one
  FBX) into glTFs the engine loads. The trees of a pack share a few materials, so the textures are
  converted once, under the pack's name (`--name black_alder`), and every tree's glTF names those. Per tree:
  the finest real level of the FBX (LOD1: LOD0 is the stand-in next to the Nanite mesh), in metres
  with Y up, the vertex colours as `_WIND`, and the 8K textures made smaller and repacked, the
  opacity into the colour's alpha, the normal map's green turned around, roughness into green of an
  "arm" picture, the bark's occlusion into its red and, for leaves, what passes through them into its alpha. The moss and stubs that sit on the bark are darkened to the trunk's brightness (`decoration_colour`, `--decoration-brightness`): their albedo is twice as light as the trunk's, and they stood out as pale patches. Darkening the bark itself as Unreal's material does (`MF_BarkDetailer`) was tried and taken back: it only moved the bark away from them again. Unreal also dithers bark away where trunk and branches overlap, by the vertex colours' alpha, and the edges of what sits on the bark: that is not done, so those seams show. Megascans packs opacity, roughness, translucency for leaves and occlusion, roughness,
  displacement for bark. The Alder benchmark (`Alders=<count>`) draws a stand of one black alder,
  203,000 triangles and 16 units tall. The Alderwood benchmark is the Meadow's walk through a wood of
  all 22 trees of the pack (`TerrainAlders=1`, which any benchmark with a scattered terrain takes): the
  grown ones share their places 7 units apart and take all of them, so the canopy is closed, a few
  young ones stand between as undergrowth, and saplings and seedlings only within 60 units of the
  viewer. Its terrain has a fourth ground layer, meadows a few hundred units across, which the trees
  keep off by their rules' layer shares and where most of the grass grows. 62,600 trees and 19.4 ms a
  frame when first measured, with grass: nothing about it is tuned yet (step 3.15). The files are in
  no repository and on no server: whoever draws them has to own the pack and convert it into
  `samples/RenderBench/assets/Models/black_alder` (160 MB).
- **Scattered instances.** Trees, rocks and the like that fill a landscape are not entities (step 3.12 of
  Renderer V2). One is a `ScatterInstance` of 16 bytes (`Scene/Scatter.h`): where it stands, its turn about
  the upward axis, its size and its kind, which is a mesh. It always stands upright. An entity with a
  mesh costs 160 bytes per submesh on the GPU. A `ScatterComponent` in a scene's registry holds a list of
  them with their kinds. It is not a saved component: whoever scatters makes it anew, and replaces it as a
  whole. `SceneRenderer` hands it to `GpuScene::AddScatter`. There they are a second source of instances
  for the same batches: what the scattered instances of a submesh share, its geometry and material, is one
  instance with a place of its own that is never drawn itself, and culling (`cullScattered` in
  `Cull.slang`, the threads after those of the places) counts them into the same draw commands. An entry
  of the list of drawn instances is two numbers and says which source it is from, and `Mesh.slang` gives
  the vertex shaders the instance and its matrix either way (`drawnEntry`, `meshInstance`, `meshModel`,
  `previousMeshModel`). So no pass and no draw call knows the difference. A new shader that draws meshes
  goes through those functions. `scene.scatterInstances` is their address. See-through submeshes are not
  drawn, and a scattered instance cannot be picked.
  A `ScatterComponent` holds its instances in patches, each under a number (`Patches`): a patch is never
  changed, only put in, taken out or replaced, and the registry is told (`registry.patch`). `SceneRenderer`
  hands every new patch to `GpuScene::AddScatter` as a set of its own and takes back those that went. A
  set gets a stretch of the instance buffer to itself, so one that comes or goes leaves the others where
  they are, with what the GPU knows about them. A kind is a mesh and how far it is drawn
  (`ScatteredKind::FarthestDistance`, zero for however far): culling leaves out what is farther, from
  every view.
  They are sorted into square cells of ground, 64 units a side (`ScatterCellSize`). Every frame the CPU
  leaves out the cells that neither the camera nor a cascade can see, and hands culling the rest in
  pieces of 64 instances, each with the views that see its cell (`ScatterChunk`): culling tests those
  alone, and the list of drawn instances has room for them and no more. In the forest of the benchmark
  that is a third of the trees. They take part in both phases of occlusion: tested late only, the forest
  draws 6 % more and is 1.2 % slower.
  A benchmark with `Scatter=1` draws the trees of Trees this way, and `ScatterLike=1` gives the entities
  the turns and sizes a scattered instance can hold, to compare the two.
- **Scatter rules.** What grows on a terrain is said by rules of the terrain asset (`ScatterRule` in
  `Asset/TerrainScatter.h`, `Terrain::SetScatterRules`), saved in its `.lxterrain`. Nothing is placed by
  hand and nothing placed is saved. A rule is a mesh and where it stands: a spacing, a density, sizes, the
  steepest slope, a range of heights, and how well it grows on each ground layer. `ScatterOverTile`
  (`Scene/TerrainScatterer`) turns rules into instances, after Horizon Zero Dawn's placement (van Muijden,
  GDC 2017): one point in every square of a grid as wide as the spacing, anchored at the terrain's first
  corner, each with a threshold, and a point becomes an instance where the rule's density there is above
  it. Rules with the same spacing share the points and lie on top of each other, the upper ones first, so
  that two things never stand on one place. The same rules give the same forest every time.
  `TerrainScatterer`, a member of the scene, looks at the scene's terrains every frame, in the editor as
  while playing, and scatters a terrain anew when it, its rules (`GetScatterVersion`) or its entity's
  position change: tile by tile on a thread of its own, from copies (`Terrain::CopyTile`), into the
  `ScatterComponent` of the terrain's entity. What was there stays until the new is complete.
  `Scene::IsScattering` says that it is not, and a benchmark waits for it. The terrain's panel in the
  editor has the list of rules. A benchmark with `TerrainScatter=1` scatters trees over its terrain:
  61,000 over 4 km² in 43 ms.
- **Scattered near the viewer.** A rule with a distance (`ScatterRule::FarthestDistance`, "Farthest
  Distance" in the terrain's panel) stands only on the ground around the viewer, for what there is too
  much of to hold for a whole terrain: flowers, stones, bushes. `TerrainScatterer` cuts the terrain into
  squares of about 32 units, makes those within the distance plus one square (`ScatterOverArea`, on its
  thread), each a patch of the component, and drops those more than two squares beyond. So a square is
  there before it is seen. The viewer is the editor's camera, or the game's main one. Rules with and
  without a distance do not share their places with each other. Grass was tried this way first, as
  clumps of meshes: 100 clumps a m² cost 9.6 ms
  and still showed the ground, which is why grass is blades now.
- **Grass.** Step 3.14 of Renderer V2. Grass is single blades that no one stores: the GPU makes those
  around the camera anew in every frame and draws them, after "Procedural Grass in Ghost of Tsushima"
  (Wohllaib, GDC 2021). It is part of the terrain asset (`TerrainGrass` in `Asset/TerrainGrass.h`,
  `Terrain::SetGrass`, saved in the `.lxterrain`, "Grass" in the terrain's panel, where a change shows at
  once): blades a square unit, the usual height and width, how far it is drawn, the steepest slope, the
  colours at foot and tip, and how well it grows on each ground layer.
  `Renderer/GrassRenderer`, a member of `TerrainRenderer`, cuts the ground into cells of about 8 units
  and picks, on the CPU, those near the camera that are in view. The blades of a cell are numbered so
  that any first part of them is spread evenly over it (the R2 sequence), and blade number n is the
  same blade every time. A blade is never drawn thinner than a pixel: it is widened, and as many fewer
  are drawn, the first ones, so the ground is as covered far away as close by and the count falls
  with the distance. `GrassGrow.slang` (pass "GrassGrow", compute, 64 blades a group) makes each blade
  from its number: where it stands, the terrain's height, layers and slope there (`Ground.slang`, which
  `Terrain.slang` shares), its tuft, which gives the blades of a patch of ground a height, a colour and
  a lean in common, and the view. Those that are seen go into one list, the near ones from the front
  and the far ones from the back, counted into two draw commands. `GrassBlades.slang` draws them with
  two indirect draws: a blade is a strip along a Bézier curve with no vertex data, 15 vertices near
  and 7 far, turned towards the eye where it is seen edge-on. "GrassDepth" draws the depth after
  culling and ambient occlusion have used the depth of what is solid, "Grass" the colour where the
  depth is equal, so no blade is lit that is hidden. A blade is lit through `lightOn` like foliage:
  light passes through, its normal is turned towards the ground's, its shadow is looked up as the
  ground's, and the blades shade each other through the contact shadows below. Those see only the blades in front, so a blade is also a little darker towards its foot, more under a low sun (`amongBlades`), and deeper in a frame without contact shadows. The wind leans it in the gusts that move the trees
  (`tipDirection`). The terrain shader draws ground that grass grows on in the grass's colour, dark
  close by and like a meadow from afar, with the lights and darks of its own texture kept, so that the ground does not show between blades and no line
  shows where they end. Grass is in no shadow map, is not in the wireframe view, and a view without
  perspective does not thin it. A frame makes at most 4 million blades.
  The Meadow benchmark walks through the forest at eye height (`CameraAboveGround=<units>` keeps a
  benchmark's camera that high over the terrain): `GrassBlades=<blades a square unit>`,
  `GrassDistance=<units>`. Measured there against 10.0 ms without grass, drawn to 80 units: 600 blades a m² (1.3 million made a frame) cost 2.2 ms, of which the depth is 0.9, the colour 1.2 and making them 0.07, and 1,200 cost 4.3 ms. Crowd, Features, Sponza and Terrain draw the same pictures as before it, and the terrain pass is 3 % slower (0.006 ms) for the grass it asks about. Still missing: a shadow of grass in the shadow maps, for what the screen does not show, a blade that slides from the finer strip into the coarser, more than one kind of grass a terrain, and blades that give way to what walks through them.
- **View modes.** A view of a scene can show one thing about the picture instead of the picture (`ViewMode` in
  `Renderer/ViewMode.h`: wireframe, unlit, lighting only, normals, level of detail, shadow cascades, motion, three of the TAA, ambient occlusion) and draw cut-outs whole
  (`ViewSettings::ShowCutOuts`). The settings belong to the view and travel with it (`ExtractedScene::Viewing`),
  so two views can show a scene differently. `SceneRenderer::GetViewSettings` holds those of the main view, the
  viewport panel has the dropdown, and a benchmark takes `ViewMode=<number>` and `ShowCutOuts=0`
  (and `SunElevation=<degrees>` for a low sun). The forward
  shader does the modes, but the motion, which the composite pass shows from the motion picture, and those a pass
  draws into a picture of its own to show in place of the scene (`RenderData::ShownInstead`). Modes with raw colours skip bloom and tone mapping (`ShowsRawColours`). A new mode is a
  new enum value, its name, and a branch in `StandardShading.slang`.
- **Shadows.** The sun's shadow is in four maps of 2048 texels, the cascades (`Renderer/ShadowCascades`), each
  for a stretch of what the camera sees. `FitShadowCascades` fits each to the sphere around its stretch and moves
  it in whole texels, so shadows do not crawl. One `ShadowPass` per cascade ("Shadow0" to "Shadow3"). A shader
  takes a place's shadow from the first cascade whose map it lies in and mixes it with the next near the map's
  edge (`sunVisibility` in `StandardShading.slang`). Culling leaves an instance out of a cascade if the cascade
  before shows all of its shadow, or if it is smaller than `ShadowSettings::SmallestCasterInTexels` of the map,
  and draws it no finer than the map can show. Without those three, shadows cost 10 to 80 % of a frame.
  The scene constants hold what shaders need of the cascades. `ShadowSettings::Distance` is how far shadows reach.
- **Contact shadows.** The sun's shadows that are too fine for its shadow maps are found on screen
  (`Passes/SunContactPass`, `SunContact.slang`, pass "SunContact", after Unreal's contact shadows): for
  every pixel a ray is walked 0.4 units towards the sun through the finished depth buffer, in 16 steps
  that lie differently per pixel and frame, and something a little nearer than the ray there is taken
  to stand in the sun's way, as thick as two steps are deep. The result is `RenderData::SunContact`,
  one byte a pixel, null in a frame without, and reaches a shader like ambient occlusion does: a pass
  that lights surfaces hands over its place in the texture table, the shader fills
  `LitSurface::openToSun` with `openToSunAt(texture, pixel)`, and `lightOn` multiplies the sun's
  shadow by it. It is the shadow of grass, whose blades are thinner than a texel of a shadow map. It
  knows only what is on screen. `SunContactSettings` (`Renderer::GetSunContactSettings`): it
  runs in frames that draw grass, and with `Everywhere` in all. That is off: tried on 27 November
  2026, it cost 0.05 to 0.06 ms at 1080p, 8 % of Sponza's frame, and changed under 1 % of Sponza's
  pixels, under arches and at the feet and heads of columns, which could not be seen. "Contact
  Shadows" in the render settings panel. A benchmark takes `ContactShadows=0`,
  `ContactShadowsEverywhere=1`, `ContactShadowSteps`, `ContactShadowReach`. What is
  nearer than the ray by less than the depth changes from one pixel to the next counts as the
  pixel's own surface, or everything the sun grazes is grainy. `lightOn` multiplies only where the
  factor is under one: a multiplication by one changed how the lit shaders round, in every scene.
  What is see-through takes itself as open.
  What the ray finds is all or nothing for a pixel, and over blades thinner than a pixel, which lie
  elsewhere in every frame's jitter, that flickers: a quarter of all that flickered in the Alderwood
  at rest. So a second step ("SunContactSmooth", `SunContactSmooth.slang`, `SunContactSettings::Smooths`,
  "Smoothed" in the panel, `ContactShadowSmooth=0` in a benchmark) mixes every pixel with the eight
  around it that are within 2 % as far from the camera. It takes out 70 % of that flicker for 0.02 ms
  at 1080p, and the shadows among the blades are softer for it: 5 to 7 % less fine detail in the
  picture. The two steps share their pictures as the steps of ambient occlusion do.
- **Fitted cascades.** The cascades are shared out over the stretch of the view that holds something, not over
  everything up to the shadow distance (`ShadowSettings::FitsToView`). `Passes/DepthRangePass` finds the nearest
  and farthest depth of the finished depth buffer with a compute shader, and the CPU reads them three frames later
  (`RenderData::SeenDepthRange`, a `ViewDepthRange`, for anything that wants to know). `ShadowFit` turns that into
  the stretch to fit to: its ends move in steps of a quarter doubling and only give way after two steps, because a
  cascade that changes size shows every shadow edge differently. All cascades but the last share the stretch out
  by ratio. The last always reaches from the camera to the shadow distance, so what comes into view before the
  measurement catches up still has a shadow. Finer near cascades draw more: small scenes pay up to 0.2 ms for it.
- **Soft shadows.** The edge of a shadow is sharp at its caster and widens with the distance from it, by
  the size of the sun, `DirectionalLightComponent::AngularSize` (`cascadeVisibility` in `StandardShading.slang`, percentage-closer soft shadows).
  Eight reads of four depths each find how far away the caster is, sixteen comparisons over a disc of that width
  give the shadow. The disc is turned by a different angle per pixel, which shows as fine grain without TAA.
  With TAA the angle is new in every frame and the grain averages away, see the temporal pass.
  Every point is compared with the depth the surface has there, worked out from its normal without the normal
  map, or a wide disc would put a slanted surface into its own shadow. The width is kept between 1.5 and 12
  texels, so far cascades are softer than the sun makes them.
- **Sky.** The sky is worked out from the air and the sun (`Renderer/Atmosphere.h`, `Atmosphere.slang`, after
  Hillaire 2020), nothing is painted. The air is `AtmosphereSettings` in `Scene/Atmosphere.h`, which is itself
  the component "SkyAtmosphere": the first enabled one in a scene counts, a scene without one has the Earth's,
  and it reaches the renderer with the extracted scene. Three small tables, which the renderer owns and `Passes/AtmospherePass`
  fills: transmittance and multiple scattering once per `AtmosphereSettings`, the view of the sky from the camera
  every frame. `Passes/SkyPass` draws the sky, the sun's disc and the planet's bare ground where the depth buffer
  is empty, after the depth passes and before the forward pass. A view mode with raw colours has no sky.
  The sun's light on surfaces goes through the same air (`sunlightOnGround`), so a low sun is dim and red by
  itself. The shader works in kilometres with the camera above the planet's middle. Height zero of the scene is
  the planet's ground. The atmosphere is part of the scene constants.
- **Light from the sky.** `Passes/SkyLightPass` looks at the sky in 512 directions, in one group of compute
  threads, and writes nine numbers per colour (spherical harmonics) into a buffer the scene constants point to.
  `skyIrradiance(normal)` in `Atmosphere.slang` gives the light for a way of facing, which replaced the constant
  3 %. `Passes/SkyReflectionPass` draws what shiny surfaces mirror of the sky: a cube of 64 texels an edge in
  six sizes, each blurred for a rougher surface. `skyReflection(direction, roughness)` reads it, and `mirroredShare` in `StandardShading.slang`
  is the fitted curve for how much of it a surface mirrors. Both passes run only when the sun, the air or the
  camera's height (in steps of a quarter doubling) changed (`Passes/SkyInputs.h`). Only ambient occlusion
  keeps either light out of anywhere, and only out of corners: under a roof they are as bright as in the open.
- **Ambient occlusion.** How much of the sky's light reaches every pixel past what stands around it, worked
  out from the depth buffer alone, after the depth passes and before anything is lit (GTAO, as Intel's XeGTAO
  does it). Three compute passes, all `Passes/AmbientOcclusionPass` with a step each, which share their
  pictures: "OcclusionDepth" turns the depth into distances in five sizes with one dispatch, "Occlusion"
  looks for the horizon along a few lines through every pixel, "OcclusionDenoise0" to "2" mix each pixel
  with its neighbours on the same surface, as many rounds as `SmoothingRounds` says, one by default.
  The last round also mixes the result with that of the frames before (`HistoryTime`, 0.05 s, zero for
  none): in motion the temporal pass trusts its own history too little to average the grain away. The
  history is fetched from where the camera's move puts a pixel's surface, because the scene's motion is
  not drawn yet, read with the Catmull-Rom curve, dropped where the distance kept with it says it is another
  surface, and counted for less near the picture's edge, where occlusion is only a guess. The lines differ per pixel and frame (`RenderData::NoiseFrame`) and the
  temporal pass averages them. The result is `RenderData::SceneOcclusion`, one byte a pixel, null in a
  frame without. A pass that lights surfaces hands its place in the texture table to its shader, which
  fills `LitSurface::openToSky` with `openToSkyAt(texture, pixel)`: `lightOn` dims what comes from the
  sky by it, the mirrored part more for smooth surfaces, and never the sun. What is see-through is not in
  the depth buffer and takes itself as open. It knows only what is on screen and within
  `AmbientOcclusionSettings::Radius`, half a unit: it darkens creases and the ground under things, not a
  hall under its roof. `Renderer::GetAmbientOcclusionSettings`, "Ambient Occlusion" in the render settings
  panel, the view mode "Ambient occlusion", and `AO=0`, `AoQuality=<0 to 3>`, `AoRadius`, `AoSmooth=<rounds, 0 to 3>`, `AoHistoryTime=<seconds>` in
  a benchmark. At 1080p it costs 0.13 to 0.17 ms a frame at Medium, the default, and 33 MB. Without a
  history it costs 0.03 ms and 31 MB less: the result is then one picture of a byte a pixel.
- **Occlusion.** The camera's view is culled in two phases (`CullPhase`), so what is hidden behind other things is
  not drawn. Early: what was seen in the last frame, kept as a flag per instance on the GPU. Its depth becomes the
  depth pyramid (`Passes/DepthPyramidPass`): the depth in ever smaller sizes, each pixel the farthest of those it
  stands for. Late: every instance is tested against the pyramid, and what is not hidden and was not drawn early
  is drawn. So the depth pass runs twice ("Depth", "DepthLate") and a batch has two camera commands, which the
  forward pass draws as one range. Nothing visible is ever left out. An orthographic camera skips the test.
- **Uploads.** Data for buffers and pixels for textures go through the `UploadQueue`, which copies them to the GPU
  with the next frame. Nothing is submitted on its own.
- **Memory.** Textures come from a pool of their own (`GraphicsContext::TexturePool`), apart from buffers. Sharing
  blocks cost 7 to 10 % of GPU time in the mesh passes when measured.
- **Y axis.** The engine's matrices have +Y up, as GLM makes them. Vulkan has +Y down. Shaders get matrices that
  are turned around for that (`RenderData::ClipViewProjection`), and nothing else in a shader turns Y around.
- **Depth.** The scene's depth is reversed: 1 at the near plane, towards 0 at infinity, compared with "greater"
  and cleared to 0. Drawing has no far plane, the camera's own is only used for culling. The shadow map
  keeps the usual depth (0 near, "less").
- **Terrain.** A terrain is a square of 16-bit heights (`Asset/Terrain`), made in code or loaded from a file, put
  into a scene by a `TerrainComponent`, whose entity's position is the terrain's first corner. It is drawn as
  patches (continuous distance-dependent level of detail, Strugar 2010): `Renderer/TerrainRenderer` walks a tree
  of square patches on the CPU every frame and picks small ones near the camera and large ones far away, a few
  dozen in all. Ground is drawn however far away it is: the camera's far plane leaves no patch out (`Frustum::WithoutFarPlane`). Every patch is the same grid of 32 by 32 quads with no vertex data: `Terrain.slang` works a
  vertex's place out from its index, reads its height from the height map, and slides it towards the next
  coarser grid near the end of its level's distance, so levels meet without gaps or jumps. A patch that is
  only partly near enough for the finer level is drawn as quarters. `Passes/TerrainPass` draws the depth with
  the early depth pass, so ground hides things in the late culling, and the colour before the forward pass.
  The resolution has to be 32 times a power of two, plus one. Terrain casts shadows: the patches are picked
  once more per cascade, with the sun's view but as fine as the camera's distance asks for, so the shadow has
  the shape of the ground that is seen, and "TerrainShadow0" to "3" draw them after the meshes' shadow passes.
  Filling four maps with ground costs about 0.1 ms. What the ground looks like is up to four layers
  (`TerrainLayer`: a material asset and how many units one repeat of its textures covers) and a picture of
  weights, four bytes per place, that says how much of each shows where (`Terrain::SetLayers`). The layers'
  materials are entries of the material table, and the shader mixes colour, normal map, metalness and roughness
  by the weights, reading the textures by the place in the world. A layer is read at two sizes, as it is
  and eight times larger, and the larger one takes over as a repeat of the smaller shrinks below 256 pixels on
  screen, or a repeating texture shows as a pattern and then as one flat colour. Slow noise also makes the
  ground a little lighter and darker in patches of tens of units. A terrain without layers is drawn in two plain
  colours by slope. Inside, a terrain is cut into square tiles of 512 quads, each with its own pictures of
  heights and weights, for loading a landscape piece by piece later (stage 6). To whoever uses it, it is one
  asset with one list of layers, and all its tiles are loaded. The renderer treats every tile as a square of
  ground of its own. A tile's pictures hold one row of its neighbours' around them, so the light and the layers
  come out the same on both sides of an edge. A terrain's file is `.lxterrain`
  (`Asset/Serialization/TerrainSerializer`): a small text file with the size, the lowest and highest height, the
  tiling and the layers, and a folder `<name>.tiles` next to it with raw files per tile (`.r16` heights, `.rgba`
  weights). `Terrain::Save` writes one, the asset manager loads them, and a benchmark with `TerrainThroughFile=1`
  draws its terrain from a saved file. `TerrainSerializer::ReadHeights` reads a heightmap from a terrain tool
  (raw `.r16`, or a 16-bit PNG) for making a terrain.
  In the editor, "Create Terrain..." in the asset browser makes one from a heightmap, and the terrain's
  properties panel sets its layers and reads a picture of weights (`Terrain::SetLayers`, with or without new weights).
  The asset browser hides `.tiles` folders. Sculpting and painting in the editor do not exist yet.
- **Terrain physics.** A `TerrainColliderComponent` ("TerrainCollider") next to the terrain makes its ground solid, without a
  rigid body. `PhysicsSystem::UpdateTerrainColliders` makes one static Jolt height field per tile from the heights
  the tile is drawn from, and makes them again when the terrain is reloaded or its entity moved. The bodies are
  kept in the system, not in the component. A quad is split from its first corner to the one opposite in all
  three places: Jolt's height field, the patch grid of `TerrainRenderer`, and `Terrain::GetHeightAtPlace`, which
  gives the ground's height anywhere. "Show colliders" draws the triangles around the camera. A benchmark with
  `TerrainBalls=<count>` drops balls onto the terrain and shoots rays at it, and writes what it found to the log.
  Bodies made after a scene started exist from the next physics step on, and physics stands still while a
  benchmark warms up. The ground is a surface without thickness: a small body that moves farther in a step
  than it is thick is past it between two steps and falls for good, which a solid floor never showed. So a
  rigid body is swept along its way unless it says otherwise (`RigidBodyComponent::MotionQuality`,
  continuous by default since 30 November 2026). The sandbox game's `Scenes/TerrainWalk.lxscene`
  (`LynxSandboxGame.exe TerrainWalk.lxproj`) is its player and a bottle on a terrain, to walk on by hand.
- **Lit surfaces.** Everything that is lit calls `lightOn(surface, pixel)` in `StandardShading.slang` with a
  `LitSurface` (position, normals, colour, metalness, roughness): the sun, its shadow, the sky. The view modes
  are `shownInPlaceOfLight` and `inLightAlone` next to it. A new kind of surface, like terrain, fills in a
  `LitSurface` and gets the same light and every view mode.
- **Exposure.** How bright the picture is made is one number the light of the scene is multiplied by.
  `Passes/ExposurePass` (`Exposure.slang`) counts how bright the scene's picture is into a histogram, one pixel
  in eight each way, and moves the exposure towards the one that shows the middle 80 % of it as a middle grey,
  faster towards darker than towards brighter. The exposure never leaves the GPU: it lives in a small buffer the
  scene constants point to (`scene.exposure`), and bloom and the composite pass multiply by it, so bloom comes
  after exposure. The settings are `ExposureSettings` in `Scene/Exposure.h`, itself the component "Exposure":
  automatic or fixed, compensation in stops, limits and speeds. A benchmark's frames have a fixed length, so its
  exposure is the same in every run. Views with raw colours have none. The picture goes to the screen through
  the sRGB curve (`forScreen` in `Composite.slang`, undone by `shownAsItIs` for the view modes).
- **Tone curve.** How the light of the picture is squeezed into what a screen shows is a look, and a
  setting (`ToneCurve` in `Renderer/ToneCurve.h`, `Renderer::SetToneCurve`, "Tone Curve" in the render
  settings panel, `ToneCurve=<number>` in a benchmark), not saved with anything yet. Four, all in
  `Composite.slang`: the fitted ACES curve with the factor of 0.6 it was fitted for, which every
  picture before 29 November 2026 was made with (`ToneCurve=0` draws those again), the film curve of Unreal
  Engine with its default settings (written from its maths, without its blue correction and its
  widening of colours, which belong to its colour grading), and AgX as Blender has it (the numbers
  from three.js, after Filament), plain and with the look "Punchy" on top (Filament's numbers), which
  gives back the contrast and colour the plain one lacks. At 1080p the film curve costs 0.019 ms more
  than the fit and AgX 0.008 ms, with or without the look. The punchy one is exposed
  half a stop brighter than the plain one, or its power leaves the shade too dark. The punchy one is the
  default (`DefaultToneCurve`), picked by Sinisa by eye on 29 November 2026: plain AgX was far too
  flat. A curve that is not picked costs nothing: the shader takes one branch a pixel. A further curve is a further enum value, its name and a function in the shader.
- **Cube textures.** `GpuTextureDesc::IsCube` makes six square faces that a shader reads by a direction
  (`cubeTextures[index]` in `Textures.slang`). Cubes have a table of their own in the shared bindings, with
  their own indices: `SharedBindings::AddCubeTexture`, and a `TextureSlot` made with `TextureTable::Cube`.
  With `ViewPerMip`, `FaceView(face, mip)` is one face of one size as a flat picture to draw into, and
  `cubeDirection(face, uv)` gives the direction a pixel of it stands for. Cubes cannot be loaded from files yet.
- **Texture settings.** What a texture holds is a setting of the texture asset, saved in its `.lxmeta`
  (`TextureSpecification`: `Content`, `Compression`, `KeepsCoverage`, `MaxSize`, `Shape`, `Origin`),
  never taken from where it is used. A texture whose settings do not say (`TextureContent::Undecided`, also
  every texture saved before version 3) is guessed at when it is first loaded, from its pixels and, where
  they cannot tell, its file's name (`Asset/TextureGuess`): normal maps by their arrows of length one,
  cut-outs by an alpha that is nearly all or nothing, packed roughness and metalness by names like `_arm`.
  The asset manager saves the guess, and the asset properties panel and the texture viewer change it.
  `Origin` says who decided: a guess gives way to something that uses the texture and knows what it is,
  and both to a choice made by hand. Those that know say so before the texture is loaded: a model file
  for its pictures (`AssetManager::SuggestTextureContent`, `SuggestCutOutTexture`), a font for its atlas
  (`SuggestExactTexture`), a sprite for its picture. Other pictures of a UI, like icons, are
  "User interface", which nothing can guess: set it by hand, or they are compressed as colours.
  `Shape` is there for cubes, which cannot be loaded yet.
- **Cooked textures.** A texture file is cooked once (`Asset/TextureCooking`): every smaller size is made
  on the CPU from the one above, by what the texture holds. Colours are averaged as light, a normal map as
  directions brought back to length one, everything else as numbers, and the colours of a cut-out by how
  much each texel shows. The result is kept in `temp\TextureCache` and used until the file (its size and
  time) or a setting that cooking reads changes (`TextureCookingKey`). A change to cooking needs the
  version in `TextureCooking.cpp` bumped. `UploadQueue::UploadTextureSizes` hands every size to the GPU as
  it is. Only a texture that holds colours has the sRGB reading. A texture made from pixels in memory is
  not cooked: its smaller sizes are still scaled on the GPU.
- **Compressed textures.** Cooking ends by block-compressing every size (`Asset/TextureCompression`):
  colours and packed numbers as BC7, a normal map as BC5, a picture of one channel as BC4. The pictures
  of a UI, and a texture set to `TextureCompression::None`, stay as they are. A normal map therefore
  holds two channels, and every shader that reads one works the third out with `normalFromMap` in
  `Material.slang`. The encoders are bc7enc and rgbcx (`engine/vendor/bc7enc_rdo`, copied as they are,
  MIT or public domain). Its `bc7enc.cpp` uses four of BC7's eight modes. The stronger `bc7e.ispc` of
  the same repository was left out because it needs Intel's ISPC compiler in the build: all encoding
  goes through `CompressTexture`, so it can take its place there. Compressing is slow, about a minute
  for a scene's textures the first time, and done once. Run a project in Release the first time: the
  encoders are many times slower in Debug.
- **Asset windows.** A double click on an asset in the asset browser opens a window of its own for it, if
  its type has one (`editor/src/AssetWindows`): a window of the operating system with its title bar and
  task bar entry, one per asset, several at once. `AssetWindows` in the editor layer keeps them. A new
  kind is a class derived from `AssetWindow` (`GetKindName`, `DrawContents`) and one line in
  `EditorLayer`: `m_AssetWindows.Register<MeshEditorWindow>(AssetType::StaticMesh)`. Such a window is not
  docked into the main window: the system's title bar moves it, which ImGui does not see.
  ImGui folds a dropdown list that once stuck out of such a window into the main window, where it is drawn
  out of sight: `AssetWindow` hands those back every frame (`KeepPopupsInThisWindow`).
- **Texture viewer.** `TextureViewerWindow` is the asset window of a texture. It shows the texture as it is
  on the GPU after cooking: any of its sizes, any of its channels, zoomed and moved about, with what it
  takes in video memory and its settings (`TextureSettingsEditor`, which the asset properties panel shows
  too). A window cannot show one size or one channel of a texture by itself, so
  `Passes/TexturePreviewPass` draws the part that is seen into a picture of its own, one per window, in
  every frame a window asks for it (`Renderer::ShowTexturePreview` with a key, `GetTexturePreviewImGuiTexture`).
  The Features benchmark asks for two, so that the pass runs under the validation layer.
- **Cut-outs at a distance.** Whether a pixel of a cut-out is left out is decided in the depth and shadow
  passes alone (`isCutOut` in `Material.slang`). The forward pass does not test: it draws where the depth
  is the one the depth pass left. The alpha is read from the material's `cutOutTexture`. For a texture
  whose alpha cuts shapes out (`TextureSpecification::KeepsCoverage`, guessed, or set in the asset panel)
  that is a view of its three finest sizes only (`GpuTextureDesc::FinestSizesView`), so the test never
  reads a coarse size, whatever size the colour comes from. A texture of twigs is mostly empty space, and
  every coarser size mixes more of it into each texel: without this, trees get barer with distance and
  lose their shadows. Do not try to mend that in the texture's smaller sizes or with a boost in the
  shader: both were measured and are worse, see the comment at `KeepsCoverage`. What a tree really looks
  like, to measure against: set `GenerateMips` to false in the `.lxmeta` of its cut-out textures and
  take pictures with 64 samples a pixel.
- **Texture colours.** A texture that holds colours, and every texture made from pixels in memory, is in the
  texture table twice. `Texture::GetColorTableIndex` reads it as
  sRGB and gives a shader linear light: use it for colours that are lit (albedo, emissive, particles).
  `GetTableIndex` gives the stored numbers: for normal maps, roughness, and pictures shown unlit (UI, ImGui).
  A texture whose settings say it holds no colour has only the latter, under both names.
  Shaders never convert with `pow`.
- **Vulkan.** The headers come from vcpkg (`vulkan-headers`). The engine does not link the Vulkan library: it
  loads the functions at run time through GLFW. NVRHI and shaderc are no longer part of the project.
- **ImGui.** Drawn by its official Vulkan backend, wrapped in `ImGui/ImGuiVulkan`. To show a texture, pass
  `Renderer::GetImGuiTexture(texture->GetTableIndex())` to `ImGui::Image`, cast to `ImTextureID`.
- **Picking.** `Renderer::RequestEntityIdAt` asks, `TakeEntityId` hands out the answer three frames later.

## Conventions

- New and changed code should be clean and clear even where the code around it is not. Do not copy old habits:
  no new `Engine::Get()` where a dependency can be passed in, no commented-out code, no unchecked `json["key"]`.
- New code follows the target design: lower layers do not reach up (Scene, Assets and UI do not call the renderer),
  editor-only code stays in the editor, and saved components hold no runtime state.
- Comments say why, not what. Members are `m_Name`, types and functions `PascalCase`, four spaces.
- Source files use CRLF line endings. Keep them when editing.
- Keep each step small and leave the editor and the game runnable after it.

## Verifying a change

- Build the whole preset before a commit, not one target: `tools/bench.ps1` builds RenderBench alone, and
  an editor that no longer compiles goes unnoticed (it happened on 26 November 2026).
- Build, then run the editor and the game and read `temp\engine.log` for `[error]`, `[critical]` and `VUID` lines.
- Rendering and speed: `tools/bench.ps1 -Label <name>` runs the RenderBench benchmarks in Release and stores timings
  and pictures under the label. Run it before and after a change, then `tools/bench-compare.ps1 -Before <a> -After <b>`.
  While a change is worked on, measure with `-Bench quick`: Sponza, Crowd, Dense and Alderwood, a minute
  and a half, which between them go through most of the renderer. The full set, eleven benchmarks in about
  four minutes and what runs when nothing is said, is for the end of a step and for a change to something
  every scene goes through. Meadow and Alder are in neither set, Alderwood covers them, and run when named.
  Pictures are identical between runs of the same code, so any difference comes from the change. Grid, Dense
  and Trees are the exception: 2 to 3 % of their pixels differ from run to run, nearly all by one or two
  steps of 255 (under 0.01 % by more than 8). Culling writes instances in a different order every run, and
  where surfaces lie in one plane or cut-outs overlap the order shows. `Exposure=<number>` fixes the
  exposure, for comparing two pictures that should show the same.
  A benchmark takes `TAA=1` (with `TaaHistoryTime`, `TaaBoxGamma`, `TaaSharpness`, `TaaDepthTolerance`),
  `Jitter=1`, `JitterLength=<frames>`, `Accumulate=1`, `FXAA=0`, and `HoldFrames=<count>`,
  which draws every saved frame that many more times with the game standing still before its picture is taken:
  `-Set Jitter=1,JitterLength=64,Accumulate=1,HoldFrames=63` gives pictures with 64 samples a pixel.
  The Motion benchmark is the scene anti-aliasing over time is judged on: Sponza, a sideways move of well
  under a pixel a frame, a nearly still stretch and a faster turn, with a box that keeps crossing the hall,
  bars of a pixel's width and wires thinner than a pixel (`MotionProps` in the benchmark's code).
  `tools/taa-score.ps1 -Truth <label> -Label <labels>` scores pictures against such 64-sample pictures of
  the same frames: the distance to them, the fine detail kept as a share of theirs (under 100 % is softer,
  over 100 % is jagged), and with `-Still <a>,<b>` (two labels held one frame apart) the flicker at rest.
  Judge a change to the temporal pass with it before trusting the eye. The timings compared
  are "clean": each benchmark runs five times, a forest's three times, and every frame counts with its fastest run, which removes the GPU time
  the Windows compositor takes at every display refresh. Clean GPU times repeat within about 1.3 %.
  "Frame" is the slower of two times, and "Bound by" says which: what the CPU needs for a frame without waiting for
  the GPU, and what the GPU needs. Only that limit says how fast a scene runs. Where the GPU is the limit, less CPU
  work shows in the "CPU" column and not in the frame. Results made before 21 November 2026 hold a frame time that
  reads too low for scenes bound by the GPU. Measure the "before" label right before the "after" one, the machine
  drifts over an hour. The Trees benchmark draws models that are not in the repository, 1.5 GB of them:
  `tools/fetch-polyhaven.ps1` fetches them, once per machine, and with them the ground textures of the
  Terrain benchmark and the grass ground of Meadow, 51 MB (`-NoModels` fetches the textures alone).
- To look at a benchmark's scene with a free camera, open the RenderBench project in the editor
  (`editor.exe D:\LynxEngine\samples\RenderBench\RenderBench.lxproj`), open the scene and press Play: the
  module then builds what the benchmark named like the scene builds (`Scenes/Crowd.lxscene` from
  `bench/crowd.json`), without its camera path and its measuring. Most of those scenes are nearly empty
  until then. A benchmark and its scene therefore share a name. While a scene is played without a benchmark,
  the module steers its camera (`FreeCamera`): W, A, S, D, E and Q move, the mouse turns, the left shift key
  makes it fast, and Shift with F1 gives the mouse back to the editor.
  `Scenes/ForestAsset.lxscene` is the forest without the module: its terrain is an asset file with layers
  and scatter rules, to be seen and changed in the editor without Play. The file is not in the repository,
  13 MB: `tools/bench.ps1 -Bench forest -Runs 1 -Set TerrainSaveAsset=1` writes it into `assets/Terrains`.
  `open-renderbench.bat` in the repository's root opens the project in the editor.
- The editor window: `tools/capture-window.ps1` saves a picture of it. Compare one from before with one from after.
- F3, or `--profiler` on the command line, shows frame, CPU and GPU times on screen in the editor and in a game.
- Serialization: re-save every scene and prefab with the old and the new code and compare the JSON.
- Editor interaction (clicking, dragging, pressing Play) cannot be automated. Say so, and ask for it to be checked.
- Running the game locks the mouse cursor on the machine for as long as it runs.

## Git

- Commit each finished step on `development`. Pushing is left to the developer.
- When a step turns out to be broken, commit the fix as its own commit after it. The history should show what
  went wrong.
- Images, model data and fonts are stored with Git LFS.
