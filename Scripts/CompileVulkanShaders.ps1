[CmdletBinding()]
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $root 'bin/Shaders' }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$glslc = if ($env:VULKAN_SDK -and (Test-Path (Join-Path $env:VULKAN_SDK 'Bin/glslc.exe'))) { Join-Path $env:VULKAN_SDK 'Bin/glslc.exe' } else { (Get-Command glslc.exe -ErrorAction SilentlyContinue).Source }
if (-not $glslc) { Write-Warning 'glslc unavailable; Vulkan SPIR-V not built (OpenGL build continues).'; exit 0 }
$manifestPath = Join-Path $root 'Shaders/Vulkan/manifest.json'
$manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
$includeDirectory = Join-Path $root 'Shaders/Vulkan/Include'
$shaderIncludes = @(Get-ChildItem -LiteralPath $includeDirectory -Recurse -File -Filter '*.glsl' | ForEach-Object FullName)
$work = Join-Path $OutputDirectory '.build'
New-Item -ItemType Directory -Force -Path $work | Out-Null
$tool = Join-Path $work 'RemapVulkanBindings.exe'
$toolSource = Join-Path $root 'Scripts/RemapVulkanBindings.cpp'
$reflectSource = Join-Path $root 'ThirdParty/SPIRV-Reflect/spirv_reflect.c'
$reflectHeader = Join-Path $root 'ThirdParty/SPIRV-Reflect/spirv_reflect.h'
$toolInputs = @($toolSource, $reflectSource, $reflectHeader)
$rebuildTool = -not (Test-Path -LiteralPath $tool)
if (-not $rebuildTool) { foreach ($item in $toolInputs) { if ((Get-Item -LiteralPath $item).LastWriteTimeUtc -gt (Get-Item -LiteralPath $tool).LastWriteTimeUtc) { $rebuildTool = $true } } }
if ($rebuildTool) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $vs) { throw 'Visual Studio C++ tools not found for Vulkan binding remapper' }
    $dev = Join-Path $vs 'Common7/Tools/VsDevCmd.bat'
    $include = Join-Path $root 'include'
    $reflectDir = Join-Path $root 'ThirdParty/SPIRV-Reflect'
    $obj = Join-Path $work 'spirv_reflect.obj'
    $toolObj = Join-Path $work 'RemapVulkanBindings.obj'
    $vsInstaller = Split-Path -Parent $vswhere
    $command = 'set "PATH={8};%PATH%" && call "{0}" -arch=x86 -host_arch=x64 >nul && cl /nologo /TC /c /I"{1}" /I"{2}" /Fo"{3}" "{4}" && cl /nologo /EHsc /std:c++17 /I"{1}" /I"{2}" /Fo"{5}" /Fe"{6}" "{7}" "{3}"' -f $dev,$include,$reflectDir,$obj,$reflectSource,$toolObj,$tool,$toolSource,$vsInstaller
    & cmd.exe /d /c $command
    if ($LASTEXITCODE -ne 0) { throw 'Vulkan binding remapper build failed' }
}
$allOutputs = [Collections.Generic.List[string]]::new()
foreach ($shader in $manifest.shaders) {
    foreach ($permutation in $shader.permutations) {
        $stages = @(if ($shader.stages) { $shader.stages } else { 'vert'; 'frag' })
        if (($stages -contains 'tesc') -ne ($stages -contains 'tese')) {
            throw "Paired tessellation stages required for $($shader.name)"
        }
        $sources = @($stages | ForEach-Object {
            $sourceName = if ($shader.stageSources -and $shader.stageSources.$_) { $shader.stageSources.$_ } else { $shader.name }
            "$root/Shaders/Vulkan/$sourceName.$_.glsl"
        })
        $outputs = @($stages | ForEach-Object { "$OutputDirectory/$($shader.name).p$($permutation.id).$_.spv" })
        foreach($output in $outputs) { $allOutputs.Add($output) }
        $rebuild = $rebuildTool
        foreach ($output in $outputs) {
            if (-not (Test-Path -LiteralPath $output)) { $rebuild = $true; continue }
            foreach ($input in ($sources + $shaderIncludes + @($manifestPath, $PSCommandPath, $glslc, $tool))) { if ((Get-Item -LiteralPath $input).LastWriteTimeUtc -gt (Get-Item -LiteralPath $output).LastWriteTimeUtc) { $rebuild = $true } }
        }
        if (-not $rebuild) { Write-Host "Vulkan $($shader.name) p$($permutation.id): up to date"; continue }
        $temporary = @($stages | ForEach-Object { "$work/$($shader.name).p$($permutation.id).$_.spv" })
        for ($i = 0; $i -lt $stages.Count; ++$i) {
            $stage = $stages[$i]
            $defines = @($permutation.defines | ForEach-Object { '-D' + $_ })
            & $glslc "-fshader-stage=$stage" "-I$includeDirectory" --target-env=vulkan1.3 -fauto-bind-uniforms -fauto-map-locations @defines $sources[$i] -o $temporary[$i]
            if ($LASTEXITCODE -ne 0) { throw "glslc failed: $($shader.name) p$($permutation.id) $stage" }
        }
        & $tool @temporary
        if ($LASTEXITCODE -ne 0) { throw "Vulkan binding remap failed: $($shader.name) p$($permutation.id)" }
        for ($i = 0; $i -lt $stages.Count; ++$i) { Copy-Item -LiteralPath $temporary[$i] -Destination $outputs[$i] -Force }
    }
}
& $tool --verify @allOutputs
if($LASTEXITCODE -ne 0) { throw 'Vulkan shader reflection validation failed' }
$digests=@($allOutputs | ForEach-Object { [ordered]@{ name=[IO.Path]::GetFileName($_); sha256=(Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash } })
$json=ConvertTo-Json -InputObject $digests -Depth 4
[IO.File]::WriteAllText((Join-Path $OutputDirectory 'shader-digests.json'),$json,[Text.UTF8Encoding]::new($false))
