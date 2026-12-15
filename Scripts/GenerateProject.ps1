<#
.SYNOPSIS
    Create a new project that REFERENCES this engine by path (linked mode) so
    engine edits propagate immediately. Run Package.bat inside the project to
    freeze the engine in for submission.

    Generated layout (Unreal-ish):
        <name>/
          <name>.sln  <name>.vcxproj  <name>.vcxproj.filters
          <name>.proj            (manifest: ProjectName/EngineVersion)
          EngineRoot.props       (absolute path to this engine repo)
          Package.bat Package.ps1
          main.cpp               (Game entry point)
          Source/                (game module source)
          Launcher/              (Editor entry point)
          Setting/DefaultEngine.ini DefaultGame.ini DefaultInput.ini
          Content/DefaultWorld.world   (starter world)
          bin/  *.dll                  (runtime DLLs)

    Configurations: Editor|Win32 (ImGui editor) and Game|Win32 (GAME_BUILD ->
    standalone game). Build bin\<name>-Editor.exe and bin\<name>-Game.exe.

.PARAMETER Parent
    Parent folder for the new project. If omitted, a GUI folder picker is shown.
.PARAMETER Name
    Project name. If omitted, a GUI input box is shown. Passing both Parent and
    Name runs fully headless (no dialogs) -- used for scripted/CI generation.
#>

[CmdletBinding()]
param(
    [string]$Parent = '',
    [string]$Name   = ''
)

$ErrorActionPreference = 'Stop'

$EngineRoot  = Split-Path -Parent $PSScriptRoot
$TemplateDir = Join-Path $EngineRoot 'Template'
$Headless    = ($Parent -ne '' -and $Name -ne '')

function Fail($msg) {
    if ($Headless) { Write-Error $msg }
    else {
        Add-Type -AssemblyName System.Windows.Forms
        [System.Windows.Forms.MessageBox]::Show($msg, 'Project Generator', 'OK', 'Error') | Out-Null
    }
    exit 1
}

if (-not (Test-Path (Join-Path $TemplateDir 'Template.vcxproj'))) {
    Fail "Cannot find Template\Template.vcxproj at: $TemplateDir"
}

# ── [1/4] parent folder ───────────────────────────────────────────────────────
if (-not $Headless) {
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName Microsoft.VisualBasic
    Write-Host '  [1/4] Choose a parent folder...' -ForegroundColor Yellow
    $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
    $dialog.Description = 'Select a parent folder; a sub-folder is created for your project.'
    $dialog.ShowNewFolderButton = $true
    $dialog.SelectedPath = [Environment]::GetFolderPath('Desktop')
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { Write-Host '  Cancelled.'; return }
    $Parent = $dialog.SelectedPath
}

# ── [2/4] project name ────────────────────────────────────────────────────────
if (-not $Headless) {
    Write-Host '  [2/4] Enter a project name...' -ForegroundColor Yellow
    $Name = [Microsoft.VisualBasic.Interaction]::InputBox(
        "Project name (letters/digits/underscore, not starting with a digit).",
        'Project name', 'MyProject')
    if ([string]::IsNullOrWhiteSpace($Name)) { Write-Host '  Cancelled.'; return }
}

