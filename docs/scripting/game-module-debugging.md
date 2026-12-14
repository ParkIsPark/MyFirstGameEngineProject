# Game module debugger symbols

The Editor game DLL is linked with `/PDBALTPATH:%_PDB%`. The PE debug record contains the PDB file name without the build directory. Each loaded image is copied to its own `bin/HotReload/<number>/` directory together with a PDB with the original name. A debugger resolves the symbols beside that copied DLL, leaving the build output PDB available for the next link. Old copies are removed after they are unloaded; a still-locked copy is left for a later startup cleanup.

Play builds the game project directly with `BuildProjectReferences=false` and a project-specific `SolutionDir`, so it does not rebuild the running Engine DLL. Building an engine import library elsewhere causes the editor to request a restart.

Engine intermediates live under each consuming solution?s `Win32/Engine/<configuration>/` directory, so separate generated projects do not share compiler state. Linked projects import the live engine property sheet. BuildManager asks `vswhere` for MSBuild first, then falls back to standard VS 2022 locations, PATH, or the configured override.

The generator writes the game module name to `Project.ini`; the editor reads it on startup, independently of the directory and launcher executable names.
