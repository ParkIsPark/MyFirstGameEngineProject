<# Run with the build, editor and GPU agent-bus locks held. ScratchParent must
   be the disposable Common/Test directory. Evidence stays in %TEMP%. #>
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$ScratchParent,
    [string]$EvidencePrefix = (Join-Path $env:TEMP ('m5-reload-' + [Guid]::NewGuid().ToString('N'))),
    [switch]$VariantsOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$parent = (Resolve-Path -LiteralPath $ScratchParent).Path.TrimEnd('\')
$project = 'M5Stress_' + [Guid]::NewGuid().ToString('N').Substring(0, 12)
$scratch = Join-Path $parent $project
if (Test-Path -LiteralPath $scratch) { throw "Scratch already exists: $scratch" }
$msbuild = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $msbuild)) { throw 'vswhere.exe not found' }
$msbuild = @(& $msbuild -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe') | Select-Object -First 1
if (!$msbuild -or !(Test-Path -LiteralPath $msbuild)) { throw 'MSBuild not found' }
$oldCl = $env:_CL_; $oldLayer = $env:VK_LAYER_PATH; $oldAddLayer = $env:VK_ADD_LAYER_PATH
$created = $false; $pushed = $false
function Invoke-Logged([string]$program, [string[]]$arguments, [string]$log) {
    $previous = $ErrorActionPreference
    try {
        $script:ErrorActionPreference = 'Continue'
        & $program @arguments *> $log
        $code = $LASTEXITCODE
    } finally { $script:ErrorActionPreference = $previous }
    if ($code -ne 0) { Get-Content -LiteralPath $log -Tail 30; throw "$program failed ($code); see $log" }
}
try {
    $created = $true # this exact path was verified absent above
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'Scripts/GenerateProject.ps1') -Parent $parent -Name $project
    if ($LASTEXITCODE -ne 0) { throw 'Project generation failed' }
    Push-Location -LiteralPath $scratch; $pushed = $true
    $env:_CL_ = '/FS'
    $sourcePath = (Resolve-Path -LiteralPath 'Source/SampleRotator.cpp').Path
    Copy-Item -LiteralPath (Join-Path $root 'Test/M5ReloadStressFixtures/VariantA.cpp') -Destination $sourcePath -Force
    Invoke-Logged $msbuild @("$project.sln",'/m:1','/nr:false','/p:Configuration=Editor','/p:Platform=Win32','/v:minimal') "$EvidencePrefix-build.log"
    $editor = Join-Path $scratch "bin/$project-Editor.exe"
    if (-not $VariantsOnly) { Invoke-Logged $editor @('--auto-place-sample','--save=Content/Sample.world') "$EvidencePrefix-place.log" }
    Copy-Item -LiteralPath "bin/$project.dll" -Destination 'VariantA.dll'
    Copy-Item -LiteralPath (Join-Path $root 'Test/M5ReloadStressFixtures/VariantB.cpp') -Destination $sourcePath -Force
    (Get-Item -LiteralPath $sourcePath).LastWriteTimeUtc = [DateTime]::UtcNow
    Invoke-Logged $msbuild @("$project.vcxproj",'/m:1','/nr:false','/p:Configuration=Editor','/p:Platform=Win32',
        '/p:BuildProjectReferences=false',"/p:SolutionDir=$scratch\",'/v:minimal') "$EvidencePrefix-variant-build.log"
    Copy-Item -LiteralPath "bin/$project.dll" -Destination 'VariantB.dll'
    $a = (Get-FileHash -LiteralPath 'VariantA.dll').Hash; $b = (Get-FileHash -LiteralPath 'VariantB.dll').Hash
    if ($a -eq $b) { throw 'Game DLL variants are identical' }
    Write-Host "DLL SHA256 A=$a B=$b"
    if ($VariantsOnly) { Write-Host 'Variant builds PASS'; return }
    $layers = Join-Path $root 'Tools/VulkanLayers32/bin'
    $env:VK_LAYER_PATH = $layers; $env:VK_ADD_LAYER_PATH = $layers
    Invoke-Logged $editor @('--rhi=vulkan','--auto-world=Content/Sample.world','--auto-stress-a=VariantA.dll',
        '--auto-stress-b=VariantB.dll','--auto-stress-cycles=20','--auto-stress-m5',
        "--auto-stress-capture-prefix=$EvidencePrefix",'--frames=8000') "$EvidencePrefix.log"
    $output = Get-Content -LiteralPath "$EvidencePrefix.log" -Raw
    if ($output -notmatch 'validation layer enabled' -or $output -notmatch '\[M5\] 20 reload stress PASS' -or
        !(Test-Path -LiteralPath "$EvidencePrefix-cycle1.png") -or !(Test-Path -LiteralPath "$EvidencePrefix-cycle20.png")) {
        throw "M5 stress did not pass; see $EvidencePrefix.log"
    }
    Write-Host "PASS: $EvidencePrefix.log; $EvidencePrefix-cycle1.png; $EvidencePrefix-cycle20.png"
} finally {
    $env:_CL_ = $oldCl; $env:VK_LAYER_PATH = $oldLayer; $env:VK_ADD_LAYER_PATH = $oldAddLayer
    if ($pushed) { Pop-Location }
    if ($created -and (Test-Path -LiteralPath $scratch)) {
        $resolved = (Resolve-Path -LiteralPath $scratch).Path
        if ($resolved -ne $scratch -or (Split-Path -Leaf $resolved) -ne $project) { throw 'Unexpected scratch path' }
        $links = @(Get-ChildItem -LiteralPath $resolved -Recurse -Force -Attributes ReparsePoint -ErrorAction Stop)
        if ($links.Count) { throw "Scratch contains reparse points: $resolved" }
        $running = @(Get-Process -Name "$project-Editor","$project-Game" -ErrorAction SilentlyContinue)
        if ($running.Count) { throw "Scratch process still running: $resolved" }
        Remove-Item -LiteralPath $resolved -Recurse -ErrorAction Stop
    }
}
