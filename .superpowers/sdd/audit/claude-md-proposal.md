# Proposed CLAUDE.md updates (audit follow-up)

The runtime widget UI is implemented on Vulkan Game and editor viewport paths; widget authoring and asset serialization remain future work.

The deferred renderer schedules depth prepass, base pass, optional ray effects, shadow fallback, indirect lighting, direct lighting, reflections, translucency, editor grid, post-processing, then game UI. Flat/Gouraud use the forward branch. `EditorGrid` is its own pass before post-processing, so post effects still process the grid image. The grid reads scene depth and blends into SceneColorHDR; exposure, tonemapping and enabled filters operate on the combined result.

Lua Actor handles can read and write transforms. The following scripting proposal incorporates the plan 15 proposal and adds the current local Lua patch and hot-reload scope.

# Proposed scripting paragraph after L4/L5 review fixes

`UScriptSubsystem` owns the vendored Lua 5.4.9, which is upstream except for the engine-only LUA_GCINSPECT option recorded in ThirdParty/Lua/README.md. It owns the single Lua VM. sol2 bindings expose core math, validated Actor/component handles, input, camera, deferred world operations, physics, XAudio2 WAV playback, UI, events, level loading and project-local saves. Actor tables can declare Details-editable Properties, applied before BeginPlay and serialized with the world. Do not incidentally expand the binding surface beyond these documented APIs; new services need an explicit task and review. Details inspection executes the script top level and required modules in a restricted environment with instruction and allocation limits. Each script has its own sandbox and required module instances; modules have neutral globals and resolve services from the active calling script. Compiled bytecode is shared. PIE hot reload restarts changed instances with Properties retained; pending work and other instance state are reset. Lua runs on the game thread with only base, coroutine, table, string, math and utf8 libraries; io, os, package, debug, dofile, loadfile and per-instance load remain unavailable. Script and require paths must remain physically under Content/Scripts, including symlink and reparse checks. Load and callback errors are isolated and logged with path, phase and traceback; failed Tick callbacks are suppressed without blocking other scripts, and successfully started instances receive EndPlay. All script resources end with the owning world or instance. See `docs/scripting/lua-actor-scripting.md` and `Content/Scripts/Samples/Spinner.lua`.

Replace the later claim that Lua cannot manipulate transforms with the current Actor handle behavior. XAudio2 uses the Windows SDK system component; no-device and --headless playback log once and return no-op handles.

Replace the Vulkan rendering sentence "the game UI described in 08 is not implemented" with "The runtime widget UI is available on the Vulkan Game and editor viewport paths."

Replace the stale CLAUDE.md pass-order sentence with the deferred order above. Add the Vulkan SDK glslc compiler to the clean-build prerequisites. Hold resolved meshes via FMeshAssetRef or a render snapshot meshOwner; do not retain a borrowed raw UMesh pointer across frames without ownership.
