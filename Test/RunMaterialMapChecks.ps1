[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$evidence = '.superpowers/sdd/batch2-plan11/P2-map-gates'
New-Item -ItemType Directory -Force -Path $evidence | Out-Null
$oldLayers = $env:VK_ADD_LAYER_PATH
$oldSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    foreach ($device in @('NVIDIA','AMD')) {
        $probeDir = Join-Path $evidence "$device-probe"
        New-Item -ItemType Directory -Force -Path $probeDir | Out-Null
        $log = Join-Path $probeDir 'capture.log'
        $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        try { & .\bin\Test.exe --rhi=vulkan --rhi-gbuffer-compare --scene=1 --thread=0 "--device=$device" --map-probe "--output-dir=$probeDir" *> $log; $code = $LASTEXITCODE }
        finally { $ErrorActionPreference = $saved }
        $output = Get-Content -Raw -LiteralPath $log
        if ($code -eq 0 -and $output -match '(?m)^SKIP:') { Write-Host "$device map checks SKIP"; continue }
        if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch '\[Material map color space\] PASS' -or
            $output -notmatch '\[RHI G-buffer comparison\] PASS validation=0') {
            throw "$device map probe failed; see $log"
        }
        foreach ($case in @('flat-plain','flat-normal','gouraud-plain','gouraud-normal')) {
            $dir = Join-Path $evidence "$device-$case"
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            $argsForTest = @('--rhi=vulkan','--ray-scene-capture','--config=pbr-off','--thread=0',"--device=$device","--output-dir=$dir")
            if ($case -like 'flat-*') { $argsForTest += '--flat' } else { $argsForTest += '--gouraud' }
            if ($case -like '*-normal') { $argsForTest += '--normal-map' }
            $log = Join-Path $dir 'capture.log'
            $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
            try { & .\bin\Test.exe @argsForTest *> $log; $code = $LASTEXITCODE }
            finally { $ErrorActionPreference = $saved }
            $output = Get-Content -Raw -LiteralPath $log
            if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or $output -notmatch '\[Ray capture\] PASS validation=0') {
                throw "$device $case failed; see $log"
            }
        }
        $hash = @{}
        foreach ($case in @('flat-plain','flat-normal','gouraud-plain','gouraud-normal')) {
            $hash[$case] = (Get-FileHash -LiteralPath (Join-Path $evidence "$device-$case/scene.bin")).Hash
        }
        if ($hash['flat-plain'] -ne $hash['flat-normal']) { throw "$device Flat normal map changed pixels" }
        if ($hash['gouraud-plain'] -eq $hash['gouraud-normal']) { throw "$device Gouraud normal map did not change pixels" }
        foreach ($model in @('deferred','gouraud')) {
            $dir = Join-Path $evidence "$device-green-up-$model"
            New-Item -ItemType Directory -Force -Path $dir | Out-Null
            $argsForTest = @('--rhi=vulkan','--ray-scene-capture','--config=pbr-off','--thread=0',"--device=$device",'--green-up-plane',"--output-dir=$dir")
            if ($model -eq 'gouraud') { $argsForTest += '--gouraud' }
            $log = Join-Path $dir 'capture.log'
            $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
            try { & .\bin\Test.exe @argsForTest *> $log; $code = $LASTEXITCODE }
            finally { $ErrorActionPreference = $saved }
            $output = Get-Content -Raw -LiteralPath $log
            if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
                $output -notmatch '\[Green-up plane\] PASS' -or $output -notmatch '\[Ray capture\] PASS validation=0') {
                throw "$device $model green-up side-light check failed; see $log"
            }
        }
        $dir = Join-Path $evidence "$device-green-up-ray"
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $log = Join-Path $dir 'capture.log'
        $saved = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        try { & .\bin\Test.exe --rhi=vulkan --ray-scene-capture --config=pbr-on --thread=0 "--device=$device" --green-up-ray "--output-dir=$dir" *> $log; $code = $LASTEXITCODE }
        finally { $ErrorActionPreference = $saved }
        $output = Get-Content -Raw -LiteralPath $log
        if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
            $output -notmatch '\[Green-up ray hit\] PASS' -or $output -notmatch '\[Ray capture\] PASS validation=0') {
            throw "$device green-up ray-hit side-light check failed; see $log"
        }
        Write-Host "$device map colors, Flat and Gouraud PASS"
    }
} finally { $env:VK_ADD_LAYER_PATH = $oldLayers; $env:VK_LAYER_VALIDATE_SYNC = $oldSync }
