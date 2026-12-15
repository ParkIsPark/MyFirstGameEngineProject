<#
.SYNOPSIS
    Freeze the engine into this project (linked -> packaged mode).

    Reads EngineRoot.props next to this script, copies the engine sources
    from <EngineRootDir> into the project folder, then rewrites
    EngineRoot.props so the build uses the local copies instead.

    Re-running on an already-packaged project prints a message and exits.
#>

[CmdletBinding()]
param(
    [string]$ProjectDir = '',
    [switch]$ScriptManifestOnly
)

$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($ProjectDir)) { $ProjectDir = $PSScriptRoot }
$ProjectDir = [System.IO.Path]::GetFullPath($ProjectDir)
$PropsPath  = Join-Path $ProjectDir 'EngineRoot.props'

function Test-PathContainsReparsePoint([string]$Path, [string]$StopRoot) {
    $current = [System.IO.Path]::GetFullPath($Path).TrimEnd('\', '/')
    $stop = [System.IO.Path]::GetFullPath($StopRoot).TrimEnd('\', '/')
    while ($true) {
        if (-not $current.StartsWith($stop, [StringComparison]::OrdinalIgnoreCase)) { return $true }
        $item = Get-Item -LiteralPath $current -Force -ErrorAction Stop
        if (($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) { return $true }
        if ($current.Equals($stop, [StringComparison]::OrdinalIgnoreCase)) { return $false }
        $parent = [System.IO.Directory]::GetParent($current)
        if ($null -eq $parent) { return $true }
        $current = $parent.FullName.TrimEnd('\', '/')
    }
}

function Get-ProjectScriptManifest([string]$Root) {
    $items = [System.Collections.Generic.List[string]]::new()
    $rootFull = [System.IO.Path]::GetFullPath($Root).TrimEnd('\', '/')
    $scriptsRoot = Join-Path $Root 'Content\Scripts'
    if ((Test-Path -LiteralPath $scriptsRoot -PathType Container) -and
        -not (Test-PathContainsReparsePoint $scriptsRoot $rootFull)) {
        foreach ($file in Get-ChildItem -LiteralPath $scriptsRoot -Recurse -File) {
            if ($file.Extension -ine '.lua') { continue }
            if (Test-PathContainsReparsePoint $file.FullName $scriptsRoot) { continue }
            $fileFull = [System.IO.Path]::GetFullPath($file.FullName)
            $relative = $fileFull.Substring($rootFull.Length).TrimStart('\', '/').Replace('\', '/')
            $items.Add($relative)
        }
    }
    $manifest = $items.ToArray()
    [Array]::Sort($manifest, [StringComparer]::Ordinal)
    return $manifest
}

function Copy-SafePackageTree([string]$Source, [string]$Destination, [string]$Boundary, [bool]$ExcludeEditorShaders = $false) {
    if (-not (Test-Path -LiteralPath $Source -PathType Container)) { return }
    if (Test-PathContainsReparsePoint $Source $Boundary) { return }
    $root = Get-Item -LiteralPath $Source -Force
    if (($root.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { return }
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    foreach ($entry in Get-ChildItem -LiteralPath $Source -Force) {
        if (($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 -or $entry.Name -eq '__pie.world' -or ($ExcludeEditorShaders -and $entry.Name -like 'EditorGrid.*.spv')) { continue }
        $dest = Join-Path $Destination $entry.Name
        if ($entry.PSIsContainer) { Copy-SafePackageTree $entry.FullName $dest $Boundary $ExcludeEditorShaders }
        else { Copy-Item -LiteralPath $entry.FullName -Destination $dest }
    }
}

function Get-GameImports([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    function Read16([int]$Offset) { if ($Offset -lt 0 -or $Offset + 2 -gt $bytes.Length) { throw 'Invalid Game executable.' }; return [BitConverter]::ToUInt16($bytes,$Offset) }
    function Read32([int]$Offset) { if ($Offset -lt 0 -or $Offset + 4 -gt $bytes.Length) { throw 'Invalid Game executable.' }; return [BitConverter]::ToUInt32($bytes,$Offset) }
    if ((Read16 0) -ne 0x5a4d) { throw 'Invalid Game executable.' }
    $pe = [int](Read32 0x3c); if ((Read32 $pe) -ne 0x4550) { throw 'Invalid Game executable.' }
    $sections = Read16 ($pe+6); $optionalSize = Read16 ($pe+20); $optional = $pe+24
    $magic = Read16 $optional
    $directory = if ($magic -eq 0x10b) { $optional+96 } elseif ($magic -eq 0x20b) { $optional+112 } else { throw 'Invalid Game executable.' }
    $importRva = Read32 ($directory+8)
    $delayRva = if ($optionalSize -ge ($directory-$optional+14*8)) { Read32 ($directory+13*8) } else { 0 }
    $sectionOffset=$optional+$optionalSize
    function ResolveRva([uint32]$Rva) {
        for($i=0;$i -lt $sections;$i++) {
            $base=$sectionOffset+40*$i; $virtualSize=Read32 ($base+8); $start=Read32 ($base+12); $rawSize=Read32 ($base+16); $raw=Read32 ($base+20)
            if($Rva -ge $start -and [uint64]$Rva -lt ([uint64]$start+[Math]::Max($virtualSize,$rawSize))) {
                $relative=[uint64]$Rva-$start; if($relative -ge $rawSize) { break }; return [int]($raw+$relative)
            }
        }
        throw 'Invalid Game import table.'
    }
    $imports=[Collections.Generic.List[string]]::new()
    function ReadImportName([uint32]$nameRva) {
        $nameOffset=ResolveRva $nameRva; $end=$nameOffset
        while($end -lt $bytes.Length -and $bytes[$end] -ne 0) { $end++ }
        if($end -eq $bytes.Length) { throw 'Invalid Game import name.' }
        $name=[Text.Encoding]::ASCII.GetString($bytes,$nameOffset,$end-$nameOffset)
        if ($name -notmatch '^[A-Za-z0-9_.-]+\.dll$') { throw 'Invalid Game import name.' }
        $imports.Add($name)
    }
    if ($importRva) {
        $offset=ResolveRva $importRva
        while($true) { $nameRva=Read32 ($offset+12); if(!$nameRva) { break }; ReadImportName $nameRva; $offset+=20 }
    }
    if ($delayRva) {
        $offset=ResolveRva $delayRva
        while($true) {
            $attributes=Read32 $offset; $nameRva=Read32 ($offset+4)
            if (!$attributes -and !$nameRva) { break }
            if (($attributes -band 1) -eq 0 -or !$nameRva) { throw 'Invalid Game delay import table.' }
            ReadImportName $nameRva; $offset+=32
        }
    }
    return $imports.ToArray()
}

function Test-SystemImport([string]$Name) {
    if($Name -match '^(api-ms-win-|ext-ms-win-)') { return $true }
    # Game is Win32: check the 32-bit system directory on a 64-bit OS.
    $system=if([Environment]::Is64BitOperatingSystem) { Join-Path $env:WINDIR 'SysWOW64' } else { Join-Path $env:WINDIR 'System32' }
    return Test-Path -LiteralPath (Join-Path $system $Name) -PathType Leaf
}
function Find-VCRedist([string]$Name) {
    $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if(Test-Path -LiteralPath $vswhere -PathType Leaf) {
        $installations=@(& $vswhere -all -products '*' -property installationPath)
        foreach($installation in $installations) {
            $root=Join-Path $installation 'VC/Redist/MSVC'
            if(-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
            $versions=@(Get-ChildItem -LiteralPath $root -Directory | Where-Object { $_.Name -match '^\d+(\.\d+)+$' } | Sort-Object { [version]$_.Name } -Descending)
            foreach($version in $versions) {
                $x86=Join-Path $version.FullName 'x86'; if(-not (Test-Path -LiteralPath $x86 -PathType Container)) { continue }
                foreach($crt in @(Get-ChildItem -LiteralPath $x86 -Directory -Filter 'Microsoft.VC*.CRT')) {
                    $candidate=Join-Path $crt.FullName $Name
                    if(Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
                }
            }
        }
    }
    throw "Required x86 Visual C++ redistributable $Name not found in project bin or an installed Visual Studio CRT; install the x86 redistributable build tools or supply a licensed app-local copy."
}
function Get-GameRuntimeClosure([string]$Game,[string]$Root) {
    $pending=[Collections.Generic.Queue[string]]::new(); $pending.Enqueue($Game)
    $seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $result=[Collections.Generic.List[string]]::new()
    while($pending.Count) {
        $image=$pending.Dequeue()
        foreach($name in @(Get-GameImports $image)) {
            $dll=Join-Path $Root "bin/$name"
            $vcRuntime=$name -match '^(msvcp|vcruntime|concrt|vccorlib)[a-z0-9_]*\.dll$'
            # UCRT and its API sets are a Windows prerequisite, not VC CRT DLLs.
            if($name -match '^api-ms-win-crt-') { continue }
            if($name -ieq 'ucrtbase.dll') { if(Test-SystemImport $name) { continue }; throw 'Windows UCRT prerequisite is unavailable.' }
            if(!$vcRuntime -and (Test-SystemImport $name)) { continue }
            if(-not $seen.Add($name)) { continue }
            if(Test-Path -LiteralPath $dll -PathType Leaf) {
                if(Test-PathContainsReparsePoint $dll $Root) { throw "Required Game runtime DLL unsafe: $name" }
            } elseif($vcRuntime) { $dll=Find-VCRedist $name }
            else { throw "Required Game runtime DLL missing or unsafe: $name" }
            $result.Add($dll); $pending.Enqueue($dll)
        }
    }
    return $result.ToArray()
}
function Assert-GameShaders([string]$Root) {
    $manifest=Join-Path $Root 'Shaders/Vulkan/manifest.json'
    if (-not (Test-Path -LiteralPath $manifest -PathType Leaf) -or (Test-PathContainsReparsePoint $manifest $Root)) { throw 'Vulkan shader manifest missing or unsafe.' }
    $data=Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    if (-not $data.shaders) { throw 'Vulkan shader manifest is empty.' }
    $digestFile=Join-Path $Root 'bin/Shaders/shader-digests.json'
    if(-not (Test-Path -LiteralPath $digestFile -PathType Leaf) -or (Test-PathContainsReparsePoint $digestFile $Root)) { throw 'Vulkan shader build digests missing or unsafe.' }
    $digests=Get-Content -LiteralPath $digestFile -Raw | ConvertFrom-Json
    $byName=@{}; foreach($digest in $digests) { if($byName.ContainsKey($digest.name)) { throw 'Duplicate Vulkan shader digest.' }; $byName[$digest.name]=$digest.sha256 }
    $validated = [Collections.Generic.List[string]]::new()
    foreach($shader in $data.shaders) {
        if($shader.name -eq 'EditorGrid') { continue }
        if($shader.name -notmatch '^[A-Za-z0-9_]+$' -or -not $shader.permutations) { throw 'Invalid Vulkan shader manifest.' }
        $stages=@(if($shader.stages) { $shader.stages } else { 'vert'; 'frag' })
        foreach($permutation in $shader.permutations) { foreach($stage in $stages) {
            if($stage -notmatch '^(vert|frag|geom|tesc|tese|comp)$' -or "$($permutation.id)" -notmatch '^\d+$') { throw 'Invalid Vulkan shader manifest.' }
            $name="$($shader.name).p$($permutation.id).$stage.spv"; $file=Join-Path $Root "bin/Shaders/$name"
            if(-not (Test-Path -LiteralPath $file -PathType Leaf) -or (Test-PathContainsReparsePoint $file $Root)) { throw "Required Vulkan shader missing or unsafe: $name" }
            $bytes=[IO.File]::ReadAllBytes($file)
            if($bytes.Length -lt 20 -or $bytes.Length%4 -ne 0 -or [BitConverter]::ToUInt32($bytes,0) -ne 0x07230203 -or !$byName.ContainsKey($name) -or (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $byName[$name]) { throw "Invalid Vulkan shader or build digest: $name" }
            $validated.Add($file)
        } }
    }
    return $validated.ToArray()
}

function Publish-GamePackage([string]$Root) {
    $manifests = @(Get-ChildItem -LiteralPath $Root -Filter '*.proj' -File)
    if ($manifests.Count -ne 1) { Write-Host '  Game package skipped: expected one project manifest.'; return }
    $projectName = $manifests[0].BaseName
    $game = Join-Path $Root "bin/$projectName-Game.exe"
    if (-not (Test-Path -LiteralPath $game -PathType Leaf)) { Write-Host '  Game package skipped: build Game first.'; return }
    if ((Test-PathContainsReparsePoint $game $Root) -or (Test-PathContainsReparsePoint $manifests[0].FullName $Root)) { throw 'Game package input contains a reparse point.' }
    $runtimeDlls=@(Get-GameRuntimeClosure $game $Root)
    $validatedShaders=@(Assert-GameShaders $Root)
    # A fresh directory avoids deleting or mixing any earlier delivery or user files.
    $output = Join-Path $Root ('GamePackage-' + [Guid]::NewGuid().ToString('N'))
    $bin = Join-Path $output 'bin'
    New-Item -ItemType Directory -Path $bin -Force | Out-Null
    Copy-Item -LiteralPath $game -Destination $bin
    foreach ($dll in $runtimeDlls) { Copy-Item -LiteralPath $dll -Destination $bin }
    $shaderDestination=Join-Path $bin 'Shaders'
    New-Item -ItemType Directory -Path $shaderDestination -Force | Out-Null
    foreach($shaderFile in $validatedShaders) { Copy-Item -LiteralPath $shaderFile -Destination $shaderDestination }
    Copy-SafePackageTree (Join-Path $Root 'Engine/Content') (Join-Path $output 'Engine/Content') $Root
    Copy-SafePackageTree (Join-Path $Root 'Content') (Join-Path $output 'Content') $Root
    Copy-SafePackageTree (Join-Path $Root 'Setting') (Join-Path $output 'Setting') $Root
    $gameSettings = Join-Path $Root 'Config/GameSettings.ini'
    if ((Test-Path -LiteralPath $gameSettings -PathType Leaf) -and -not (Test-PathContainsReparsePoint $gameSettings $Root)) {
        New-Item -ItemType Directory -Path (Join-Path $output 'Config') -Force | Out-Null
        Copy-Item -LiteralPath $gameSettings -Destination (Join-Path $output 'Config/GameSettings.ini')
    }
    Copy-Item -LiteralPath $manifests[0].FullName -Destination $output
    $launcher = "@echo off`r`ncd /d `"%~dp0`"`r`n`"bin\$projectName-Game.exe`" %*`r`n"
    [IO.File]::WriteAllText((Join-Path $output 'RunGame.bat'), $launcher, [Text.Encoding]::ASCII)
    Write-Host "  Game output: $output"
}

$scriptManifest = @(Get-ProjectScriptManifest $ProjectDir)
if ($ScriptManifestOnly) {
    $scriptManifest | Write-Output
    return
}

Write-Host ''
Write-Host '  Package - freeze engine into this project' -ForegroundColor Cyan
Write-Host '  =========================================' -ForegroundColor Cyan
Write-Host ''

if (-not (Test-Path -LiteralPath $PropsPath)) {
    Write-Host "  EngineRoot.props not found at:" -ForegroundColor Red
    Write-Host "    $PropsPath"                    -ForegroundColor Red
    Write-Host ''
    exit 1
}

# ── Read current EngineRootDir from the .props ────────────────────────────────
[xml]$xml = Get-Content -LiteralPath $PropsPath -Raw -Encoding UTF8
$node = $xml.SelectSingleNode("//*[local-name()='EngineRootDir']")
if (-not $node) {
    Write-Host "  EngineRoot.props is malformed (no <EngineRootDir>)." -ForegroundColor Red
    exit 1
}
$current = $node.'#text'

# The manifest is project-owned metadata, so refresh it even when the engine is
# already frozen and the engine-copy phase is a no-op.
$manifestPath = Join-Path $ProjectDir 'ScriptManifest.txt'
[System.IO.File]::WriteAllLines($manifestPath, $scriptManifest, [System.Text.UTF8Encoding]::new($false))
Write-Host "  Lua scripts:   $($scriptManifest.Count)  (ScriptManifest.txt)" -ForegroundColor DarkGray
foreach ($script in $scriptManifest) { Write-Host "    $script" -ForegroundColor DarkGray }
Write-Host ''

# Already packaged? (literal "$(SolutionDir)")
if ($current -match '^\s*\$\(SolutionDir\)\s*$') {
    Write-Host '  Engine is already local.' -ForegroundColor Green
    Publish-GamePackage $ProjectDir
    Write-Host ''
    exit 0
}

$EngineRoot = $current.TrimEnd('\','/')
if (-not (Test-Path -LiteralPath $EngineRoot)) {
    Write-Host "  EngineRootDir points at a missing path:" -ForegroundColor Red
    Write-Host "    $EngineRoot"                            -ForegroundColor Red
    Write-Host '  Edit EngineRoot.props to point at the engine repo, or re-run GenerateProject.bat.' -ForegroundColor Yellow
    exit 1
}

Write-Host "  Engine source: $EngineRoot" -ForegroundColor DarkGray
Write-Host "  Project:       $ProjectDir" -ForegroundColor DarkGray
Write-Host ''

# ── Copy engine sources ───────────────────────────────────────────────────────
Write-Host '  Copying engine sources...' -ForegroundColor Yellow

$folders = @('Engine', 'ThirdParty', 'include', 'lib')
foreach ($folder in $folders) {
    $src = Join-Path $EngineRoot $folder
    if (-not (Test-Path -LiteralPath $src)) {
        Write-Host "    skip $folder\  (not found in engine repo)" -ForegroundColor DarkGray
        continue
    }
    Write-Host "    copy $folder\" -ForegroundColor DarkGray
    Copy-Item -LiteralPath $src -Destination (Join-Path $ProjectDir $folder) -Recurse -Force
}

# Linked projects can read runtime fonts from ENGINE_ROOT_DIR. Freeze them with the game.
$fontSource = Join-Path $EngineRoot 'Content/Engine/Fonts'
$fontDestination = Join-Path $ProjectDir 'Content/Engine/Fonts'
if (Test-Path -LiteralPath $fontSource -PathType Container) {
    $parent = $fontDestination
    while (-not (Test-Path -LiteralPath $parent)) { $parent = Split-Path -Parent $parent }
    if (Test-PathContainsReparsePoint $parent $ProjectDir) { throw 'Runtime font destination contains a reparse point.' }
    foreach ($font in @('Inter-Regular.ttf','Inter-OFL.txt')) {
        $src = Join-Path $fontSource $font
        $dst = Join-Path $fontDestination $font
        if ((Test-Path -LiteralPath $src -PathType Leaf) -and -not (Test-PathContainsReparsePoint $src $EngineRoot) -and
            -not (Test-Path -LiteralPath $dst)) {
            New-Item -ItemType Directory -Path $fontDestination -Force | Out-Null
            Copy-Item -LiteralPath $src -Destination $dst
        }
    }
}

# The shader build hook and its inputs must remain available in a frozen project.
$shaderSource = Join-Path $EngineRoot 'Shaders/Vulkan'
if (Test-Path -LiteralPath $shaderSource) {
    $shaderParent = Join-Path $ProjectDir 'Shaders'
    New-Item -ItemType Directory -Path $shaderParent -Force | Out-Null
    Copy-Item -LiteralPath $shaderSource -Destination $shaderParent -Recurse -Force
}
$scriptsDst = Join-Path $ProjectDir 'Scripts'
New-Item -ItemType Directory -Path $scriptsDst -Force | Out-Null
foreach ($script in @('CompileVulkanShaders.ps1', 'RemapVulkanBindings.cpp')) {
    $source = Join-Path $EngineRoot "Scripts/$script"
    if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination $scriptsDst -Force }
}
# Runtime DLLs - refresh in case the engine added new ones since generation.
$binSrc = Join-Path $EngineRoot 'bin'
if (Test-Path -LiteralPath $binSrc) {
    $binDst = Join-Path $ProjectDir 'bin'
    if (-not (Test-Path -LiteralPath $binDst)) { New-Item -ItemType Directory -Path $binDst | Out-Null }
    Write-Host '    copy bin\*.dll' -ForegroundColor DarkGray
    foreach ($dll in Get-ChildItem -LiteralPath $binSrc -Filter '*.dll' -File | Where-Object { $_.Name -ne 'Engine.dll' }) {
        Copy-Item -LiteralPath $dll.FullName -Destination $binDst -Force
    }
}

# Include the engine project and rebase the generated solution for frozen builds.
$engineProject = Join-Path $EngineRoot 'Engine.vcxproj'
if (Test-Path -LiteralPath $engineProject) {
    Copy-Item -LiteralPath $engineProject -Destination $ProjectDir -Force
    foreach ($sln in Get-ChildItem -LiteralPath $ProjectDir -Filter '*.sln' -File) {
        $content = [IO.File]::ReadAllText($sln.FullName)
        $content = $content.Replace((Join-Path $EngineRoot 'Engine.vcxproj'), 'Engine.vcxproj')
        [IO.File]::WriteAllText($sln.FullName, $content, [Text.UTF8Encoding]::new($false))
    }
}

# OpenglViewer.props - the shared compile-flag sheet.
$propsSrc = Join-Path $EngineRoot 'OpenglViewer.props'
if (Test-Path -LiteralPath $propsSrc) {
    Write-Host '    copy OpenglViewer.props' -ForegroundColor DarkGray
    Copy-Item -LiteralPath $propsSrc -Destination $ProjectDir -Force
}

# ── Rewrite EngineRoot.props (point at $(SolutionDir)) ────────────────────────
Write-Host '  Rewriting EngineRoot.props...' -ForegroundColor Yellow

$newProps = @'
<?xml version="1.0" encoding="utf-8"?>
<!--
    EngineRoot.props - packaged mode.
    Engine sources are copied alongside this project; the build resolves
    every $(EngineRootDir)... path through $(SolutionDir). Self-contained.
-->
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup Label="UserMacros">
    <EngineRootDir>$(SolutionDir)</EngineRootDir>
  </PropertyGroup>
  <ItemGroup>
    <BuildMacro Include="EngineRootDir">
      <Value>$(EngineRootDir)</Value>
    </BuildMacro>
  </ItemGroup>
</Project>
'@

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($PropsPath, $newProps, $utf8NoBom)

Write-Host ''
Publish-GamePackage $ProjectDir
Write-Host '  Done. Project is now self-contained.' -ForegroundColor Green
Write-Host '  Build Editor|Win32 or Game|Win32; bin\<Project>-Editor.exe and bin\<Project>-Game.exe stay separate.'
Write-Host ''
