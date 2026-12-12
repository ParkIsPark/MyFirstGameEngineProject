[CmdletBinding()]
param([switch]$RecordVulkanReferences)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
. (Join-Path $PSScriptRoot 'RHIVulkanReference.ps1')
$evidence = '.superpowers/sdd/batch2-plan11'
$oldLayers = $env:VK_ADD_LAYER_PATH
$oldSync = $env:VK_LAYER_VALIDATE_SYNC
try {
    $env:VK_ADD_LAYER_PATH = (Resolve-Path 'Tools/VulkanLayers32/bin').Path
    $env:VK_LAYER_VALIDATE_SYNC = '1'
    $gl = Join-Path $evidence 'P3-gl-fallback'
    New-Item -ItemType Directory -Force -Path $gl | Out-Null
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & .\bin\Test.exe --rhi=gl --ray-scene-capture --config=pbr-off --frames=3 "--output-dir=$gl" *> "$gl/capture.log"
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $saved }
    $output = Get-Content -LiteralPath "$gl/capture.log" -Raw
    if ($code -ne 0 -or $output -notmatch '\[Ray capture\] PASS' -or
        [regex]::Matches($output, 'PBR unavailable on OpenGL, using Phong').Count -ne 1) {
        throw "GL PBR fallback failed. See $gl/capture.log"
    }
    Write-Host 'OpenGL PBR fallback PASS'
    $glSun = Join-Path $evidence 'P4-gl'
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & .\bin\Test.exe --rhi=gl --ray-scene-capture --config=sun-phong --frames=3 "--output-dir=$glSun" *> "$glSun.log"
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $saved }
    $output = Get-Content -LiteralPath "$glSun.log" -Raw
    if ($code -ne 0 -or [regex]::Matches($output, 'deprecated OpenGL skips directional lights').Count -ne 1) {
        throw "OpenGL sun warning check failed. See $glSun.log"
    }
    Write-Host 'OpenGL directional light warning PASS'
    foreach ($device in 'NVIDIA','AMD') {
        foreach ($mode in 'phong','pbr') {
            $name = "P4-$device-$mode"
            $candidate = Join-Path $evidence $name
            $log = "$candidate.log"
            $saved = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            try {
                & .\bin\Test.exe --rhi=vulkan --ray-scene-capture "--config=sun-$mode" "--device=$device" "--output-dir=$candidate" *> $log
                $code = $LASTEXITCODE
            } finally { $ErrorActionPreference = $saved }
            $output = Get-Content -LiteralPath $log -Raw
            if ($code -eq 0 -and $output -match '(?m)^SKIP:') { Write-Host "$name SKIP"; continue }
            if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
                $output -notmatch '\[Ray capture\] PASS validation=0' -or
                $output -notmatch '\[Sun\] mean=' -or
                [regex]::Matches($output, 'only the first shadow-casting directional light').Count -ne 1) {
                throw "$name directional light check failed. See $log"
            }
            Write-Host "$name PASS"
        }
        foreach ($sky in 'gradient','hdri') {
            $hdr = [int]($sky -eq 'hdri')
            foreach ($rt in 'off','on') {
                $firstHash = $null
                foreach ($thread in 0,1) {
                    $name = "P3-$sky-$device-t$thread-rt-$rt"
                    $candidate = Join-Path $evidence $name
                    New-Item -ItemType Directory -Force -Path $candidate | Out-Null
                    $log = Join-Path $candidate 'capture.log'
                    $arguments = @('--rhi=vulkan','--ray-scene-capture',"--config=pbr-$rt",
                                   "--device=$device","--thread=$thread","--hdr=$hdr","--output-dir=$candidate")
                    $saved = $ErrorActionPreference
                    $ErrorActionPreference = 'Continue'
                    try { & .\bin\Test.exe @arguments *> $log; $code = $LASTEXITCODE }
                    finally { $ErrorActionPreference = $saved }
                    $output = Get-Content -LiteralPath $log -Raw
                    if ($code -eq 0 -and $output -match '(?m)^SKIP:') { Write-Host "$name SKIP"; continue }
                    if ($code -ne 0 -or $output -notmatch 'validation layer enabled' -or
                        $output -notmatch '\[Ray capture\] PASS validation=0' -or
                        ($rt -eq 'on' -and ($output -notmatch '\[PBR fallback\] PASS' -or
                                            $output -notmatch '\[PBR GI\] PASS'))) {
                        throw "$name failed. See $log"
                    }
                    $hash = (Get-FileHash -LiteralPath "$candidate/scene.bin").Hash
                    if ($firstHash -and $hash -ne $firstHash) { throw "$name differs from thread 0" }
                    $firstHash = $hash
                    $reference = Get-RHIVulkanReference 'grid' $candidate @('scene.bin','grid.png') $RecordVulkanReferences 'baseline-p3'
                    if ((Get-FileHash -LiteralPath "$reference/scene.bin").Hash -ne $hash) {
                        throw "$name differs from its PBR reference"
                    }
                    Write-Host "$name PASS"
                }
            }
        }
    }
} finally {
    $env:VK_ADD_LAYER_PATH = $oldLayers
    $env:VK_LAYER_VALIDATE_SYNC = $oldSync
}
