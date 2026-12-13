[CmdletBinding()]
param([switch]$RecordVulkanReferences)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
& (Join-Path $PSScriptRoot 'RunPostProcessSequenceTest.ps1')
if (!$?) { throw 'Post-process sequence test failed' }
$evidence = '.superpowers/sdd/2026-12-07-engine-refactor-batch13-vulkan-v1/task3-evidence'
New-Item -ItemType Directory -Path $evidence -Force | Out-Null
Add-Type -AssemblyName System.Drawing
$negativeLog = "$evidence/validation-selftest.log"
$oldPreference = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& .\bin\Test.exe --rhi=vulkan --vulkan-validation-selftest *> $negativeLog
$negativeCode = $LASTEXITCODE
$ErrorActionPreference = $oldPreference
$negativeOutput = Get-Content -LiteralPath $negativeLog -Raw
if ($negativeCode -ne 0 -or $negativeOutput -notmatch 'validation layer enabled' -or
    $negativeOutput -notmatch '\[Vulkan validation selftest\] validation=([1-9][0-9]*)') {
    throw "Validation negative control failed; see $negativeLog"
}
Write-Host "validation negative control PASS (count=$($Matches[1]))"
foreach ($device in @('auto', 'AMD')) {
    foreach ($thread in @(0, 1)) {
        $stem = "$device-thread$thread"
        $png = "$evidence/$stem.png"
        Remove-Item -LiteralPath $png -ErrorAction SilentlyContinue
        $log = "$evidence/$stem.log"
        $arguments = @('--rhi=vulkan', '--vulkan-smoke', "--thread=$thread", "--capture=$png")
        if ($device -eq 'AMD') { $arguments += '--device=AMD' }
        $oldPreference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        & .\bin\Test.exe @arguments *> $log
        $code = $LASTEXITCODE
        $ErrorActionPreference = $oldPreference
        $output = Get-Content -LiteralPath $log -Raw
        if ($code -eq 0 -and $output -match '(?m)^SKIP:') { Write-Host "$stem SKIP"; continue }
        if ($code -ne 0 -or $output -match '\[Screenshot\] failed:' -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch 'iconified=1' -or $output -notmatch 'restored=1' -or
            $output -notmatch 'frames=120 validation=0 capture=ok') { throw "$stem failed; see $log" }
        $image = [System.Drawing.Bitmap]::new((Resolve-Path $png).Path)
        try {
            $pixel = $image.GetPixel([int]($image.Width / 2), [int]($image.Height / 2))
            if ([Math]::Abs([int]$pixel.R - 13) -gt 1 -or [Math]::Abs([int]$pixel.G - 38) -gt 1 -or [Math]::Abs([int]$pixel.B - 77) -gt 1) { throw "$stem pixel $pixel" }
            Write-Host "$stem PASS $($image.Width)x$($image.Height) center=$($pixel.R),$($pixel.G),$($pixel.B)"
        } finally { $image.Dispose() }
    }
}
& (Join-Path $PSScriptRoot 'RunRHICubeComparison.ps1')
if (!$?) { throw 'RHI cube comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIGBufferComparison.ps1')
if (!$?) { throw 'RHI G-buffer comparison failed' }

& (Join-Path $PSScriptRoot 'RunRHIFinalComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI final comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIRayComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI ray comparison failed' }
& (Join-Path $PSScriptRoot 'RunMaterialMapChecks.ps1')
if (!$?) { throw 'Material map checks failed' }
& (Join-Path $PSScriptRoot 'RunPBRComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'PBR comparison failed' }
$rayEvidence='.superpowers/sdd/2026-12-08-engine-refactor-batch18-vulkan-v6/ray-counters'
New-Item -ItemType Directory -Force -Path $rayEvidence | Out-Null
$oldEnables=$env:VK_LAYER_ENABLES
$oldDisables=$env:VK_LAYER_DISABLES
$oldSync=$env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_LAYER_ENABLES=$null
    $env:VK_LAYER_DISABLES=$null
    $env:VK_LAYER_VALIDATE_SYNC='1'
    foreach($device in @('NVIDIA','AMD')) {
        $log=Join-Path $rayEvidence "$device.log"
        $saved=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { & .\bin\Test.exe --rhi=vulkan --vulkan-ray-counters "--device=$device" *> $log; $code=$LASTEXITCODE }
        finally { $ErrorActionPreference=$saved }
        $output=Get-Content -LiteralPath $log -Raw
        if($code -eq 0 -and $output -match '(?m)^SKIP:') {Write-Host "ray counters $device SKIP"; continue}
        if($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
           $output -notmatch '\[Vulkan ray counters\] PASS off-frames=120 instances=100 blas=1 after-edit=2 dispatches=8 validation=0 off-dispatches=0 backend=Vulkan')
            {throw "ray counters $device failed; see $log"}
        Write-Host "ray counters $device PASS"
    }
} finally {$env:VK_LAYER_ENABLES=$oldEnables; $env:VK_LAYER_DISABLES=$oldDisables; $env:VK_LAYER_VALIDATE_SYNC=$oldSync}
$gameEvidence='.superpowers/sdd/2026-12-07-engine-refactor-batch16-vulkan-v4/game-smoke'
New-Item -ItemType Directory -Force -Path $gameEvidence | Out-Null
$world=Join-Path ([IO.Path]::GetTempPath()) ('v4-game-smoke-'+[Guid]::NewGuid()+'.world')
Copy-Item -LiteralPath 'Test/Fixtures/RenderParityScene.world' -Destination $world
try {
    foreach($device in @('NVIDIA','AMD')) { foreach($thread in @(0,1)) {
        $stem="$device-thread$thread"; $log=Join-Path $gameEvidence "$stem.log"; $png=Join-Path $gameEvidence "$stem.png"
        Remove-Item -LiteralPath $png -ErrorAction SilentlyContinue
        $arguments=@('--rhi=vulkan','--game',$world,'--vk-game-smoke',"--thread=$thread","--device=$device","--capture=$png")
        $oldPreference=$ErrorActionPreference; $ErrorActionPreference='Continue'
        try { & .\bin\Test.exe @arguments *> $log; $code=$LASTEXITCODE } finally { $ErrorActionPreference=$oldPreference }
        $output=Get-Content -LiteralPath $log -Raw
        if($output -match '(?m)^SKIP:') { Write-Host "$stem SKIP"; continue }
        if($code -ne 0 -or $output -match '\[Screenshot\] failed:' -or $output -notmatch 'validation layer enabled' -or $output -notmatch 'iconified=1' -or
            $output -notmatch 'restored=1' -or $output -notmatch '\[Vulkan game smoke\] PASS frames=120.*validation=0 capture=ok') {
            throw "game $stem failed; see $log"
        }
        Write-Host "game $stem PASS"
    } }
} finally { Remove-Item -LiteralPath $world -ErrorAction Stop }

& (Join-Path $PSScriptRoot 'RunRHIEditorComparison.ps1') -RecordVulkanReferences:$RecordVulkanReferences
if (!$?) { throw 'RHI editor comparison failed' }
& (Join-Path $PSScriptRoot 'RunRHIEditorResizeSmoke.ps1')
if (!$?) { throw 'RHI editor resize smoke failed' }