$Name = $Name.Trim()
if ($Name -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') { Fail "Invalid project name: '$Name'" }
if ($Name -ieq 'Engine') { Fail "Reserved project name: '$Name'" }
if (-not (Test-Path $Parent)) { Fail "Parent folder does not exist: $Parent" }

$dest = Join-Path $Parent $Name
if (Test-Path $dest) { Fail "Destination already exists: $dest" }

Write-Host "  Generating '$Name' -> $dest" -ForegroundColor Cyan

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
function WriteText($path, $text) { [System.IO.File]::WriteAllText($path, $text, $utf8NoBom) }

# ── [3/4] folders + files ─────────────────────────────────────────────────────
New-Item -ItemType Directory -Path $dest | Out-Null
foreach ($sub in @('Setting', 'Content', 'bin')) {
    New-Item -ItemType Directory -Path (Join-Path $dest $sub) | Out-Null
}
WriteText (Join-Path $dest '.gitignore') @'
Config/EditorSnap.ini
Config/EditorRecentWorlds.txt
Config/DeveloperSettings.ini
bin/
Intermediate/
*HotReload*
Saved/
'@

# runtime DLLs
$binSrc = Join-Path $EngineRoot 'bin'
if (Test-Path $binSrc) {
    Get-ChildItem -Path $binSrc -Filter '*.dll' -File | Copy-Item -Destination (Join-Path $dest 'bin') -Force
}

# EngineRoot.props (linked: absolute path back to this repo)
$engineRootForProps = $EngineRoot
if (-not $engineRootForProps.EndsWith('\')) { $engineRootForProps += '\' }
$propsXml = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup Label="UserMacros">
    <EngineRootDir>$engineRootForProps</EngineRootDir>
  </PropertyGroup>
  <ItemGroup>
    <BuildMacro Include="EngineRootDir">
      <Value>`$(EngineRootDir)</Value>
    </BuildMacro>
  </ItemGroup>
</Project>
"@
WriteText (Join-Path $dest 'EngineRoot.props') $propsXml

# .vcxproj (patch GUID + RootNamespace)
$projGuid     = [System.Guid]::NewGuid().ToString().ToUpper()
$slnGuid      = [System.Guid]::NewGuid().ToString().ToUpper()
$projTypeGuid = '8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942'

$vcx = (Get-Content (Join-Path $TemplateDir 'Template.vcxproj') -Raw -Encoding UTF8) `
    -replace 'AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE', $projGuid `
    -replace '<RootNamespace>Template</RootNamespace>', "<RootNamespace>$Name</RootNamespace>"
WriteText (Join-Path $dest "$Name.vcxproj") $vcx

Copy-Item (Join-Path $TemplateDir 'Template.vcxproj.filters') (Join-Path $dest "$Name.vcxproj.filters")

# main.cpp (substitute project name)
$main = (Get-Content (Join-Path $TemplateDir 'main.cpp') -Raw -Encoding UTF8) `
    -replace '__PROJECT_NAME__', $Name
WriteText (Join-Path $dest 'main.cpp') $main

# Game module and launcher sources
Copy-Item (Join-Path $TemplateDir 'Source') -Destination $dest -Recurse
New-Item -ItemType Directory -Path (Join-Path $dest 'Launcher') | Out-Null
Copy-Item (Join-Path $TemplateDir 'Launcher/main.cpp') (Join-Path $dest 'Launcher/main.cpp')
$launcherGuid = [System.Guid]::NewGuid().ToString().ToUpper()
$engineGuid = 'E461E0E5-1A4F-4F2C-9C7A-7B0E7E1C0001'
$launcher = (Get-Content (Join-Path $TemplateDir 'Launcher/Launcher.vcxproj') -Raw -Encoding UTF8) `
    -replace 'BBBBBBBB-CCCC-DDDD-EEEE-FFFFFFFFFFFF', $launcherGuid `
    -replace '__PROJECT_NAME__', $Name
WriteText (Join-Path $dest "$Name`Launcher.vcxproj") $launcher
Copy-Item (Join-Path $EngineRoot 'OpenglViewer.props') (Join-Path $dest 'OpenglViewer.props')

# Setting\*.ini (copy templates)
$settingSrc = Join-Path $TemplateDir 'Setting'
if (Test-Path $settingSrc) {
    Get-ChildItem -Path $settingSrc -Filter '*.ini' -File | Copy-Item -Destination (Join-Path $dest 'Setting') -Force
}

# <name>.proj manifest
WriteText (Join-Path $dest "$Name.proj") "ProjectName = $Name`nEngineVersion = 1.0`n"
WriteText (Join-Path $dest 'Project.ini') "[Project]`nName = $Name`n"

# Package.bat / .ps1
Copy-Item (Join-Path $TemplateDir 'Package.bat') (Join-Path $dest 'Package.bat')
Copy-Item (Join-Path $TemplateDir 'Package.ps1') (Join-Path $dest 'Package.ps1')

# Content\DefaultWorld.world (starter: a sphere + a point light)
$world = @'
WorldFormat = 3

[World]
ShadingModel = 2
FloorEnabled = 0
FloorY = -2.5
Gravity = 0 -9.8 0

[RenderFeatures]
HardwareRaster = 1
RayTracing = 0
RayTracedShadows = 1
RayTracedGI = 1
RayTracedReflections = 1

[Camera]
Position = 0 1 6
Yaw = 0
Pitch = -5
Fov = 60

[Actor]
Type = Actor
Name = Sphere
Loc = 0 1 0
Rot = 0 0 0
Scale = 1 1 1
  [Component]
Type = Scene
Root = 1
MeshSlot = 0
PhysicsSlot = 0
LightSlot = 0
ParentComponent = -1
Enabled = 1
Name = DefaultSceneRoot
Loc = 0 1 0
Rot = 0 0 0
Scale = 1 1 1
  [Component]
Type = Mesh
Root = 0
MeshSlot = 1
PhysicsSlot = 0
LightSlot = 0
ParentComponent = 0
Name =
Loc = 0 0 0
Rot = 0 0 0
Scale = 1 1 1
Mesh = Sphere 1.5 28 14
HasMatOverride = 1
baseColor = 0.5 0.6 0.9
metallic = 0
roughness = 0.242535625
ao = 1
microOcclusion = 1
emissive = 0 0 0
baseColorTex =
normalTex =
ormTex =
emissiveTex =
wrap = 0
uvTiling = 1 1

[Actor]
Type = Light
Name = PointLight
Loc = 4 5 3
Rot = 0 0 0
Scale = 1 1 1
  [Component]
Type = Scene
Root = 1
MeshSlot = 0
PhysicsSlot = 0
LightSlot = 0
ParentComponent = -1
Enabled = 1
Name = DefaultSceneRoot
Loc = 4 5 3
Rot = 0 0 0
Scale = 1 1 1
  [Component]
Type = PointLight
Root = 0
MeshSlot = 0
PhysicsSlot = 0
LightSlot = 1
ParentComponent = 0
Name =
Loc = 0 0 0
Rot = 0 0 0
Scale = 1 1 1
LightColor = 1 1 1
LightIntensity = 1 1 1
'@
WriteText (Join-Path $dest 'Content\DefaultWorld.world') $world

# Content\Scripts ships from the template as project-owned source/data. Keep
# nested paths intact so the editor and packaging manifest see the same assets.
$templateScripts = Join-Path $TemplateDir 'Content\Scripts'
if (Test-Path -LiteralPath $templateScripts -PathType Container) {
    Copy-Item -LiteralPath $templateScripts -Destination (Join-Path $dest 'Content') -Recurse
}
$sampleScripts = Join-Path $dest 'Content\Scripts\Samples'
New-Item -ItemType Directory -Path $sampleScripts -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $EngineRoot 'Content\Scripts\Samples\Spinner.lua') -Destination $sampleScripts

# ── [4/4] .sln (Editor|Win32 + Game|Win32) ────────────────────────────────────
$slnLines = @(
    'Microsoft Visual Studio Solution File, Format Version 12.00'
    '# Visual Studio Version 17'
    'VisualStudioVersion = 17.0.31903.59'
    'MinimumVisualStudioVersion = 10.0.40219.1'
    "Project(`"{$projTypeGuid}`") = `"$Name`", `"$Name.vcxproj`", `"{$projGuid}`""
    "`tProjectSection(ProjectDependencies) = postProject"
    "`t`t{$engineGuid} = {$engineGuid}"
    "`tEndProjectSection"
    'EndProject'
    "Project(`"{$projTypeGuid}`") = `"Engine`", `"$EngineRoot\Engine.vcxproj`", `"{$engineGuid}`""
    'EndProject'
    "Project(`"{$projTypeGuid}`") = `"$Name`Launcher`", `"$Name`Launcher.vcxproj`", `"{$launcherGuid}`""
    "`tProjectSection(ProjectDependencies) = postProject"
    "`t`t{$engineGuid} = {$engineGuid}"
    "`tEndProjectSection"
    'EndProject'
    'Global'
    "`tGlobalSection(SolutionConfigurationPlatforms) = preSolution"
    "`t`tEditor|Win32 = Editor|Win32"
    "`t`tGame|Win32 = Game|Win32"
    "`tEndGlobalSection"
    "`tGlobalSection(ProjectConfigurationPlatforms) = postSolution"
    "`t`t{$engineGuid}.Editor|Win32.ActiveCfg = EditorDLL|Win32"
    "`t`t{$engineGuid}.Editor|Win32.Build.0 = EditorDLL|Win32"
    "`t`t{$engineGuid}.Game|Win32.ActiveCfg = GameStatic|Win32"
    "`t`t{$engineGuid}.Game|Win32.Build.0 = GameStatic|Win32"
    "`t`t{$launcherGuid}.Editor|Win32.ActiveCfg = Editor|Win32"
    "`t`t{$launcherGuid}.Editor|Win32.Build.0 = Editor|Win32"
    "`t`t{$launcherGuid}.Game|Win32.ActiveCfg = Editor|Win32"
    "`t`t{$projGuid}.Editor|Win32.ActiveCfg = Editor|Win32"
    "`t`t{$projGuid}.Editor|Win32.Build.0 = Editor|Win32"
    "`t`t{$projGuid}.Game|Win32.ActiveCfg = Game|Win32"
    "`t`t{$projGuid}.Game|Win32.Build.0 = Game|Win32"
    "`tEndGlobalSection"
    "`tGlobalSection(SolutionProperties) = preSolution"
    "`t`tHideSolutionNode = FALSE"
    "`tEndGlobalSection"
    "`tGlobalSection(ExtensibilityGlobals) = postSolution"
    "`t`tSolutionGuid = {$slnGuid}"
    "`tEndGlobalSection"
    'EndGlobal'
)
[System.IO.File]::WriteAllLines((Join-Path $dest "$Name.sln"), $slnLines, $utf8NoBom)

Write-Host "  Done: $dest" -ForegroundColor Green
Write-Host "    $Name.sln  ($Name.vcxproj: Editor|Win32, Game|Win32)"
Write-Host "    Outputs: bin\$Name-Editor.exe and bin\$Name-Game.exe (independent incremental builds)"
Write-Host '    main.cpp  Setting\*.ini  Content\DefaultWorld.world  bin\*.dll'

if (-not $Headless) {
    Add-Type -AssemblyName System.Windows.Forms
    $open = [System.Windows.Forms.MessageBox]::Show(
        "Project created (linked mode):`n$dest`n`nOpen $Name.sln now?",
        'Project Generator', 'YesNo', 'Information')
    if ($open -eq [System.Windows.Forms.DialogResult]::Yes) { Start-Process (Join-Path $dest "$Name.sln") }
}
