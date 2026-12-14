# Game module debugger symbols

The Editor game DLL is linked with `/PDBALTPATH:%_PDB%`. The PE debug record contains the PDB file name without the build directory. Each loaded image is copied to its own `bin/HotReload/<number>/` directory together with a PDB with the original name. A debugger resolves the symbols beside that copied DLL, leaving the build output PDB available for the next link. Old copies are removed after they are unloaded; a still-locked copy is left for a later startup cleanup.

Play builds the game project directly with `BuildProjectReferences=false` and a project-specific `SolutionDir`, so it does not rebuild the running Engine DLL. Building an engine import library elsewhere causes the editor to request a restart.

Engine intermediates live under each consuming solution?s `Win32/Engine/<configuration>/` directory, so separate generated projects do not share compiler state. Linked projects import the live engine property sheet. BuildManager asks `vswhere` for MSBuild first, then falls back to standard VS 2022 locations, PATH, or the configured override.

The generator writes the game module name to `Project.ini`; the editor reads it on startup, independently of the directory and launcher executable names.
Older generated projects without this file migrate their identity from the single `.proj` manifest (or the original launcher name) at editor startup.

Game DLL callbacks must remain owned until unload: use `FModuleRegistrar::AddConsoleSink` and `RegisterLuaBinding`, or pass the module owner to the explicit owned registration APIs. An owner cannot be null. Unregistering the module removes its sinks and Lua installers before the DLL is freed.
When a module-owned Lua installer has run, the managed script VM is closed before its owner is unregistered and recreated without that owner's bindings. Owned installers are rejected for unmanaged Lua states.
