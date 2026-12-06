# Bake basic shapes

After building `Engine.sln` Debug|Win32, open an x86 VS2022 developer prompt at the repository root and run:

```bat
cl /nologo /utf-8 /FS /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Iinclude /IEngine\Mesh Tools\BakeBasicShapes\BakeBasicShapes.cpp /Fe:bin\BakeBasicShapes.exe bin\Engine.lib /link /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib
bin\BakeBasicShapes.exe
```

The program writes the three assets under `Engine/Content/BasicShapes/`. It is outside Test.vcxproj and is run once when regenerating the assets.
