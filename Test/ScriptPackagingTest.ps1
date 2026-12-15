[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "FAIL: $Message" }
    Write-Host "PASS $Message"
}

function Write-Utf8([string]$Path, [string]$Text) {
    $parent = Split-Path -Parent $Path
    if ($parent -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent | Out-Null
    }
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.UTF8Encoding]::new($false))
}
function Write-Spv([string]$Path, [string]$Tag) {
    $parent=Split-Path -Parent $Path; New-Item -ItemType Directory -Force -Path $parent | Out-Null
    $bytes=New-Object byte[] 8; [BitConverter]::GetBytes([uint32]0x07230203).CopyTo($bytes,0)
    [Text.Encoding]::ASCII.GetBytes($Tag).CopyTo($bytes,4); [IO.File]::WriteAllBytes($Path,$bytes)
}

function Write-GameFixture([string]$Path, [string[]]$Imports=@('glfw3.dll','glew32.dll','assimp-vc143-mt.dll','winhttp.dll','vcruntime140.dll'), [string[]]$DelayImports=@()) {
    $parent=Split-Path -Parent $Path; New-Item -ItemType Directory -Force -Path $parent | Out-Null
    $bytes=New-Object byte[] 4096
    function Put16([int]$Offset,[uint16]$Value) { [BitConverter]::GetBytes($Value).CopyTo($bytes,$Offset) }
    function Put32([int]$Offset,[uint32]$Value) { [BitConverter]::GetBytes($Value).CopyTo($bytes,$Offset) }
    Put16 0 0x5a4d; Put32 0x3c 128; Put32 128 0x4550; Put16 134 1; Put16 148 224; Put16 152 0x10b
    if($Imports.Count) { Put32 (152+104) 0x1000 }; if($DelayImports.Count) { Put32 (152+96+13*8) 0x1100 }
    $section=152+224; Put32 ($section+8) 3584; Put32 ($section+12) 0x1000; Put32 ($section+16) 3584; Put32 ($section+20) 512
    $nameOffset=1024
    for($i=0;$i -lt $Imports.Count;$i++) { Put32 (512+20*$i+12) (0x1000+$nameOffset-512); $nameBytes=[Text.Encoding]::ASCII.GetBytes($Imports[$i]); $nameBytes.CopyTo($bytes,$nameOffset); $nameOffset += $nameBytes.Length+1 }
    for($i=0;$i -lt $DelayImports.Count;$i++) { Put32 (768+32*$i) 1; Put32 (768+32*$i+4) (0x1000+$nameOffset-512); $nameBytes=[Text.Encoding]::ASCII.GetBytes($DelayImports[$i]); $nameBytes.CopyTo($bytes,$nameOffset); $nameOffset += $nameBytes.Length+1 }
    [IO.File]::WriteAllBytes($Path,$bytes)
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$packageScript = Join-Path $repoRoot 'Template\Package.ps1'
$generatorScript = Join-Path $repoRoot 'Scripts\GenerateProject.ps1'
$tempRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("Lua packaging path with spaces " + [Guid]::NewGuid())
$projectDir = Join-Path $tempRoot 'Fixture Project'
$fakeEngine = Join-Path $tempRoot 'Minimal Engine Root'

try {
    New-Item -ItemType Directory -Path $projectDir | Out-Null
    Write-Utf8 (Join-Path $projectDir 'Content\Worlds\Saved.world') @'
WorldFormat = 2

[Actor]
Type = Actor
Name = Referenced
  [Component]
Type = ScriptComponent
Enabled = 1
Script = Content/Scripts/Referenced.lua
'@
    Write-Utf8 (Join-Path $projectDir 'Content\Scripts\Referenced.lua') 'referenced body'
    Write-Utf8 (Join-Path $projectDir 'Content\Scripts\Nested\Unreferenced.lua') 'unreferenced body'
    Write-Utf8 (Join-Path $projectDir 'Content\Outside.lua') 'outside body'
    Write-Utf8 (Join-Path $projectDir 'Content\Scripts\Ignore.txt') 'not lua'
    foreach ($slot in @('base', 'normal', 'orm', 'emissive', 'displacement')) {
        Write-Utf8 (Join-Path $projectDir "Content\Textures\$slot.ppm") "$slot texture marker"
    }
    Write-Utf8 (Join-Path $projectDir 'Content\Textures\mapped.material') "baseColorTex = Content/Textures/base.ppm`nnormalTex = Content/Textures/normal.ppm`normTex = Content/Textures/orm.ppm`nemissiveTex = Content/Textures/emissive.ppm`ndisplacementTex = Content/Textures/displacement.ppm"

    $externalScripts = Join-Path $tempRoot 'External Manifest Payload'
    Write-Utf8 (Join-Path $externalScripts 'Escaped.lua') 'must not package'
    $manifestLink = Join-Path $projectDir 'Content\Scripts\LinkedOutside'
    $mklinkCommand = "mklink /J `"$manifestLink`" `"$externalScripts`""
    & cmd.exe /d /c $mklinkCommand | Out-Null
    Assert-True ($LASTEXITCODE -eq 0 -and
                 ((Get-Item -LiteralPath $manifestLink -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) `
        'manifest fixture contains a real directory reparse point to an external Lua file'
    Assert-True ((Get-Content -LiteralPath $packageScript -Raw) -match 'ReparsePoint') `
        'package manifest policy explicitly rejects filesystem reparse entries'

    $manifestOutput = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript `
        -ProjectDir $projectDir -ScriptManifestOnly)
    Assert-True ($LASTEXITCODE -eq 0) 'manifest dry-run succeeds from a project path containing spaces'
    $manifest = @($manifestOutput | Where-Object { -not [string]::IsNullOrWhiteSpace($_) })
    Assert-True (($manifest -join "`n") -ceq "Content/Scripts/Nested/Unreferenced.lua`nContent/Scripts/Referenced.lua") `
        'dry-run manifest contains exactly sorted in-root Lua files and excludes external reparses'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $projectDir 'ScriptManifest.txt'))) `
        'manifest-only mode is non-mutating'
    Assert-True ((Get-Content -LiteralPath (Join-Path $projectDir 'Content\Scripts\Referenced.lua') -Raw) -ceq 'referenced body' -and
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Content\Scripts\Nested\Unreferenced.lua') -Raw) -ceq 'unreferenced body') `
        'manifest discovery preserves original script contents and relative locations'

    foreach ($folder in @('Engine', 'include', 'lib', 'bin', 'ThirdParty\Lua\5.4.9\src')) {
        New-Item -ItemType Directory -Path (Join-Path $fakeEngine $folder) | Out-Null
    }
    Write-Utf8 (Join-Path $fakeEngine 'Engine\Marker.h') 'engine marker'
    foreach ($font in @('Inter-Regular.ttf','Inter-OFL.txt')) {
        Write-Utf8 (Join-Path $fakeEngine "Content/Engine/Fonts/$font") "marker $font"
    }
    Write-Utf8 (Join-Path $fakeEngine 'Engine\Content\BasicShapes\Cube.mesh') 'engine mesh'
    Write-Utf8 (Join-Path $fakeEngine 'Config\DeveloperSettings.ini') "[Rendering]`nLegacyOverride=PureGPURayTracer`nShowDeprecatedFeatures=false`nShowExperimentalWarnings=false"
    Write-Utf8 (Join-Path $fakeEngine 'ThirdParty\Lua\5.4.9\src\lua.h') 'vendored lua marker'
    Write-Utf8 (Join-Path $fakeEngine 'OpenglViewer.props') '<Project />'
    Write-Utf8 (Join-Path $fakeEngine 'Engine.vcxproj') '<Project />'
    Write-Utf8 (Join-Path $projectDir 'Fixture.sln') (Join-Path $fakeEngine 'Engine.vcxproj')
    Write-Utf8 (Join-Path $fakeEngine 'Shaders\Vulkan\TestCube.vert.glsl') 'shader source marker'
    Write-Utf8 (Join-Path $fakeEngine 'Shaders\Vulkan\Include\BRDF.glsl') 'shader include marker'
    Write-Utf8 (Join-Path $fakeEngine 'Scripts\CompileVulkanShaders.ps1') 'shader build marker'
    Write-Utf8 (Join-Path $fakeEngine 'Scripts\RemapVulkanBindings.cpp') 'shader remap marker'
    Write-Spv (Join-Path $fakeEngine 'bin\Shaders\TestCube.p0.vert.spv') 'ENGN'
    Write-Utf8 (Join-Path $fakeEngine 'Shaders\Vulkan\manifest.json') '{"shaders":[{"name":"TestCube","stages":["vert"],"permutations":[{"id":0}]}]}'
    Write-Utf8 (Join-Path $fakeEngine 'bin\Shaders\EditorGrid.p0.vert.spv') 'editor shader'
    $engineForProps = $fakeEngine
    if (-not $engineForProps.EndsWith('\')) { $engineForProps += '\' }
    Write-Utf8 (Join-Path $projectDir 'EngineRoot.props') @"
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup><EngineRootDir>$engineForProps</EngineRootDir></PropertyGroup>
</Project>
"@
    Write-Utf8 (Join-Path $projectDir 'Fixture.proj') 'ProjectName = Fixture'
    Write-Utf8 (Join-Path $projectDir 'Config/GameSettings.ini') "[Render]`nShadows=0`n[ScriptSubsystems]`nScripts=Scripts/Referenced.lua;Scripts/Nested/Unreferenced.lua"
    Write-Utf8 (Join-Path $projectDir 'Config/EditorSettings.ini') 'editor-only'
    Write-GameFixture (Join-Path $projectDir 'bin/Fixture-Game.exe')
    Write-Spv (Join-Path $projectDir 'bin/Shaders/TestCube.p0.vert.spv') 'GAME'
    Write-Utf8 (Join-Path $projectDir 'Content/__pie.world') 'editor snapshot'
    Write-Utf8 (Join-Path $projectDir 'bin/Fixture-Editor.exe') 'editor executable'
    Write-Utf8 (Join-Path $projectDir 'bin/Fixture.dll') 'game module'
    Write-Utf8 (Join-Path $projectDir 'bin/Engine.dll') 'engine editor module'
    Write-Utf8 (Join-Path $projectDir 'bin/EngineDll.lib') 'editor import library'
    Write-Utf8 (Join-Path $projectDir 'bin/HotReload/old/Fixture.dll') 'old loaded copy'
    foreach($runtime in @('glew32.dll','assimp-vc143-mt.dll','delayed.dll','vcruntime140.dll')) { Write-GameFixture (Join-Path $projectDir "bin/$runtime") -Imports @() }
    Write-GameFixture (Join-Path $projectDir 'bin/glfw3.dll') -Imports @('extra.dll')
    Write-GameFixture (Join-Path $projectDir 'bin/extra.dll') -Imports @() -DelayImports @('delayed.dll')
    $regularOutput = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $projectDir)
    Assert-True ($LASTEXITCODE -eq 0) 'regular package freeze succeeds against a minimal engine root with spaces'
    $deliveries = @(Get-ChildItem -LiteralPath $projectDir -Directory -Filter 'GamePackage-*')
    Assert-True ($deliveries.Count -eq 1) 'package creates one separate Game-only delivery'
    $delivery = $deliveries[0].FullName
    Assert-True ((Test-Path -LiteralPath (Join-Path $delivery 'bin/extra.dll')) -and (Test-Path -LiteralPath (Join-Path $delivery 'bin/delayed.dll'))) 'recursive direct and delay imports are packaged'
    Assert-True ((Test-Path -LiteralPath (Join-Path $delivery 'bin/vcruntime140.dll')) -and -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/winhttp.dll'))) 'system WinHTTP is accepted and app-local VC runtime is packaged'
    Assert-True ([Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $delivery 'bin/Shaders/TestCube.p0.vert.spv')),4,4) -ceq 'GAME') 'delivery uses Game build shader bytes rather than engine cache'
    $junctionProject = Join-Path $tempRoot 'Ancestor Junction Project'
    $junctionTarget = Join-Path $tempRoot 'External Engine'
    Write-Utf8 (Join-Path $junctionProject 'EngineRoot.props') '<Project><PropertyGroup><EngineRootDir>$(SolutionDir)</EngineRootDir></PropertyGroup></Project>'
    Write-Utf8 (Join-Path $junctionProject 'Fixture.proj') 'ProjectName = Fixture'
    Write-GameFixture (Join-Path $junctionProject 'bin/Fixture-Game.exe')
    Write-Utf8 (Join-Path $junctionProject 'Shaders/Vulkan/manifest.json') '{"shaders":[{"name":"TestCube","stages":["vert"],"permutations":[{"id":0}]}]}'
    Write-Spv (Join-Path $junctionProject 'bin/Shaders/TestCube.p0.vert.spv') 'GAME'
    foreach($runtime in @('glfw3.dll','glew32.dll','assimp-vc143-mt.dll','vcruntime140.dll')) { Write-GameFixture (Join-Path $junctionProject "bin/$runtime") -Imports @() }
    Write-Utf8 (Join-Path $junctionTarget 'Content/secret.txt') 'outside project'
    $junction = Join-Path $junctionProject 'Engine'
    & cmd.exe /d /c "mklink /J `"$junction`" `"$junctionTarget`"" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) 'created source ancestor junction'
    try {
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $junctionProject | Out-Null
        Assert-True ($LASTEXITCODE -eq 0) 'package with ancestor junction succeeds safely'
        $junctionDelivery = @(Get-ChildItem -LiteralPath $junctionProject -Directory -Filter 'GamePackage-*')[0].FullName
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $junctionDelivery 'Engine/Content/secret.txt'))) 'package excludes content reached through a source ancestor junction'
    } finally { [IO.Directory]::Delete($junction, $false) }
    $requiredDll=Join-Path $projectDir 'bin/assimp-vc143-mt.dll'
    $backupDll=Join-Path $projectDir 'bin/assimp-fixture-backup.tmp'
    Move-Item -LiteralPath $requiredDll -Destination $backupDll
    try {
        $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { $failureOutput=@(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $projectDir 2>&1); $failureCode=$LASTEXITCODE }
        finally { $ErrorActionPreference=$oldPreference }
        Assert-True ($failureCode -ne 0 -and (($failureOutput -join "`n") -match 'assimp-vc143-mt.dll') -and @(Get-ChildItem -LiteralPath $projectDir -Directory -Filter 'GamePackage-*').Count -eq 1) 'missing imported runtime fails before publishing a delivery'
    } finally { Move-Item -LiteralPath $backupDll -Destination $requiredDll }
    $extraDll=Join-Path $projectDir 'bin/extra.dll'; $extraBackup=Join-Path $projectDir 'bin/extra-fixture-backup.tmp'
    Move-Item -LiteralPath $extraDll -Destination $extraBackup
    try {
        $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { $failureOutput=@(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $projectDir 2>&1); $failureCode=$LASTEXITCODE } finally { $ErrorActionPreference=$oldPreference }
        Assert-True ($failureCode -ne 0 -and (($failureOutput -join "`n") -match 'extra.dll') -and @(Get-ChildItem -LiteralPath $projectDir -Directory -Filter 'GamePackage-*').Count -eq 1) 'missing transitive app-local DLL fails before delivery'
    } finally { Move-Item -LiteralPath $extraBackup -Destination $extraDll }
    $shader=Join-Path $projectDir 'bin/Shaders/TestCube.p0.vert.spv'; $shaderBackup=Join-Path $projectDir 'bin/Shaders/test-fixture.tmp'
    Move-Item -LiteralPath $shader -Destination $shaderBackup
    try {
        $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { $failureOutput=@(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $projectDir 2>&1); $failureCode=$LASTEXITCODE } finally { $ErrorActionPreference=$oldPreference }
        Assert-True ($failureCode -ne 0 -and (($failureOutput -join "`n") -match 'TestCube.p0.vert.spv') -and @(Get-ChildItem -LiteralPath $projectDir -Directory -Filter 'GamePackage-*').Count -eq 1) 'missing Vulkan shader prevents delivery'
    } finally { Move-Item -LiteralPath $shaderBackup -Destination $shader }
    foreach ($font in @('Inter-Regular.ttf','Inter-OFL.txt')) {
        Assert-True ((Get-Content -LiteralPath (Join-Path $delivery "Content/Engine/Fonts/$font") -Raw) -ceq "marker $font") "Game package includes $font"
    }
    Assert-True ((Get-Content -LiteralPath (Join-Path $delivery 'Config/GameSettings.ini') -Raw) -ceq
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Config/GameSettings.ini') -Raw) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'Config/EditorSettings.ini'))) `
        'Game delivery preserves runtime settings and excludes editor settings'
    Assert-True ((Test-Path -LiteralPath (Join-Path $delivery 'Content/Scripts/Referenced.lua')) -and (Test-Path -LiteralPath (Join-Path $delivery 'Content/Scripts/Nested/Unreferenced.lua'))) 'Game delivery includes both configured script subsystems'
    Assert-True ((Test-Path -LiteralPath (Join-Path $delivery 'bin/Fixture-Game.exe')) -and
                 (Test-Path -LiteralPath (Join-Path $delivery 'bin/glfw3.dll')) -and
                 (Test-Path -LiteralPath (Join-Path $delivery 'RunGame.bat')) -and
                 (Test-Path -LiteralPath (Join-Path $delivery 'Engine/Content/BasicShapes/Cube.mesh')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/Fixture-Editor.exe')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/Fixture.dll')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/Engine.dll')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/EngineDll.lib')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/HotReload')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'bin/Shaders/EditorGrid.p0.vert.spv')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'Content/__pie.world')) -and
                 -not (Test-Path -LiteralPath (Join-Path $delivery 'Content/Scripts/LinkedOutside'))) `
        'Game delivery excludes editor, module, HotReload and reparse content'
    Assert-True ((Test-Path -LiteralPath (Join-Path $projectDir 'Engine.vcxproj')) -and (Get-Content -LiteralPath (Join-Path $projectDir 'Fixture.sln') -Raw) -ceq 'Engine.vcxproj') `
        'package copies the engine project and rebases the solution'
    Assert-True ((Get-Content -LiteralPath (Join-Path $projectDir 'Shaders\Vulkan\TestCube.vert.glsl') -Raw) -ceq 'shader source marker' -and
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Shaders\Vulkan\Include\BRDF.glsl') -Raw) -ceq 'shader include marker' -and
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Scripts\RemapVulkanBindings.cpp') -Raw) -ceq 'shader remap marker' -and
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Scripts\CompileVulkanShaders.ps1') -Raw) -ceq 'shader build marker' -and
                 [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $projectDir 'bin\Shaders\TestCube.p0.vert.spv')),4,4) -ceq 'GAME') `
        'package copies Vulkan shaders, includes, SPIR-V, and the shader build tools'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $projectDir 'Config\DeveloperSettings.ini')) -and
                 -not (Test-Path -LiteralPath (Join-Path $projectDir 'bin\DeveloperSettings.ini'))) `
        'package freeze never copies local Developer Settings from the engine into project or bin'
    Assert-True ((Get-Content -LiteralPath (Join-Path $projectDir 'ThirdParty\Lua\5.4.9\src\lua.h') -Raw) -ceq
                 'vendored lua marker') `
        'regular package copies the vendored Lua build dependency into the self-contained project'
    $writtenManifest = @(Get-Content -LiteralPath (Join-Path $projectDir 'ScriptManifest.txt'))
    Assert-True (($writtenManifest -join "`n") -ceq ($manifest -join "`n")) `
        'regular package writes the same reparse-safe deterministic manifest as dry-run'
    Assert-True ((Test-Path -LiteralPath (Join-Path $projectDir 'Content\Scripts\Referenced.lua')) -and
                 (Test-Path -LiteralPath (Join-Path $projectDir 'Content\Scripts\Nested\Unreferenced.lua')) -and
                 (Get-Content -LiteralPath (Join-Path $projectDir 'Content\Outside.lua') -Raw) -ceq 'outside body') `
        'regular freeze retains all project-owned Content without rebasing or deletion'
    # Freeze a separate project copy and validate the actual material references
    # in its output, including byte equality against the source-side textures.
    $packageOutput = Join-Path $tempRoot 'Packaged Texture Project'
    New-Item -ItemType Directory -Force -Path (Join-Path $packageOutput 'Content') | Out-Null
    Write-Utf8 (Join-Path $projectDir 'Content\Textures\unreferenced.ppm') 'unreferenced marker'
    Copy-Item -LiteralPath (Join-Path $projectDir 'Content\Textures') -Destination (Join-Path $packageOutput 'Content') -Recurse
    Write-Utf8 (Join-Path $packageOutput 'EngineRoot.props') @"
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003"><PropertyGroup><EngineRootDir>$engineForProps</EngineRootDir></PropertyGroup></Project>
"@
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $packageOutput | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) 'separate texture project freeze succeeds'
    function Test-PackagedTextureReferences([string]$SourceRoot, [string]$OutputRoot) {
        $material = Join-Path $OutputRoot 'Content\Textures\mapped.material'
        if (-not (Test-Path -LiteralPath $material -PathType Leaf)) { return $false }
        $fields = @{}
        foreach ($line in Get-Content -LiteralPath $material) {
            if ($line -match '^\s*(baseColorTex|normalTex|ormTex|emissiveTex|displacementTex)\s*=\s*(.+?)\s*$') { $fields[$Matches[1]] = $Matches[2] }
        }
        $expected = @{baseColorTex='Content/Textures/base.ppm'; normalTex='Content/Textures/normal.ppm'; ormTex='Content/Textures/orm.ppm'; emissiveTex='Content/Textures/emissive.ppm'; displacementTex='Content/Textures/displacement.ppm'}
        foreach ($key in @('baseColorTex','normalTex','ormTex','emissiveTex','displacementTex')) {
            if (-not $fields.ContainsKey($key) -or $fields[$key] -cne $expected[$key]) { return $false }
            $source = Join-Path $SourceRoot $fields[$key]
            $output = Join-Path $OutputRoot $fields[$key]
            if (-not (Test-Path -LiteralPath $source -PathType Leaf) -or -not (Test-Path -LiteralPath $output -PathType Leaf)) { return $false }
            if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $output).Hash) { return $false }
        }
        return $true
    }
    Assert-True (Test-PackagedTextureReferences $projectDir $packageOutput) 'packaged material resolves all five byte-identical texture sidecars'
    Assert-True (Test-Path -LiteralPath (Join-Path $packageOutput 'Content\Textures\unreferenced.ppm')) 'project-owned unreferenced texture remains packaged'
    foreach ($slot in @('normal', 'displacement')) {
        $relativePath = "Content\Textures\$slot.ppm"
        $slotOutput = Join-Path $packageOutput $relativePath
        Remove-Item -LiteralPath $slotOutput
        Assert-True (-not (Test-PackagedTextureReferences $projectDir $packageOutput)) "negative control rejects missing $slot texture"
        Copy-Item -LiteralPath (Join-Path $projectDir $relativePath) -Destination $slotOutput
        Assert-True (Test-PackagedTextureReferences $projectDir $packageOutput) "restored $slot sidecar passes again"
    }
    Assert-True ((Get-Content -LiteralPath (Join-Path $externalScripts 'Escaped.lua') -Raw) -ceq 'must not package') `
        'regular package leaves the external reparse target untouched'

    Write-Utf8 (Join-Path $projectDir 'Content\Scripts\Nested\AddedAfterFreeze.lua') 'late body'
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packageScript -ProjectDir $projectDir | Out-Null
    $refreshedManifest = @(Get-Content -LiteralPath (Join-Path $projectDir 'ScriptManifest.txt'))
    Assert-True ($LASTEXITCODE -eq 0 -and ($refreshedManifest -join "`n") -ceq
                 "Content/Scripts/Nested/AddedAfterFreeze.lua`nContent/Scripts/Nested/Unreferenced.lua`nContent/Scripts/Referenced.lua") `
        're-running an already frozen package refreshes the manifest without touching Content'

    $generatedParent = Join-Path $tempRoot 'Generated Parent With Spaces'
    New-Item -ItemType Directory -Path $generatedParent | Out-Null
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $generatorScript -Parent $generatedParent -Name 'GeneratedLua'
    Assert-True ($LASTEXITCODE -eq 0) 'project generation succeeds beneath a path containing spaces'
    $generated = Join-Path $generatedParent 'GeneratedLua'
    $world = Get-Content -LiteralPath (Join-Path $generated 'Content\DefaultWorld.world') -Raw
    Assert-True ($world -match '(?m)^baseColor = 0\.5 0\.6 0\.9\r?$' -and
                 $world -match '(?m)^roughness = 0\.242535625\r?$' -and
                 $world -notmatch '(?m)^(kd|ks|ka|shininess|km|diffuseTex)\s*=') `
        'generated starter world uses PBR material keys'
    $templateExample = Join-Path $repoRoot 'Template\Content\Scripts\ExampleActor.lua'
    $generatedExample = Join-Path $generated 'Content\Scripts\ExampleActor.lua'
    Assert-True ((Test-Path -LiteralPath $generatedExample) -and
                 (Get-Content -LiteralPath $generatedExample -Raw) -ceq (Get-Content -LiteralPath $templateExample -Raw)) `
        'generated projects contain the byte-identical template ExampleActor script'
    $generatedSpinner = Join-Path $generated 'Content\Scripts\Samples\Spinner.lua'
    Assert-True ((Test-Path -LiteralPath $generatedSpinner) -and
                 (Get-FileHash -LiteralPath $generatedSpinner).Hash -eq (Get-FileHash -LiteralPath (Join-Path $repoRoot 'Content\Scripts\Samples\Spinner.lua')).Hash) `
        'generated projects include the current Spinner sample'
    [xml]$generatedProject = Get-Content -LiteralPath (Join-Path $generated 'GeneratedLua.vcxproj') -Raw
    $generatedSolution = Get-Content -LiteralPath (Join-Path $generated 'GeneratedLua.sln') -Raw
    Assert-True ((Get-Content -LiteralPath (Join-Path $generated 'Project.ini') -Raw) -match '(?m)^Name\s*=\s*GeneratedLua\s*$') `
        'generated project records its module name independently of folder and launcher names'
    Assert-True ((Test-Path -LiteralPath (Join-Path $generated 'GeneratedLuaLauncher.vcxproj')) -and
                 (Test-Path -LiteralPath (Join-Path $generated 'Launcher/main.cpp')) -and
                 (Test-Path -LiteralPath (Join-Path $generated 'Source/GameModule.cpp')) -and
                 ($generatedSolution -match 'EditorDLL\|Win32') -and ($generatedSolution -match 'GameStatic\|Win32')) `
        'generated solution includes module sources, launcher and the two engine configurations'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $generated 'Config\DeveloperSettings.ini')) -and
                 -not (Test-Path -LiteralPath (Join-Path $generated 'bin\DeveloperSettings.ini'))) `
        'project generation excludes local Developer Settings'
    $visibleLua = @($generatedProject.Project.ItemGroup.None | Where-Object { $_.Include -eq 'Content\Scripts\**\*.lua' })
    Assert-True ($visibleLua.Count -eq 1) 'generated project files expose nested Lua content in Solution Explorer'
    $generatedManifest = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $generated 'Package.ps1') `
        -ScriptManifestOnly)
    Assert-True ($LASTEXITCODE -eq 0 -and ($generatedManifest -join "`n") -ceq "Content/Scripts/ExampleActor.lua`nContent/Scripts/Samples/Spinner.lua`nContent/Scripts/ScoreLog.lua") `
        'generated project package dry-run discovers its example through the same manifest policy'

    $engineProjectText = Get-Content -LiteralPath (Join-Path $repoRoot 'Engine.vcxproj') -Raw
    Assert-True ($engineProjectText.Contains('$(EngineRootDir)OpenglViewer.props') -and
                 $engineProjectText.Contains('$(SolutionDir)Win32\Engine\EditorDLL\') -and
                 $engineProjectText.Contains('$(SolutionDir)Win32\Engine\GameStatic\')) `
        'linked builds use live engine props and solution-local engine intermediates'
    [xml]$engineProject = Get-Content -LiteralPath (Join-Path $repoRoot 'Engine.vcxproj') -Raw
    $rootVisibleLua = @($engineProject.Project.ItemGroup.None | Where-Object { $_.Include -eq 'Content\Scripts\**\*.lua' })
    Assert-True ($rootVisibleLua.Count -eq 1) 'engine project exposes its root example Lua content in Solution Explorer'
}
finally {
    if (Test-Path -LiteralPath $tempRoot) {
        $resolved = (Resolve-Path -LiteralPath $tempRoot).Path
        $base = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
        if (-not $resolved.StartsWith($base, [StringComparison]::OrdinalIgnoreCase) -or
            (Split-Path -Leaf $resolved) -notlike 'Lua packaging path with spaces *') { throw 'Unexpected packaging test directory' }
        if ($manifestLink -and (Test-Path -LiteralPath $manifestLink)) {
            $link = Get-Item -LiteralPath $manifestLink -Force
            if (-not ($link.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                -not ([IO.Path]::GetFullPath($manifestLink).StartsWith($resolved + '\', [StringComparison]::OrdinalIgnoreCase))) { throw 'Unexpected manifest fixture link' }
            [IO.Directory]::Delete($manifestLink, $false)
        }
        $reparse = @(Get-ChildItem -LiteralPath $resolved -Force -Recurse | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint })
        if ($reparse.Count) { throw 'Packaging test directory contains an unexpected reparse point' }
        $running = @(Get-Process | Where-Object { try { $_.Path -and $_.Path.StartsWith($resolved + '\', [StringComparison]::OrdinalIgnoreCase) } catch { $false } })
        if ($running.Count) { throw 'A packaging test process is still running' }
        Remove-Item -LiteralPath $resolved -Recurse -ErrorAction Stop
    }
}

Write-Host '=== script packaging: all checks passed ==='
